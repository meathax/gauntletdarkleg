#include "shader_disk_cache.h"
#include "import/texture_cache.h"
#include "import/movie_frames.h"
// Direct3D 12 scene renderer. See scene_renderer.h and docs/scene_render.md.
//
// The device / heap / upload boilerplate follows the pattern of runtime/gpu/d3d12_backend.cpp
// (gpu agent); no code is shared at build time. The pixel pipeline is in scene_shaders.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>

#include "scene_renderer.h"
#include "scene_draw_distance.h"
#include "rt_world_policy.h"
#include "particle_effects.h"
#include "scene_material.h"
#include "shop_typography.h"
#include "map_overlay_rects.h"
#include "material_pack.h"
#include "scene_props.h"
#include "scene_delit.h"
#include "scene_relight.h"
#include "scene_char_classify.h"
#include "scene_shaders.h"
#include "scene_state.h"
#include "gore_stains.h"
#include "gpu_fx.h"
#include "scene_death_fx.h"
#include "scene_teleport_fx.h"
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
#include "scene_ripples.h"      // 2D interactive ripple/footprint sim (option interactive_surfaces)
#include "surface_hints.h"      // water boxes for the sound engine's footsteps (scene_fluids.inl)
#include "world_sound_hints.h"  // world sound sources for the sound engine's emitters (scene_world_sound.inl)
#include "scene_grade.h"        // skin-masked Jimenez SSSSS + per-realm SDR cinematic color grading
#include "scene/gore_motion.h"
#include "gpu/rt/rt_lighting.h"
#include "gpu/rt/rt_water.h"
#include "scene_fluid_hashes.h"
#include "gpu/rt/rt_guides.h"
#include "gpu/rt/rt_volume.h"
#include "scene_light_sources.h"   // [lights] baked light sources, hero light, living flames
#include "scene_fog_flow.h"      // living fog (GDL_SCENE_LIVING_FOG): wake, blasts and sources for rt_volume.h

#include <algorithm>
#include <array>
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
    float slime[9][4];                // living slime card (scene_slime.inl slime_batch; rtpad[2] bit 21)
};
static_assert(sizeof(DrawCB) == 752);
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
    float ripple_grid[4];             // 2D interactive ripple/trail grid: origin_x, origin_z, 1 / span, active (0/1)
    float weather[6][4];              // surface weathering (scene_weathering.h fill_frame); the shader declares it only with GDL_WEATHERING
};
static_assert(sizeof(FrameCB) <= 4096, "FrameCB is copied into a 4096-byte constant buffer (map_buffer(c.cb_frame, 4096))");
constexpr uint32_t kDrawStride = 768, kMaxDraws = 32768;   // 592 bytes of constants (static_assert above), stride a multiple of 256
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
constexpr uint32_t kSrvWhite = 0, kSrvDst = 1, kSrvPostCol = 2, kSrvPostMv = 3, kSrvDepth = 4, kSrvAccum = 5, kSrvLoColour = 6, kSrvLoCopy = 7,
                   kSrvLoBase = 8, kSrvLoRatio = 9, kSrvLoSmooth = 10, kSrvGbuf = 11, kSrvAlbedo = 12, kSrvMaterial = 13, kSrvBloomA = 14, kSrvBloomB = 15,
                   kSrvMatNone = 16,        // four neutral descriptors (t3..t6): the slot of a draw without material maps
                   kSrvWaterBase = 20, kSrvWaterSurf = 21,    // water pass: surface colour / alpha, wave normal and depth
                   kSrvWaterBlock = 22,                       // four consecutive (t3..t6): depth copy, ray-traced reflection, refraction, geometric normal
                   kSrvWaterUav = 26,                         // two UAVs of the ray-traced water pass (reflection, refraction)
                   kSrvSoftBlock = 28,                        // four consecutive (t3..t6) of the soft light shafts: scene depth copy, neutral maps
                   kSrvFirstTexture = 32, kSrvCount = 16384,
                   kSrvRt = kSrvCount - gdl::rt::RtLighting::kSlots,
                   kSrvVol = kSrvRt - gdl::rt::RtVolume::kSlots, kSrvSky = kSrvVol - 24 /* SkyPass::kSlots */,
                   kSrvSpfx = kSrvSky - 64 /* special_fx layers: 8 blocks of gdl::spfx::kSrvPerLayer */,
                   kSrvRipples = kSrvSpfx - 4 /* 2D interactive ripple/footprint ping-pong SRV/UAVs */,
                   kSrvTextureEnd = kSrvRipples;   // textures end where the ray-tracing slots begin
// special pipeline states (make_special)
enum { kSpMask = 1000, kSpDeliver = 0, kSpSmoke, kSpAccum, kSpLayer, kSpDown, kSpDownDepth, kSpLoExact, kSpLoExactNoZ, kSpRatio, kSpSmooth, kSpApply,
       kSpBloomDown, kSpBloomH, kSpBloomV, kSpBloomAdd, kSpWaterSurface = 1010, kSpWaterSurfaceNoCull, kSpWaterResolve, kSpSoftDepth,
       kSpLoRefresh = 1020, kSpNodeMask = 1021, kSpWaterSurfaceZ = 1022, kSpWaterSurfaceZNoCull = 1023,
       kSpLayerAdd = 1024 };   // LayerAdd (turbo cues): additive light into the premultiplied 2D layer, coverage untouched   // Z: ocean water, writes the depth the arcade draw would have written
constexpr unsigned kRtvLoCopy = 15;      // render target view of the arcade-grid destination copy (lo_copy)
constexpr uint64_t kStaticVb = 64u << 20, kStaticIb = 32u << 20, kDynVb = 32u << 20;   // dynamic: 32 MiB holds Extreme gore at its raised caps
constexpr size_t kMorphMaxVertices = 16384;   // keyframe morph: character meshes only (a CPU copy of their vertices is kept)
constexpr DXGI_FORMAT kColour = DXGI_FORMAT_R8G8B8A8_UNORM, kMotion = DXGI_FORMAT_R16G16_FLOAT, kDepth = DXGI_FORMAT_D32_FLOAT,
                      kAccum = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr uint32_t kGoreTextureId = 0xFFFFFFFDu;
constexpr unsigned kGoreTile = 32, kGoreAtlasWidth = 128, kGoreAtlasHeight = 96;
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

const std::array<uint8_t, kGoreAtlasWidth * kGoreAtlasHeight * 4>& gore_texture_atlas() {
    static const auto pixels = [] {
        std::array<uint8_t, kGoreAtlasWidth * kGoreAtlasHeight * 4> out{};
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
};
// combine_words (MBMeshTexChange2 0x800B9EE0): modes whose TMU0 textureMode reads TMU1 (all but the default 0x8C241009)
inline bool combine_mode_uses_tex1(uint8_t m) { return m <= 7 || m == 9 || m == 10; }
struct Batch { uint32_t tex; int32_t lightmap; uint32_t first, count; float center[3] = {}; unsigned triangles = 0;
                uint32_t tex2 = kNoTexture; uint8_t tex2_mode = 0xFF, tex2_param = 0, tex2_env = 0; };   // two-texture item (MeshTri), else none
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
    bool installed = false, leased = false;
    uint64_t bytes = 0;
    std::shared_ptr<std::atomic<uint64_t>> resident;     // renderer's VRAM counter; released with the maps
    std::shared_ptr<std::atomic<uint32_t>> live_count;   // textures with maps alive
    ~PreparedMaterial() { if (resident) resident->fetch_sub(bytes); if (live_count) live_count->fetch_sub(1); }
};

struct PreparedTexture {
    Com<ID3D12Resource> tex, up;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp;
    uint32_t w = 0, h = 0, texture_mode = 0;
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
    float title_finish = 0.0f;            // [title camera] cinematic title grade + background focus weight (title_camera.h)
    // DAC table set with set_dac_tables(): 33 knots per channel (r, g, b) at 8-bit inputs 0, 8, .., 256
    bool dac_set = false;
    float dac_knots[99] = {};
    float gam_cache[99] = {}, gam_cache_g[3] = {};   // render(): gamma curve per channel for the last gamma value
    bool gam_cache_valid[3] = {};
    TextureSource* tsrc;
    std::unordered_map<uint32_t, std::vector<std::pair<TextureFinish, bool>>> texture_finishes;   // per model: looked up per batch
    std::vector<uint32_t> blit_order_scratch, item_icons_scratch;   // render(): 2D layer draw order, reused every frame
    std::pair<TextureFinish, bool> finish_for(const GuestRam& ram, uint32_t tid) {
        if (!tsrc || tid == kNoTexture) return {TextureFinish::Painted, false};
        auto [it, added] = texture_finishes.try_emplace(tid >> 16);
        if (added)
            for (const auto& name : tsrc->texture_names(ram, tid >> 16))
                it->second.emplace_back(texture_finish(name), luminous_texture(name));
        const size_t index = tid & 0xffff;
        return index < it->second.size() ? it->second[index] : std::make_pair(TextureFinish::Painted, false);
    }
    // Texture names that say "glass": the one name evidence (besides the material pack) that a translucent grey draw is a pane
    // and not a shadow blob, a light shaft or a spirit effect (docs/scene_render.md section 19.8).
    std::unordered_map<uint32_t, std::vector<bool>> texture_glass;
    bool named_glass(const GuestRam& ram, uint32_t tid) {
        if (!tsrc || tid == kNoTexture) return false;
        auto [it, added] = texture_glass.try_emplace(tid >> 16);
        if (added)
            for (const auto& name : tsrc->texture_names(ram, tid >> 16)) {
                bool glass = false;
                for (const char* word : {"GLASS", "WINDOW", "PANE"})
                    glass = glass || name.find(word) != std::string::npos;
                it->second.push_back(glass);
            }
        const size_t index = tid & 0xffff;
        return index < it->second.size() && it->second[index];
    }
    // Sky / Spire post beacons (BEACONBRIGHT): rendered procedurally as a forged-iron lantern post with a smooth
    // pulsing crimson-rose beacon glow, immune to corrupt or opaque animation frames.
    std::unordered_map<uint32_t, std::vector<bool>> texture_beacon;
    bool named_beacon(const GuestRam& ram, uint32_t tid) {
        if (!tsrc || tid == kNoTexture) return false;
        auto [it, added] = texture_beacon.try_emplace(tid >> 16);
        if (added)
            for (const auto& name : tsrc->texture_names(ram, tid >> 16))
                it->second.push_back(name.starts_with("BEACONBRIGHT"));
        const size_t index = tid & 0xffff;
        return index < it->second.size() && it->second[index];
    }
    // Plain hit/death puff billboards (EXPLBIG_ / EXPLDSML_, spawned by EffectStartHitPlain): suppressed on broken
    // standard wooden barrels (BAROBJ, sub 0x2B) so wooden barrels shatter cleanly without a mini explosion flash.
    std::unordered_map<uint32_t, std::vector<bool>> texture_hit_puff;
    bool named_hit_puff(const GuestRam& ram, uint32_t tid) {
        if (!tsrc || tid == kNoTexture) return false;
        auto [it, added] = texture_hit_puff.try_emplace(tid >> 16);
        if (added)
            for (const auto& name : tsrc->texture_names(ram, tid >> 16))
                it->second.push_back(name.starts_with("EXPLBIG") || name.starts_with("EXPLDSML"));
        const size_t index = tid & 0xffff;
        return index < it->second.size() && it->second[index];
    }
    struct BrokenWoodBarrel { float pos[3]; float seen; };
    std::vector<BrokenWoodBarrel> broken_wood_barrels;
    float broken_wood_barrels_time = -1.0f;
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
    MaterialPack props_world_maps;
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
    std::vector<std::shared_ptr<PreparedMaterial>> material_leases;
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
    LightSources light_sources;           // [lights] scene_light_sources.h (idle unless one of its three options is on)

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
    uint8_t* texture_upload_data = nullptr;
    uint64_t texture_upload_used = 0;
    static constexpr uint64_t texture_upload_capacity = 4 * 1024 * 1024;
    // Two frame contexts: render() records into the one that is not in flight, so it never has to
    // wait for the frame it submitted last. Everything the GPU reads from CPU-written memory while
    // a frame executes (dynamic vertices, per-draw and per-frame constants, texture upload buffers)
    // belongs to the context.
    struct FrameCtx {
        Com<ID3D12CommandAllocator> alloc;
        Com<ID3D12Resource> vb_dyn, cb_draw, cb_frame, query_buf;
        uint8_t *vb_dyn_p = nullptr, *cb_draw_p = nullptr, *cb_frame_p = nullptr;
        std::vector<Com<ID3D12Resource>> pending_uploads;
        uint64_t fence = 0;               // fence value signalled after the submission that used this context
        uint64_t timing_fence = 0;        // fence whose timestamp was already consumed by adaptive quality
        bool submitted = false;
    };
    FrameCtx ctx[2];
    unsigned ctx_index = 1;
    FrameCtx* fx = nullptr;
    uint32_t waits_total = 0;
    Com<ID3D12GraphicsCommandList> cmd;
    Com<ID3D12Fence> fence;
    HANDLE fence_event = nullptr;
    uint64_t fence_value = 0;
    Com<ID3D12RootSignature> root;
    Com<ID3DBlob> vs, gs_particle, ps, vs_post, ps_accum, ps_smoke, ps_deliver, ps_mask;
    Com<ID3DBlob> ps_down, ps_down_depth, ps_ratio, ps_smooth, ps_apply, ps_lo_refresh;
    Com<ID3D12PipelineState> pso_deliver, pso_accum, pso_smoke, pso_layer, pso_layer_add, pso_mask;
    Com<ID3D12PipelineState> pso_node_mask;   // special_fx: objects of node subtrees into an R8 mask (SpfxRecordContext::draw_node_mask)
    // particle draws of the frame, replayed into the particle mask of the caller after the delivery
    struct MaskDraw { uint32_t first, n; DrawState ds; DrawCB cb; Tex t0; };
    std::vector<MaskDraw> mask_draws;
    struct PreviousParticleMatch { float age; const Particle* particle; };
    struct PreviousParticleSlot {
        PreviousParticleMatch first{};
        std::vector<PreviousParticleMatch> later;
    };
    struct PreviousParticleSystem {
        const ParticleSystem* system = nullptr;
        std::unordered_map<uint16_t, PreviousParticleSlot> slots;
        bool indexed = false;
    };
    std::unordered_map<uint32_t, PreviousParticleSystem> previous_particles;
    GoreStains gore_stains;
    FxRuntime fxr;                        // GPU smoke / fire and projected decals (gpu_fx.h, scene_gpu_fx.inl)
    DeathFxTracker death_fx;              // Enemy Death (kind 27) tracking for black smoke, streaks & ghost FX
    TeleportFxTracker teleport_fx;        // Hero transporter & level-exit swirling living-fog vortex FX
    PickupFxRuntime pfx;                  // effect pickups (scene_pickup_fx.h / .inl; part of pickup_models)
    // special_fx (special_fx/, docs/EFFECTS_OVERHAUL_PLAN.md): core, raster light pass, layers; spfx_core.inl
    struct SpfxRuntime {
        std::unique_ptr<gdl::spfx::SpfxCore> core;
        std::unique_ptr<gdl::spfx::SpfxLightPass> lights;
        std::vector<std::unique_ptr<gdl::spfx::SpfxLayer>> layers;
        uint32_t layer_stages = 0;        // union of the layers' stages
        gdl::spfx::SpfxView view;
        Com<ID3D12Resource> ring[2];
        uint8_t* ring_p[2] = {};
        uint32_t ring_used = 0;
        bool on = false, scanned = false, soft = false;
        uint8_t level = 0;                // 0 off, 1 standard, 2 high
        bool flash = true, distortion = true, reduced_motion = false;
        uint32_t lights_drawn[2] = {};
        uint32_t layer_ran[2] = {};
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
        // (fxcore3) post-HUD turbo-gauge shimmer: TRBO_* texture flags per model, and the gauge rectangles of this frame
        struct HudRect { uint32_t tex = 0; float x0 = 0, x1 = 0, y0 = 0, y1 = 0, oow = 1, s0 = 0, s1 = 0, t0 = 0, t1 = 0; int32_t bx = 0, by = 0; float bcx = 0; uint16_t owner = 0; uint8_t kind = 0; };   // kind 1 gauge, 2 face
        // turbo ready cues (spfx_hud_shimmer): per player the rage tier last seen (-1 none), the last tier crossed upwards and when, the gauge's full length
        struct TurboCue { int tier = -1, cross_tier = 0; float cross_time = -10.0f, full_w = 0.0f; } turbo[4];
        std::unordered_map<uint32_t, std::pair<std::string, std::vector<uint8_t>>> hud_kinds;
        std::vector<HudRect> hud;
        ~SpfxRuntime() { for (auto& l : layers) if (l) l->shutdown(); }
    } spfx;
    bool spfx_palettes = false;           // prepare(): extract the special_fx palette of every texture
    bool no_motion = false;               // the draws being submitted own no motion vector (particles)
    std::unordered_map<const Mesh*, std::pair<uint64_t, bool>> mask_card_cache;   // mask_card(): meshes with a two-texture alpha-mask triangle (signature, result)
    std::unordered_map<const Mesh*, std::pair<uint64_t, bool>> glow_obj_cache;   // glow_obj(): meshes whose luminous cards dominate (signature, result)
    std::unordered_map<const Mesh*, std::pair<uint64_t, bool>> soft_obj_cache;   // soft_obj(): meshes whose soft translucent art dominates (signature, result)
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
    Com<ID3D12Resource> colour, motion, depth, colour_res, motion_res, dst_copy, accum, accum_res;
    Com<ID3D12Resource> layer_depth;                      // depth of the 2D layer (blits test against each other)
    uint32_t layer_depth_w = 0, layer_depth_h = 0;
    Com<ID3D12Resource> vb_static, ib_static;
    uint8_t *vb_static_p = nullptr, *ib_static_p = nullptr;
    uint64_t vb_static_used = 0, ib_static_used = 0, vb_dyn_used = 0;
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
    unsigned turbo_cues = 0xFu;          // turbo ready cues on the HUD: mask of players (GDL_SCENE_TURBO_CUES, settings pN_turbo_cues; 0 off)
    bool water_on = false;               // water_level > 0 and the frame is single-sample
    // Soft light shafts (transparent_surfaces + GDL_SCENE_SOFT_SHAFTS != 0): translucent bright draws that are not water or glass
    // fade out where they meet the scene. The scene depth is copied (resolved to one sample) into soft_depth once per run of
    // translucent draws that follow a depth-writing draw, and read through the t3 slot of the draw.
    bool soft_on = false, soft_depth_dirty = true;
    const bool soft_debug = std::getenv("GDL_SCENE_SOFT_DEBUG") != nullptr;
    Com<ID3D12Resource> soft_depth;
    Com<ID3DBlob> ps_soft_depth;
    Com<ID3D12PipelineState> pso_soft_depth;
    Com<ID3D12Resource> water_base, water_surf, water_geo, water_depth;
    // PS / PSRT (and their fluid variants) with the depth test and write before shading, for draws that never discard
    // (solid_ok). Not compiled: early_z_blob() derives each from the compiled shader, so the start-up compile is unchanged.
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
    std::unique_ptr<gdl::rt::RtWater> rt_water;                // ultra with ray-traced lighting: reflection / refraction rays
    gdl::rt::WaterParams water_frame;                          // per-frame constants of that pass (set in render())
    struct WaterBatch {
        DrawState ds; DrawCB cb; Tex t0, t1; bool has_t0 = false, has_t1 = false, cull = true;
        uint32_t count = 0, first = 0; int32_t vbase = 0;
        int32_t rect[4] = {0, 0, 0, 0};  // screen bounds (target pixels, left top right bottom) of the batch; 0 0 0 0 = unknown, the whole window
        bool zw = false;                 // ocean water: the surface pass writes depth (the arcade draw wrote it; the batch itself is not drawn in the opaque pass)
    };
    std::vector<WaterBatch> water_pending;
    std::vector<WaterBatch> ocean_pending;   // opaque named water (lakes, the sea): not drawn in the opaque pass, resolved as ocean at the end of the opaque objects
    std::vector<WaterBatch> ice_pending;     // ice and opaque water: drawn normally, then once more into the water targets for the reflection resolve
    Com<ID3D12QueryHeap> query_heap;
    std::vector<Com<ID3D12Resource>> textures;
    uint32_t next_srv = kSrvFirstTexture;
    std::unordered_map<uint32_t, Tex> tex_cache, hud_tex_cache, hud_hd_tex_cache;   // the HUD pack's own cache (hud_hd_on)
    std::unordered_map<std::string, Tex> hud_alias_cache;   // HUD pack images shown through textures::hud_alias, by pack key
    struct LmKeyHash { size_t operator()(const std::pair<uint32_t, uint32_t>& k) const { return std::hash<uint64_t>()((static_cast<uint64_t>(k.first) << 32) | k.second); } };
    std::unordered_map<std::pair<uint32_t, uint32_t>, Tex, LmKeyHash> lm_cache;   // looked up per batch
    std::unordered_map<const Mesh*, GpuMesh> mesh_cache;
    int bound_vb = -1;
    ID3D12PipelineState* bound_pso = nullptr;
    uint32_t bound_root_srv[7] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    int weather_level = 0;                  // dynamic realm weather (scene_weather.h): 0 off, 1 standard, 2 high
    int interactive_level = 0;              // 2D interactive ripple & footprint grid (scene_ripples.h): 0 off, 1 on
    int color_grading_level = 0;            // per-realm SDR cinematic color grading (scene_grade.h): 0 off, 1 subtle, 2 gothic
    weather::Profile cur_weather{};
    float cur_lightning = 0.0f;
    std::unique_ptr<RippleSim> ripples;
    GradePass grade_pass;
    uint32_t ripple_srv_active = kSrvWhite;
    float ripple_last_time = -1.0f;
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
    bool rt_applied = false, rt_prev_frame = false;
    bool rt_ext = false, rt_traced = false;   // this frame: DLSS Ray Reconstruction denoises (rt_guides.h); the trace ran
    float rt_prev_jit[2] = {0, 0};
    unsigned n_targets = 2;               // render targets of the main pass (5 with RT guides/material)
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
    std::vector<uint64_t> rt_drawn_keys;      // sorted node keys of the drawn objects (rt_world_prepass): no node allocations per frame
    uint32_t tex_gen = 1;                                  // bumped when a cached texture is replaced (cached records hold its slot)
    uint32_t world_emitted = 0, world_built = 0, world_cap = 0, world_blas_cap = 0;
    uint32_t world_hyst_kept = 0, world_dropped_cap = 0, world_deferred = 0;      // diagnostics of the admission (rt_world_policy.h)
    std::vector<uint8_t> rt_world_flags;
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

    Impl(const RenderOptions& o, TextureSource* t, const DeviceBinding& b) : opt(o), tsrc(t), binding(b) {
        if (opt.exact565) opt.msaa = 1;
        relight_.configure(opt.lighting_mood, opt.rt_specular, opt.exact565);   // lighting mood (scene_relight.h)
        if (const char* km = std::getenv("GDL_SCENE_KEYMORPH"); km && *km && std::atoi(km) == 0) smooth_keys = false;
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
        turbo_cues = 0xFu;   // turbo ready cues: a hex mask of players, unset = all
        if (const char* value = std::getenv("GDL_SCENE_TURBO_CUES"); value && *value) turbo_cues = static_cast<unsigned>(std::strtoul(value, nullptr, 16)) & 0xFu;
        if (opt.exact565) turbo_cues = 0;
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
        game_w = 512.0f * opt.aspect / (4.0f / 3.0f);
        wide_dx = (game_w - 512.0f) * 0.5f;
        init();
    }
    ~Impl() {
        try { wait(); read_gpu_time(); } catch (...) {}
        pass_profiler_close();
        if (fence_event) CloseHandle(fence_event);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtv(unsigned i) { auto h = rtv_heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * rtv_inc; return h; }
    D3D12_CPU_DESCRIPTOR_HANDLE dsv_at(unsigned i) {
        auto h = dsv_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu(unsigned i) { auto h = srv_heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * srv_inc; return h; }
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu(unsigned i) { auto h = srv_heap->GetGPUDescriptorHandleForHeapStart(); h.ptr += static_cast<UINT64>(i) * srv_inc; return h; }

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
    Com<ID3D12Resource> texture_storage(const D3D12_RESOURCE_DESC& desc) {
        constexpr uint64_t capacity = 16 * 1024 * 1024;
        constexpr GUID owner_id{0xfd75b3bd, 0x1250, 0x4ec3, {0x83,0x40,0x36,0xcf,0x01,0x33,0x5a,0x62}};
        // The allocation size of a texture depends only on its shape (width, height, mip count): asked once per shape, not per
        // texture (GetResourceAllocationInfo was a measurable part of building thousands of light maps).
        D3D12_RESOURCE_ALLOCATION_INFO allocation{};
        {
            const uint64_t shape = (static_cast<uint64_t>(desc.Width) << 24) ^ (static_cast<uint64_t>(desc.Height) << 8) ^ desc.MipLevels;
            std::lock_guard lock(texture_heap_mutex);
            const auto found = allocation_cache.find(shape);
            if (found != allocation_cache.end()) allocation = found->second;
            else { allocation = device->GetResourceAllocationInfo(0, 1, &desc); allocation_cache.emplace(shape, allocation); }
        }
        if (allocation.Alignment && allocation.SizeInBytes && allocation.SizeInBytes <= capacity / 4) {
            Com<ID3D12Heap> owner;
            uint64_t offset = 0;
            {
                std::lock_guard lock(texture_heap_mutex);
                auto aligned = (texture_heap_used + allocation.Alignment - 1) & ~(allocation.Alignment - 1);
                if (!texture_heap || aligned + allocation.SizeInBytes > capacity) {
                    D3D12_HEAP_DESC heap_desc{};
                    heap_desc.SizeInBytes = capacity;
                    heap_desc.Properties = heap(D3D12_HEAP_TYPE_DEFAULT);
                    heap_desc.Properties.CreationNodeMask = 1;
                    heap_desc.Properties.VisibleNodeMask = 1;
                    heap_desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
                    Com<ID3D12Heap> next;
                    if (SUCCEEDED(device->CreateHeap(&heap_desc, __uuidof(ID3D12Heap), reinterpret_cast<void**>(next.put())))) {
                        texture_heap = std::move(next);
                        aligned = 0;
                    }
                }
                if (texture_heap && aligned + allocation.SizeInBytes <= capacity) {
                    owner = texture_heap;
                    offset = aligned;
                    texture_heap_used = aligned + allocation.SizeInBytes;
                }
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
        std::lock_guard lock(texture_upload_mutex);
        constexpr uint64_t alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        const uint64_t aligned = (texture_upload_used + alignment - 1) & ~(alignment - 1);
        if (!texture_upload_slab || aligned + size > texture_upload_capacity) {
            texture_upload_data = map_buffer(texture_upload_slab, texture_upload_capacity, "texture upload slab");
            texture_upload_used = 0;
        } else texture_upload_used = aligned;
        offset = texture_upload_used;
        texture_upload_used += size;
        resource = texture_upload_slab;
        return texture_upload_data + offset;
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
    Com<ID3DBlob> compile(const char* entry, const char* target, const char* extra_macro = nullptr) {
        // bytecode cache: <dir>/scene_<entry>_<fnv1a of the source>.cso
        std::string built;
        const std::string& shader_src = scene_text_.empty() ? (built = scene_shader_text()) : scene_text_;
        std::string cache;
        if (!opt.shader_cache_dir.empty()) {
            uint64_t h = 1469598103934665603ull;
            if (maps_on) h ^= 0x6D61706D6174ull;       // the variant with the material-map code
            if (relief_level) h ^= 0x7061726C6C78ull;  // the variant with the parallax relief code
            if (relief_level > 1) h ^= 0x646973706C63ull;  // ... plus displacement (GDL_DISPLACE): its own bytecode
            if (character_level) h ^= 0x636861726163ull;  // GDL_CHARACTER_SHADING macro
            if (water_level) h ^= 0x666C756964737Full;    // GDL_FLUIDS macro: water off and on are different bytecode with the same text (GDL_SLIME_GLOW comes with slime text)
            if (extra_macro) for (const char* m = extra_macro; *m; ++m) { h ^= static_cast<uint8_t>(*m); h *= 1099511628211ull; }       // GDL_FLUID_*: the pixel shaders of fluid surfaces
            for (const char* p = shader_src.c_str(); *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char name[96];
            std::snprintf(name, sizeof name, "/scene_%s_%016llx.cso", entry, static_cast<unsigned long long>(h));
            cache = opt.shader_cache_dir + name;
            if (FILE* f = std::fopen(cache.c_str(), "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                Com<ID3DBlob> blob;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), blob.put())) && std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) {
                    std::fclose(f);
                    return blob;
                }
                std::fclose(f);
            }
        }
        Com<ID3DBlob> code, error;
        std::vector<D3D_SHADER_MACRO> macros;
        if (maps_on) macros.push_back({"GDL_MATERIAL_MAPS", "1"});
        if (relief_level) macros.push_back({"GDL_PARALLAX", "1"});
        if (relief_level > 1) macros.push_back({"GDL_DISPLACE", "1"});
        if (character_level) macros.push_back({"GDL_CHARACTER_SHADING", "1"});
        if (slime_level) macros.push_back({"GDL_SLIME_GLOW", "1"});     // living slimes light their surroundings (scene_slime.inl)
        if (water_level) macros.push_back({"GDL_FLUIDS", "1"});
        if (extra_macro) macros.push_back({extra_macro, "1"});
        macros.push_back({nullptr, nullptr});
        const HRESULT hr = D3DCompile(shader_src.data(), shader_src.size(), "scene_shader", macros.size() > 1 ? macros.data() : nullptr, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), error.put());
        if (FAILED(hr)) throw std::runtime_error(std::string("shader ") + entry + ": " + (error ? static_cast<const char*>(error->GetBufferPointer()) : "compile failed"));
        if (!cache.empty()) {
            gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        }
        return code;
    }
    // The scene shader variants on parallel threads (FXC compiles one shader on one thread). Serially a cold start compiled
    // them for 3 to 4 minutes at the menu's Medium level and longer at High, which held up the first start and the READY
    // prepare step (150 s limit). The text is built once on this thread (its builders set flags); the jobs only read it.
    struct CompileJob { Com<ID3DBlob>* out; const char* entry; const char* target; const char* macro; };
    void compile_parallel(std::vector<CompileJob>& jobs) {
        scene_text_ = scene_shader_text();
        const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
        const size_t threads = std::min<size_t>(jobs.size(), std::clamp(hw / 2u, 1u, 12u));   // FXC takes a few hundred MB per shader
        std::atomic<size_t> next{0};
        std::vector<std::exception_ptr> errors(jobs.size());
        const auto work = [&] {
            for (size_t i; (i = next.fetch_add(1)) < jobs.size();) {
                try { *jobs[i].out = compile(jobs[i].entry, jobs[i].target, jobs[i].macro); } catch (...) { errors[i] = std::current_exception(); }
            }
        };
        std::vector<std::thread> pool;
        for (size_t t = 1; t < threads; ++t) pool.emplace_back(work);
        work();
        for (std::thread& t : pool) t.join();
        scene_text_.clear();
        for (const auto& e : errors) if (e) std::rethrow_exception(e);
    }

    void init() {
        if (binding.device && binding.queue) {
            binding.device->AddRef(); *device.put() = binding.device;
            binding.queue->AddRef(); *queue.put() = binding.queue;
        } else {
            Com<IDXGIFactory6> factory;
            check(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(factory.put())), "CreateDXGIFactory2");
            Com<IDXGIAdapter1> adapter;
            if (binding.warp) check(factory->EnumWarpAdapter(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(adapter.put())), "EnumWarpAdapter");
            else check(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(adapter.put())), "EnumAdapterByGpuPreference");
            check(D3D12CreateDevice(adapter.get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(device.put())), "D3D12CreateDevice");
            D3D12_COMMAND_QUEUE_DESC qd{};
            check(device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(queue.put())), "CreateCommandQueue");
        }
        if (rt_requested > 0 || rt_gi_requested > 0 || rt_pt_requested > 0) {
            // the lighting needs single-sample targets: anti-aliasing comes from DLAA / DLSS / FSR / XeSS with it on
            if (gdl::rt::device_supported(device.get(), &rt_why)) opt.msaa = 1;
            else {
                std::fprintf(stderr, "scene renderer: ray-traced lighting not available: %s\n", rt_why.c_str());
                rt_requested = rt_gi_requested = rt_pt_requested = 0;
            }
        }
        const unsigned requested_samples = opt.msaa;
        // All scene targets and their PSOs must agree on the sample count.
        opt.msaa = requested_samples >= 8 ? 8 : requested_samples >= 4 ? 4 : requested_samples >= 2 ? 2 : 1;
        while (opt.msaa > 1) {
            bool supported = true;
            for (const DXGI_FORMAT format : {kColour, kMotion, kDepth, kAccum}) {
                D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{format, opt.msaa};
                if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) ||
                    levels.NumQualityLevels == 0) {
                    supported = false;
                    break;
                }
            }
            if (supported) break;
            opt.msaa /= 2;
        }
        if (opt.msaa != requested_samples)
            std::fprintf(stderr, "scene renderer: MSAA %ux requested, using %ux on this GPU\n", requested_samples, opt.msaa);
        for (FrameCtx& c : ctx)
            check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(c.alloc.put())), "CreateCommandAllocator");
        check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ctx[0].alloc.get(), nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(cmd.put())), "CreateCommandList");
        check(cmd->Close(), "Close");
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(fence.put())), "CreateFence");
        fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        // descriptor heaps
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = kRtvLoCopy + 1;   // 6..8: G-buffer, albedo and material; 9, 10: bloom; 11..13: water; 14: soft-shaft depth copy; 15: arcade destination copy
        check(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(rtv_heap.put())), "rtv heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; hd.NumDescriptors = 4;   // scene, arcade-grid smoke, 2D layer, read-only scene
        check(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(dsv_heap.put())), "dsv heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = kSrvCount; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        check(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(srv_heap.put())), "srv heap");
        rtv_inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        srv_inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        // internal targets (colour, motion, depth, smoke accumulation); the results are delivered
        // into the single-sample targets of the caller at the end of each frame
        const uint32_t w = opt.width, h = opt.height, n = opt.msaa;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = kColour;
        colour = committed(tex_desc(w, h, kColour, n, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "colour target");
        cv.Format = kMotion;
        motion = committed(tex_desc(w, h, kMotion, n, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "motion target");
        cv.Format = kAccum;
        accum = committed(tex_desc(w, h, kAccum, n, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "accumulation target");
        D3D12_CLEAR_VALUE dv{};
        dv.Format = kDepth; dv.DepthStencil.Depth = 0.0f;
        depth = committed(tex_desc(w, h, DXGI_FORMAT_R32_TYPELESS, n, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dv, "depth target");
        if (n > 1) {
            colour_res = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "colour resolve");
            motion_res = committed(tex_desc(w, h, kMotion, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "motion resolve");
            accum_res = committed(tex_desc(w, h, kAccum, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "accumulation resolve");
        }
        dst_copy = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "destination copy");
        device->CreateRenderTargetView(colour.get(), nullptr, rtv(0));
        device->CreateRenderTargetView(motion.get(), nullptr, rtv(1));
        device->CreateRenderTargetView(accum.get(), nullptr, rtv(2));
        D3D12_DEPTH_STENCIL_VIEW_DESC dsd{};
        dsd.Format = kDepth; dsd.ViewDimension = n > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth.get(), &dsd, dsv_heap->GetCPUDescriptorHandleForHeapStart());
        dsd.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH;
        device->CreateDepthStencilView(depth.get(), &dsd, dsv_at(3));
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_FLOAT; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.ViewDimension = n > 1 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (n == 1) sd.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(depth.get(), &sd, srv_cpu(kSrvDepth));
        device->CreateShaderResourceView(dst_copy.get(), nullptr, srv_cpu(kSrvDst));
        device->CreateShaderResourceView(n > 1 ? colour_res.get() : colour.get(), nullptr, srv_cpu(kSrvPostCol));
        device->CreateShaderResourceView(n > 1 ? motion_res.get() : motion.get(), nullptr, srv_cpu(kSrvPostMv));
        device->CreateShaderResourceView(n > 1 ? accum_res.get() : accum.get(), nullptr, srv_cpu(kSrvAccum));
        soft_on = opt.transparent_surfaces && opt.three_d && !opt.exact565 && !(std::getenv("GDL_SCENE_SOFT_SHAFTS") && std::atoi(std::getenv("GDL_SCENE_SOFT_SHAFTS")) == 0);
        spfx_resolve_options();                       // special_fx: level and switches (spfx_core.inl); its L1 soft fade uses the depth copy
        spfx.soft = spfx.level > 0;
        spfx_palettes = spfx.level > 0;
        if (soft_on || spfx.soft) {
            soft_depth = committed(tex_desc(w, h, DXGI_FORMAT_R32_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "soft shaft depth copy");
            device->CreateRenderTargetView(soft_depth.get(), nullptr, rtv(14));
            device->CreateShaderResourceView(soft_depth.get(), nullptr, srv_cpu(kSrvSoftBlock));
        }
        water_on = water_level > 0 && n == 1 && opt.three_d && !opt.exact565;
        if (water_on) {
            // surface targets of the water pass: colour + alpha (the draw as the game would blend it), wave normal + view depth
            // + coverage, geometric normal; the depth of the opaque scene is copied here for the resolve
            D3D12_CLEAR_VALUE wc{};
            wc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            water_base = committed(tex_desc(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &wc, "water colour");
            water_surf = committed(tex_desc(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &wc, "water surface");
            wc.Format = DXGI_FORMAT_R16G16_FLOAT;
            water_geo = committed(tex_desc(w, h, DXGI_FORMAT_R16G16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &wc, "water geometry");
            water_depth = committed(tex_desc(w, h, DXGI_FORMAT_R32_TYPELESS, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "water depth copy");
            device->CreateRenderTargetView(water_base.get(), nullptr, rtv(11));
            device->CreateRenderTargetView(water_surf.get(), nullptr, rtv(12));
            device->CreateRenderTargetView(water_geo.get(), nullptr, rtv(13));
            device->CreateShaderResourceView(water_base.get(), nullptr, srv_cpu(kSrvWaterBase));
            device->CreateShaderResourceView(water_surf.get(), nullptr, srv_cpu(kSrvWaterSurf));
            device->CreateShaderResourceView(water_depth.get(), &sd, srv_cpu(kSrvWaterBlock));
            device->CreateShaderResourceView(water_base.get(), nullptr, srv_cpu(kSrvWaterBlock + 1));      // ray-traced reflection / refraction: neutral until the ray-traced pass owns them
            device->CreateShaderResourceView(water_base.get(), nullptr, srv_cpu(kSrvWaterBlock + 2));
            device->CreateShaderResourceView(water_geo.get(), nullptr, srv_cpu(kSrvWaterBlock + 3));
        }

        // arcade-grid smoke targets: the game width in arcade pixels (512 at 4:3, 683 at 16:9) x 384
        lo_w = static_cast<uint32_t>(std::ceil(game_w - 0.01f)); lo_h = 384;
        cv.Format = kColour;
        lo_colour = committed(tex_desc(lo_w, lo_h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "arcade colour");
        lo_copy = committed(tex_desc(lo_w, lo_h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "arcade destination copy");
        lo_base = committed(tex_desc(lo_w, lo_h, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "arcade base");
        cv.Format = kAccum;
        lo_ratio = committed(tex_desc(lo_w, lo_h, kAccum, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, "arcade ratio");
        lo_smooth = committed(tex_desc(lo_w, lo_h, kAccum, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, "arcade smooth ratio");
        lo_depth = committed(tex_desc(lo_w, lo_h, DXGI_FORMAT_R32_TYPELESS, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dv, "arcade depth");
        device->CreateRenderTargetView(lo_colour.get(), nullptr, rtv(3));
        device->CreateRenderTargetView(lo_ratio.get(), nullptr, rtv(4));
        device->CreateRenderTargetView(lo_smooth.get(), nullptr, rtv(5));
        device->CreateRenderTargetView(lo_copy.get(), nullptr, rtv(kRtvLoCopy));    // refreshed by a draw (smoke_lo_copy)
        D3D12_DEPTH_STENCIL_VIEW_DESC ldsd{};
        ldsd.Format = kDepth; ldsd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(lo_depth.get(), &ldsd, dsv_at(1));
        device->CreateShaderResourceView(lo_colour.get(), nullptr, srv_cpu(kSrvLoColour));
        device->CreateShaderResourceView(lo_copy.get(), nullptr, srv_cpu(kSrvLoCopy));
        device->CreateShaderResourceView(lo_base.get(), nullptr, srv_cpu(kSrvLoBase));
        device->CreateShaderResourceView(lo_ratio.get(), nullptr, srv_cpu(kSrvLoRatio));
        device->CreateShaderResourceView(lo_smooth.get(), nullptr, srv_cpu(kSrvLoSmooth));
        bloom_on = opt.material_model != 0 && !opt.exact565;
        load_material_pack();
        load_props();
        if (bloom_on) {
            bloom_w = std::max(1u, (w + 3) / 4); bloom_h = std::max(1u, (h + 3) / 4);
            D3D12_CLEAR_VALUE bc{}; bc.Format = DXGI_FORMAT_R11G11B10_FLOAT;
            bloom_a = committed(tex_desc(bloom_w, bloom_h, bc.Format, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &bc, "bloom a");
            bloom_b = committed(tex_desc(bloom_w, bloom_h, bc.Format, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &bc, "bloom b");
            device->CreateRenderTargetView(bloom_a.get(), nullptr, rtv(9));
            device->CreateRenderTargetView(bloom_b.get(), nullptr, rtv(10));
            device->CreateShaderResourceView(bloom_a.get(), nullptr, srv_cpu(kSrvBloomA));
            device->CreateShaderResourceView(bloom_b.get(), nullptr, srv_cpu(kSrvBloomB));
        }

        // buffers
        vb_static_p = map_buffer(vb_static, kStaticVb, "static vertices");
        ib_static_p = map_buffer(ib_static, kStaticIb, "static indices");
        if (rt_requested > 0 || rt_gi_requested > 0 || rt_pt_requested > 0) {
            // G-buffer (view normal, shade terms, class) and albedo of the opaque surfaces, read by the lighting
            cv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; cv.Color[0] = cv.Color[1] = cv.Color[2] = cv.Color[3] = 0.0f;
            gbuf = committed(tex_desc(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "rt gbuffer");
            cv.Format = kColour;
            albedo = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "rt albedo");
            material = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "rt material");
            device->CreateRenderTargetView(gbuf.get(), nullptr, rtv(6));
            device->CreateRenderTargetView(albedo.get(), nullptr, rtv(7));
            device->CreateRenderTargetView(material.get(), nullptr, rtv(8));
            device->CreateShaderResourceView(gbuf.get(), nullptr, srv_cpu(kSrvGbuf));
            device->CreateShaderResourceView(albedo.get(), nullptr, srv_cpu(kSrvAlbedo));
            device->CreateShaderResourceView(material.get(), nullptr, srv_cpu(kSrvMaterial));
            try {
                rt = std::make_unique<gdl::rt::RtLighting>(device.get(), srv_heap.get(), kSrvRt, w, h, vb_static.get(), ib_static.get(),
                                                           rt_pt_requested > 0);
                rt_level = rt_requested;
                rt_gi_level = rt_gi_requested;
                rt_pt_level = rt_pt_requested;
            } catch (const std::exception& e) {
                rt_why = e.what();
                std::fprintf(stderr, "scene renderer: ray-traced lighting not available: %s\n", e.what());
            }
        }
        if (rt) delit_configure();
        if (water_on && water_level >= 3 && rt) {
            try {
                rt_water = std::make_unique<gdl::rt::RtWater>(device.get(), srv_heap.get(), kSrvWaterUav, w, h);
                device->CreateShaderResourceView(rt_water->reflection(), nullptr, srv_cpu(kSrvWaterBlock + 1));
                device->CreateShaderResourceView(rt_water->refraction(), nullptr, srv_cpu(kSrvWaterBlock + 2));
            } catch (const std::exception& e) {
                std::fprintf(stderr, "scene renderer: ray-traced water not available: %s\n", e.what());
            }
        }
        for (FrameCtx& c : ctx) {
            c.vb_dyn_p = map_buffer(c.vb_dyn, kDynVb, "dynamic vertices");
            c.cb_draw_p = map_buffer(c.cb_draw, static_cast<uint64_t>(kDrawStride) * kMaxDraws, "draw constants");
            c.cb_frame_p = map_buffer(c.cb_frame, 4096, "frame constants");
            c.query_buf = committed(buffer_desc(8 * (2 + kPassMarks)), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "query buffer");
        }
        pass_profiler_open();     // GDL_SCENE_GPU_PASSES (scene_perf.inl)
        D3D12_QUERY_HEAP_DESC qh{};
        qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 2 + kPassMarks;
        check(device->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(query_heap.put())), "query heap");

        if (interactive_level > 0 && opt.three_d && !opt.exact565) {
            try {
                ripples = std::make_unique<RippleSim>(device.get(), srv_heap.get(), kSrvRipples, kSrvRipples + 1, kSrvRipples + 2, kSrvRipples + 3, opt.shader_cache_dir);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "scene renderer: interactive surfaces not available: %s\n", e.what());
            }
        }
        color_grading_level = opt.exact565 ? 0 : choice_level(opt.color_grading, std::getenv("GDL_SCENE_COLOR_GRADING"),
                                                              {"off", "subtle", "gothic"});
        if (opt.three_d && !opt.exact565 && (color_grading_level > 0 || (character_level >= 2 && rt))) {
            if (!grade_pass.init(device.get(), kColour, opt.msaa, opt.shader_cache_dir))
                std::fprintf(stderr, "scene renderer: grade/SSSSS pass not available\n");
        }
        // root signature: b0 per draw, b1 per frame, t0 / t1 / t2 / t3..t6 / t7 tables, four static samplers
        D3D12_DESCRIPTOR_RANGE ranges[5]{};
        for (int k = 0; k < 4; ++k) { ranges[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[k].NumDescriptors = 1; ranges[k].BaseShaderRegister = k; }
        ranges[3].NumDescriptors = kMapCount; ranges[3].BaseShaderRegister = 3;        // authored material maps: t3..t6
        ranges[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[4].NumDescriptors = 1; ranges[4].BaseShaderRegister = 7; // interactive ripple/footprint map: t7
        D3D12_ROOT_PARAMETER params[7]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; params[0].Descriptor.ShaderRegister = 0;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; params[1].Descriptor.ShaderRegister = 1;
        for (int k = 0; k < 5; ++k) {
            params[2 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[2 + k].DescriptorTable.NumDescriptorRanges = 1; params[2 + k].DescriptorTable.pDescriptorRanges = &ranges[k];
            params[2 + k].ShaderVisibility = k == 3 ? D3D12_SHADER_VISIBILITY_ALL : D3D12_SHADER_VISIBILITY_PIXEL;   // the height map is read by the domain shader too
        }
        D3D12_STATIC_SAMPLER_DESC samplers[4]{};
        for (int k = 0; k < 4; ++k) {
            D3D12_STATIC_SAMPLER_DESC& s = samplers[k];
            s.Filter = opt.aniso > 1 ? D3D12_FILTER_ANISOTROPIC : (opt.mips ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT);
            s.MaxAnisotropy = opt.aniso > 1 ? std::min(opt.aniso, 16u) : 1;
            s.AddressU = (k & 1) ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            s.AddressV = (k & 2) ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = k; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        }
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 7; rd.pParameters = params; rd.NumStaticSamplers = 4; rd.pStaticSamplers = samplers;
        rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        Com<ID3DBlob> blob, error;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.put(), error.put())))
            throw std::runtime_error(std::string("root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?"));
        check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(root.put())), "CreateRootSignature");

        {   // the scene shader variants, slowest first (compile_parallel)
            std::vector<CompileJob> jobs;
            static const char* const fk[4] = {nullptr, "GDL_FLUID_LAVA", "GDL_FLUID_ICE", "GDL_FLUID_MISC"};
            if (rt) jobs.push_back({&ps_rt, "PSRT", "ps_5_0", nullptr});
            if (const char* e = std::getenv("GDL_SCENE_EARLY_Z")) solid_on = std::atoi(e) != 0;
            if (const char* e = std::getenv("GDL_SCENE_LIGHTING_MOOD_DEBUG")) if (std::atoi(e) != 0) solid_on = false;    // its measurement view discards pixels
            if (water_on && rt) for (int k = 1; k < 4; ++k) jobs.push_back({&ps_rt_fluid[k], "PSRT", "ps_5_0", fk[k]});
            if (slime_level && rt) jobs.push_back({&ps_rt_slime, "PSRT", "ps_5_0", "GDL_SLIME"});   // living slime cards (scene_slime.inl)
            jobs.push_back({&ps, "PS", "ps_5_0", nullptr});
            if (water_on) for (int k = 1; k < 4; ++k) jobs.push_back({&ps_fluid[k], "PS", "ps_5_0", fk[k]});
            if (slime_level) jobs.push_back({&ps_slime, "PS", "ps_5_0", "GDL_SLIME"});
            if (rt && solid_on) {
                if (relief_level > 0 || weathering_level > 0) jobs.push_back({&ps_rt_solid_pom, "PSRT", "ps_5_0", "GDL_RT_SOLID_POM"});
                jobs.push_back({&ps_rt_solid_world, "PSRT", "ps_5_0", "GDL_RT_SOLID_WORLD"});
            }
            if (water_on) { jobs.push_back({&ps_water, "PSWater", "ps_5_0", "GDL_WATER_PASS"}); jobs.push_back({&ps_water_resolve, "PSWaterResolve", "ps_5_0", nullptr}); }
            if (relief_level > 1) { jobs.push_back({&hs_disp, "HS", "hs_5_0", nullptr}); jobs.push_back({&ds_disp, "DS", "ds_5_0", nullptr}); }
            if (opt.geometry_detail >= 3 && !opt.exact565) { jobs.push_back({&hs_pn, "HSPN", "hs_5_0", "GDL_PN_TESS"}); jobs.push_back({&ds_pn, "DSPN", "ds_5_0", "GDL_PN_TESS"}); }
            if (opt.particle_quality) jobs.push_back({&gs_particle, opt.particle_quality > 1 ? "GSParticleUltra" : "GSParticle", "gs_5_0", nullptr});
            jobs.push_back({&ps_mask, "PSMask", "ps_5_0", nullptr});
            jobs.push_back({&vs, "VS", "vs_5_0", nullptr});
            compile_parallel(jobs);
            if (solid_on) {
                ps_solid = early_z_blob(ps.get()); ps_rt_solid = early_z_blob(ps_rt.get());
                if (!ps_solid) std::fprintf(stderr, "scene: early depth test not available (pixel shader container not recognised)%s", "\n");
                for (int k = 1; k < 4; ++k) { ps_fluid_solid[k] = early_z_blob(ps_fluid[k].get()); ps_rt_fluid_solid[k] = early_z_blob(ps_rt_fluid[k].get()); }
            }
        }
        if (soft_on || spfx.soft) ps_soft_depth = compile(opt.msaa > 1 ? "PSSoftDepthMS" : "PSSoftDepth", "ps_5_0");
        vs_post = compile("VSPost", "vs_5_0"); ps_accum = compile("PSAccum", "ps_5_0"); ps_smoke = compile("PSSmoke", "ps_5_0");
        ps_deliver = compile(opt.msaa > 1 ? "PSDeliverMS" : "PSDeliver", "ps_5_0");
        ps_down = compile("PSDown", "ps_5_0");
        ps_down_depth = compile(opt.msaa > 1 ? "PSDownDepthMS" : "PSDownDepth", "ps_5_0");
        ps_ratio = compile("PSRatio", "ps_5_0"); ps_smooth = compile("PSSmooth", "ps_5_0"); ps_apply = compile("PSApply", "ps_5_0");
        ps_lo_refresh = compile("PSLoRefresh", "ps_5_0");
        pso_deliver = make_special(kSpDeliver);
        pso_smoke = make_special(kSpSmoke);
        pso_accum = make_special(kSpAccum);
        pso_mask = make_special(kSpMask);
        if (spfx.level) pso_node_mask = make_special(kSpNodeMask);
        if (water_on) {
            pso_water_surface = make_special(kSpWaterSurface);
            pso_water_surface_nocull = make_special(kSpWaterSurfaceNoCull);
            pso_water_surface_z = make_special(kSpWaterSurfaceZ);
            pso_water_surface_z_nocull = make_special(kSpWaterSurfaceZNoCull);
            pso_water_resolve = make_special(kSpWaterResolve);
        }
        if (soft_on || spfx.soft) pso_soft_depth = make_special(kSpSoftDepth);
        pso_layer = make_special(kSpLayer);
        pso_layer_add = make_special(kSpLayerAdd);
        pso_down = make_special(kSpDown);
        pso_down_depth = make_special(kSpDownDepth);
        pso_lo_exact = make_special(kSpLoExact);
        pso_lo_exact_noz = make_special(kSpLoExactNoZ);
        pso_lo_refresh = make_special(kSpLoRefresh);
        pso_ratio = make_special(kSpRatio);
        pso_smooth = make_special(kSpSmooth);
        pso_apply = make_special(kSpApply);
        fx_init();
        pfx_init();
        spfx_init();
        sky_init();
        exposure_init();   // [exposure] auto exposure, tone curve and its bloom (scene_exposure.inl); nothing exists when off
        // [exposure] the lighting mood decides how far the eye may open in an unlit room (NEXTGEN_OPTIONS_exposure.md section 4)
        relight_.exposure(exposure_mood, rt_level > 0 || rt_pt_level > 0);   // [lightfix] per-mood limits live in scene_relight.h (also per frame)
        if (bloom_on) {
            ps_bloom_down = compile("PSBloomDown", "ps_5_0"); ps_bloom_h = compile("PSBloomBlurH", "ps_5_0");
            ps_bloom_v = compile("PSBloomBlurV", "ps_5_0"); ps_bloom_add = compile("PSBloomAdd", "ps_5_0");
            pso_bloom_down = make_special(kSpBloomDown); pso_bloom_h = make_special(kSpBloomH);
            pso_bloom_v = make_special(kSpBloomV); pso_bloom_add = make_special(kSpBloomAdd);
        }
        if (opt.precreate_states) {
            // every state object the draw rules can ask for, so that no frame waits for a compile
            static const uint8_t blends[5][2] = {{1, 5}, {4, 1}, {1, 4}, {2, 0}, {4, 0}};
            for (const auto& b : blends)
                for (int dt = 0; dt < 2; ++dt)
                    for (int zw = 0; zw < 2; ++zw)
                        for (int cull = 0; cull < 2; ++cull)
                            for (int a2c = 0; a2c < ((opt.msaa > 1 && b[0] == 4 && b[1] == 0) ? 2 : 1); ++a2c) {
                                DrawState st;
                                st.blend_src = b[0]; st.blend_dst = b[1]; st.depth_test = dt != 0; st.zwrite = zw != 0;
                                pso(st, a2c != 0, cull != 0, false);
                                if (rt) { rt_frame = true; n_targets = 5; pso(st, a2c != 0, cull != 0, false); rt_frame = false; n_targets = 2; }
                                if (gs_particle) {
                                    pso(st, a2c != 0, cull != 0, true);
                                    if (rt) { rt_frame = true; n_targets = 5; pso(st, a2c != 0, cull != 0, true); rt_frame = false; n_targets = 2; }
                                }
                            }
        }
    }

    // kSpDeliver: colour + motion + depth of the caller; kSpSmoke: smoke replay into the colour target;
    // kSpAccum: smoke accumulation; kSpLayer: 2D layer; kSpDown .. kSpApply: arcade-grid smoke (see the shader)
    Com<ID3D12PipelineState> make_special(int kind) {
        static const D3D12_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        };
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root.get();
        const bool water_surface = kind == kSpWaterSurface || kind == kSpWaterSurfaceNoCull || kind == kSpWaterSurfaceZ || kind == kSpWaterSurfaceZNoCull;
        const bool fullscreen = kind != kSpAccum && kind != kSpLayer && kind != kSpLayerAdd && kind != kSpLoExact && kind != kSpLoExactNoZ && kind != kSpMask && kind != kSpNodeMask && !water_surface;
        ID3DBlob* v = fullscreen ? vs_post.get() : vs.get();
        ID3DBlob* p = (kind == kSpMask || kind == kSpNodeMask) ? ps_mask.get() : kind == kSpDeliver ? ps_deliver.get() : kind == kSpSmoke ? ps_smoke.get() : kind == kSpAccum ? ps_accum.get() :
                      kind == kSpDown ? ps_down.get() : kind == kSpDownDepth ? ps_down_depth.get() : kind == kSpRatio ? ps_ratio.get() :
                      kind == kSpSmooth ? ps_smooth.get() : kind == kSpApply ? ps_apply.get() : ps.get();
        if (water_surface) p = ps_water.get(); else if (kind == kSpWaterResolve) p = ps_water_resolve.get();
        if (kind == kSpSoftDepth) p = ps_soft_depth.get();
        if (kind == kSpLoRefresh) p = ps_lo_refresh.get();
        if (kind == kSpBloomDown) p = ps_bloom_down.get(); else if (kind == kSpBloomH) p = ps_bloom_h.get();
        else if (kind == kSpBloomV) p = ps_bloom_v.get(); else if (kind == kSpBloomAdd) p = ps_bloom_add.get();
        d.VS = {v->GetBufferPointer(), v->GetBufferSize()};
        d.PS = {p->GetBufferPointer(), p->GetBufferSize()};
        // Not on the arcade-grid smoke path (kSpLoExact*): each particle there reads a destination copy of its own
        // bounding box only, so decorative copies outside it multiplied against nothing and cut black bands into
        // the picture. Smoke stays the exact authored effect; the copies decorate the other particle kinds.
        if (gs_particle && (kind == kSpMask || kind == kSpAccum))
            d.GS = {gs_particle->GetBufferPointer(), gs_particle->GetBufferSize()};
        d.BlendState.IndependentBlendEnable = TRUE;
        for (int k = 0; k < 3; ++k) d.BlendState.RenderTarget[k].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.SampleDesc.Count = 1;
        if (!fullscreen) d.InputLayout = {layout, 5};
        if (water_surface) {
            // water surfaces into their own targets: no blending (the resolve does it), tested against the opaque depth, no depth write
            d.NumRenderTargets = 3;
            d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[2] = DXGI_FORMAT_R16G16_FLOAT;
            d.DSVFormat = kDepth;
            d.RasterizerState.FrontCounterClockwise = TRUE;
            d.RasterizerState.CullMode = (kind == kSpWaterSurface || kind == kSpWaterSurfaceZ) ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
            d.DepthStencilState.DepthEnable = TRUE;
            d.DepthStencilState.DepthWriteMask = (kind == kSpWaterSurfaceZ || kind == kSpWaterSurfaceZNoCull) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else if (kind == kSpSoftDepth) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
        } else if (kind == kSpWaterResolve) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour;
        } else if (kind == kSpMask) {
            // particle coverage into the single-sample mask of the caller, tested against the delivered depth
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8_UNORM; d.DSVFormat = kDepth;
            b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_MAX;
            b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ONE;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else if (kind == kSpNodeMask) {
            // special_fx node mask: coverage of whole objects into an R8 target of a layer, no depth (the silhouette in full)
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8_UNORM;
            b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_MAX;
            b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else if (kind == kSpDeliver) {
            d.NumRenderTargets = 2; d.RTVFormats[0] = kColour; d.RTVFormats[1] = kMotion; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        } else if (kind == kSpSmoke) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.SampleDesc.Count = opt.msaa;
        } else if (kind == kSpDown || kind == kSpLoRefresh) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour;
        } else if (kind == kSpDownDepth) {
            d.NumRenderTargets = 0; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        } else if (kind == kSpLoExact || kind == kSpLoExactNoZ) {
            // one particle through the exact path of PS on the arcade grid: no blending (the shader blends
            // against the destination copy), depth-tested against the downsampled scene depth
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = kind == kSpLoExact; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else if (kind == kSpRatio || kind == kSpSmooth) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kAccum;
        } else if (kind == kSpApply) {
            // destination * ratio, per sample when the target is multisampled
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.SampleDesc.Count = opt.msaa;
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ZERO; b.DestBlend = D3D12_BLEND_SRC_COLOR;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else if (kind == kSpBloomDown || kind == kSpBloomH || kind == kSpBloomV) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R11G11B10_FLOAT;
        } else if (kind == kSpBloomAdd) {
            // glow into the scene colour as a screen blend (src * (1 - dst) + dst), per sample when multisampled:
            // plain addition clipped large emitters (lava fields) to flat yellow; screen lights the dark surroundings
            // and leaves already-bright texture detail intact
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.SampleDesc.Count = opt.msaa;
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_INV_DEST_COLOR; b.DestBlend = D3D12_BLEND_ONE;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else if (kind == kSpAccum) {
            // additive: sum of -log2(factor) and layer count; depth-tested against the scene, no depth write
            d.NumRenderTargets = 1; d.RTVFormats[0] = kAccum; d.DSVFormat = kDepth; d.SampleDesc.Count = opt.msaa;
            d.RasterizerState.MultisampleEnable = opt.msaa > 1;
            b.BlendEnable = TRUE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ONE;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else {
            // 2D layer: "over" into a transparent target; the result is premultiplied colour with coverage in alpha.
            // Depth-tested and written like the blits in the frame buffer (reverse-Z, round 8): the game relies on
            // it, e.g. the map screen draws its HUD panels before a farther full-screen picture.
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_SRC_ALPHA; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            if (kind == kSpLayerAdd) {
                // turbo cues: light added over the HUD in the layer (premultiplied: colour x alpha added, coverage kept, so the
                // composite adds it over the picture as well); no depth test (drawn last, over its own gauge and portrait)
                b.DestBlend = D3D12_BLEND_ONE; b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
                d.DepthStencilState.DepthEnable = FALSE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            }
        }
        Com<ID3D12PipelineState> out;
        check(device->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(out.put())), "special pipeline");
        return out;
    }

    ID3D12PipelineState* pso(const DrawState& st, bool a2c, bool cull, bool particle) {
        const bool exact = opt.exact565;
        const uint32_t key = (exact ? 0u : (st.blend_src | st.blend_dst << 4)) | (st.depth_test ? 0x100u : 0) | (st.zwrite ? 0x200u : 0) |
                             (a2c ? 0x400u : 0) | (cull ? 0x800u : 0) | ((no_motion && st.zwrite) ? 0x1000u : 0) |
                             (rt_frame ? 0x2000u : 0) | (particle ? 0x4000u : 0) | (tess_mode == 1u ? 0x20000u : 0u) | (tess_mode == 2u ? 0x8000000u : 0u) |
                             ((glow_overlay && rt_frame && st.zwrite) ? 0x40000u : 0u) |
                             ((cutout_overlay && !glow_overlay && rt_frame && st.zwrite) ? 0x80000u : 0u) |
                             ((glow_overlay && !exact) ? 0x100000u : 0u) | (fluid_draw << 21) | (slime_draw ? 0x800000u : 0u) | (static_cast<uint32_t>(solid_variant) << 25);
        auto it = psos.find(key);
        if (it != psos.end()) return it->second.get();
        static const D3D12_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        };
        static const D3D12_BLEND src_map[8] = {D3D12_BLEND_ZERO, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_DEST_COLOR, D3D12_BLEND_ONE,
                                               D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_INV_DEST_COLOR, D3D12_BLEND_ONE};
        static const D3D12_BLEND dst_map[8] = {D3D12_BLEND_ZERO, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_SRC_COLOR, D3D12_BLEND_ZERO,
                                               D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_INV_SRC_COLOR, D3D12_BLEND_ZERO};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root.get();
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        if (particle && gs_particle) d.GS = {gs_particle->GetBufferPointer(), gs_particle->GetBufferSize()};
        ID3DBlob* pblob = rt_frame ? ps_rt.get() : ps.get();
        if (fluid_draw) { ID3DBlob* f = rt_frame ? ps_rt_fluid[fluid_draw].get() : ps_fluid[fluid_draw].get(); if (f) pblob = f; }
        if (slime_draw) { ID3DBlob* f = rt_frame ? ps_rt_slime.get() : ps_slime.get(); if (f) pblob = f; }   // scene_slime.inl
        if (solid_variant) {
            ID3DBlob* f = nullptr;
            if (fluid_draw) f = rt_frame ? ps_rt_fluid_solid[fluid_draw].get() : ps_fluid_solid[fluid_draw].get();
            else if (rt_frame) {
                if (solid_variant == 2) f = ps_rt_solid_world.get();
                else if (solid_variant == 3) f = ps_rt_solid_pom.get();
                else f = ps_rt_solid.get();
            } else f = ps_solid.get();
            if (f) pblob = f;
        }
        d.PS = {pblob->GetBufferPointer(), pblob->GetBufferSize()};
        if (tess_mode == 1u && hs_disp && ds_disp) {
            d.HS = {hs_disp->GetBufferPointer(), hs_disp->GetBufferSize()};
            d.DS = {ds_disp->GetBufferPointer(), ds_disp->GetBufferSize()};
        } else if (tess_mode == 2u && hs_pn && ds_pn) {
            d.HS = {hs_pn->GetBufferPointer(), hs_pn->GetBufferSize()};
            d.DS = {ds_pn->GetBufferPointer(), ds_pn->GetBufferSize()};
        }
        d.BlendState.IndependentBlendEnable = TRUE;
        d.BlendState.AlphaToCoverageEnable = a2c;
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = !exact && !(st.blend_src == 4 && st.blend_dst == 0);
        b.SrcBlend = src_map[st.blend_src & 7]; b.DestBlend = dst_map[st.blend_dst & 7]; b.BlendOp = D3D12_BLEND_OP_ADD;
        if (!exact && opt.blend_bias && st.blend_src == 1) b.SrcBlend = D3D12_BLEND_ONE;     // the shader premultiplies (blend bias, PS)
        b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlendAlpha = D3D12_BLEND_ZERO; b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        // motion vectors are written by depth-writing draws only (opaque surfaces own the vector), and never by particles
        d.BlendState.RenderTarget[1].RenderTargetWriteMask = (st.zwrite && !no_motion) ? D3D12_COLOR_WRITE_ENABLE_ALL : 0;
        // the G-buffer of the ray-traced lighting belongs to the same draws as the motion vector (opaque surfaces)
        d.BlendState.RenderTarget[2].RenderTargetWriteMask = d.BlendState.RenderTarget[1].RenderTargetWriteMask;
        d.BlendState.RenderTarget[3].RenderTargetWriteMask = d.BlendState.RenderTarget[1].RenderTargetWriteMask;
        d.BlendState.RenderTarget[4].RenderTargetWriteMask = d.BlendState.RenderTarget[1].RenderTargetWriteMask;
        if (glow_overlay && !exact) {
            // luminous glow card (F_GLOW_CARD, PS glow_card_light): premultiplied (ONE / INV_SRC_ALPHA, colour only). Alpha is
            // the card's solid art only (pole, sticks, logs); its light is added on top, never the arcade SRC_ALPHA /
            // INV_SRC_ALPHA that darkened the water behind the card as its beacon pulsed down. The surface behind keeps
            // its motion vector
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; b.BlendOp = D3D12_BLEND_OP_ADD;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE; b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            d.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
        }
        if (cutout_overlay && !glow_overlay && rt_frame && st.zwrite) {
            // alpha-blended cut-out card (forest trees of the realm-select hub: blend 1/5, z write, no alpha test). Without this
            // the depth-writing card claimed the ray-tracing G-buffer over its whole quad and the composite relit the
            // transparent texels as a dark green panel behind every tree. Opaque texels own the G-buffer as the card's own
            // lit surface; the holes keep the surface behind. The card keeps its motion vector (it writes depth there too).
            for (int k = 2; k <= 4; ++k) {
                D3D12_RENDER_TARGET_BLEND_DESC& g = d.BlendState.RenderTarget[k];
                g.BlendEnable = TRUE; g.SrcBlend = D3D12_BLEND_SRC_ALPHA; g.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; g.BlendOp = D3D12_BLEND_OP_ADD;
                g.SrcBlendAlpha = D3D12_BLEND_ZERO; g.DestBlendAlpha = D3D12_BLEND_ONE; g.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                g.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            }
        }
        if (glow_overlay && rt_frame && st.zwrite) {
            // luminous glow card (F_GLOW_CARD): an alpha-tested G-buffer. Where the texel is at least half opaque (the lamp
            // head, its glow core) the card owns the G-buffer as self-lit art; elsewhere the surface seen through it keeps
            // everything. PSRT puts 0 / 1 in the alpha of the three targets (a blend factor only, never written); the
            // surface behind keeps its motion vector.
            d.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
            for (int k = 2; k <= 4; ++k) {
                D3D12_RENDER_TARGET_BLEND_DESC& g = d.BlendState.RenderTarget[k];
                g.BlendEnable = TRUE; g.SrcBlend = D3D12_BLEND_SRC_ALPHA; g.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; g.BlendOp = D3D12_BLEND_OP_ADD;
                g.SrcBlendAlpha = D3D12_BLEND_ZERO; g.DestBlendAlpha = D3D12_BLEND_ONE; g.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                g.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            }
        }
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = cull ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.RasterizerState.FrontCounterClockwise = TRUE;   // front = counter-clockwise as seen on screen (Voodoo sign rule folded into the index order)
        d.RasterizerState.MultisampleEnable = opt.msaa > 1;
        d.DepthStencilState.DepthEnable = st.depth_test || st.zwrite;
        // a glow card never writes depth: its quad would z-fail the alpha-sorted water drawn behind it (water holes around lanterns)
        d.DepthStencilState.DepthWriteMask = (st.zwrite && !(glow_overlay && !exact)) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        d.DepthStencilState.DepthFunc = st.depth_test ? D3D12_COMPARISON_FUNC_GREATER_EQUAL : D3D12_COMPARISON_FUNC_ALWAYS;   // reverse-Z
        d.InputLayout = {layout, 5};
        d.PrimitiveTopologyType = ((tess_mode == 1u && hs_disp) || (tess_mode == 2u && hs_pn)) ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 2; d.RTVFormats[0] = kColour; d.RTVFormats[1] = kMotion; d.DSVFormat = kDepth;
        if (rt_frame) {
            d.NumRenderTargets = 5;
            d.RTVFormats[2] = DXGI_FORMAT_R16G16B16A16_FLOAT;
            d.RTVFormats[3] = kColour;
            d.RTVFormats[4] = kColour;
        }
        d.SampleDesc.Count = opt.msaa;
        Com<ID3D12PipelineState> p;
        check(device->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(p.put())), "scene pipeline");
        ID3D12PipelineState* raw = p.get();
        psos.emplace(key, std::move(p));
        return raw;
    }

    void wait_value(uint64_t value) {
        if (fence->GetCompletedValue() < value) {
            check(fence->SetEventOnCompletion(value, fence_event), "SetEventOnCompletion");
            WaitForSingleObject(fence_event, INFINITE);
        }
    }
    // waits for everything submitted so far
    void wait() {
        if (!queue || !fence) return;
        ++fence_value;
        check(queue->Signal(fence.get(), fence_value), "Signal");
        wait_value(fence_value);
    }

    // ---- authored material maps
    static std::string executable_folder() {
        char path[MAX_PATH] = {};
        const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
        std::string s(path, n < MAX_PATH ? n : 0);
        const size_t slash = s.find_last_of("\\/");   // both separators: a Windows module path uses backslashes
        return slash == std::string::npos ? std::string(".") : s.substr(0, slash);
    }
    void load_material_pack() {
        if (!opt.material_model || opt.exact565) return;
        map_level = opt.material_maps >= 0 ? std::min(static_cast<unsigned>(opt.material_maps), 2u)
                                           : resolve_material_maps(std::getenv("GDL_SCENE_MATERIAL_MAPS"), opt.material_model);
        if (!map_level) return;
        const unsigned level = map_level;
        map_max_dim = level >= 2 ? 0 : 128;                                   // 0 = keep every level
        map_budget = static_cast<uint64_t>(level >= 2 ? 256 : 96) * 1024 * 1024;
        std::vector<std::string> candidates;
        if (!opt.material_pack_path.empty()) candidates.push_back(opt.material_pack_path);
        if (const char* env = std::getenv("GDL_SCENE_MATERIAL_PACK")) if (*env) candidates.push_back(env);
        candidates.push_back(executable_folder() + "/materials");
        candidates.push_back("materials");
        for (const std::string& c : candidates) {
            std::string why;
            if (pack.open(c, &why)) { maps_on = true; pack_status = "material pack " + pack.file(); break; }
            pack_status = "material pack: " + why;
        }
        if (debug_log || std::getenv("GDL_SCENE_MATERIAL_LOG"))
            std::fprintf(stderr, "scene renderer: %s (%zu entries, level %u, budget %llu MB)\n", pack_status.c_str(), pack.size(), level,
                         static_cast<unsigned long long>(map_budget >> 20));
    }
    // 3D pickup models (scene_props.h). GDL_SCENE_PROPS=1 turns them on (the pickup_models setting sets it); never in the
    // exact arcade mode. The pack is props3d/props3d.gdlprop beside the executable (+ props3d.gdlmat, the maps).
    void load_props() {
        if (opt.exact565) return;
        const char* env = std::getenv("GDL_SCENE_PROPS");
        const bool want_pickups = env && *env && *env != '0';
        const int want_world = opt.world_props >= 0 ? (opt.world_props > 0 ? 1 : 0) : [] {
            const char* w = std::getenv("GDL_SCENE_WORLD_PROPS");
            if (!w || !*w) return 0;
            std::string s(w);
            for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            return (s == "1" || s == "on" || s == "true" || s == "yes") ? 1 : 0;
        }();
        if (!want_pickups && !want_world) return;
        if (want_pickups) {
            std::vector<std::string> candidates;
            if (const char* p = std::getenv("GDL_SCENE_PROPS_PACK")) if (*p) candidates.push_back(p);
            candidates.push_back(executable_folder() + "/props3d/props3d.gdlprop");     // package
            candidates.push_back("assets/props3d/props3d.gdlprop");                      // repository (tools/props3d)
            for (const std::string& c : candidates) {
                std::string why;
                if (props.open(c, &why)) {
                    props_on = true;
                    props_status = "pickup models " + c + " (" + std::to_string(props.size()) + " models)";
                    const std::string maps = c.substr(0, c.size() - 8) + ".gdlmat";
                    if (opt.material_model && map_level && props_maps.open(maps, &why)) { maps_on = true; props_status += ", maps " + maps; }
                    break;
                }
                props_status = "pickup models: " + why;
            }
        }
        if (want_world) {
            std::vector<std::string> wcand;
            if (const char* p = std::getenv("GDL_SCENE_WORLD_PROPS_PACK")) if (*p) wcand.push_back(p);
            wcand.push_back(executable_folder() + "/props3d/world_props.gdlprop");
            wcand.push_back("assets/props3d/world_props.gdlprop");
            for (const std::string& c : wcand) {
                std::string why;
                const size_t before = props.size();
                if (props.append(c, &why)) {
                    props_on = true;
                    if (!want_pickups) props_status = "world props " + c + " (" + std::to_string(props.size() - before) + " models)";
                    else props_status += " + world props (" + std::to_string(props.size() - before) + " models)";
                    const std::string maps = c.substr(0, c.size() - 8) + ".gdlmat";
                    if (opt.material_model && map_level && props_world_maps.open(maps, &why)) { maps_on = true; props_status += ", maps " + maps; }
                    break;
                }
                if (!want_pickups) props_status = "world props: " + why;
            }
        }
        if (debug_log || std::getenv("GDL_SCENE_MATERIAL_LOG")) std::fprintf(stderr, "scene renderer: %s\n", props_status.c_str());
    }
    // World matrix of a 3D pickup model in place of its card (scene_props.h). The model stands on the card's lower edge,
    // its height is the card's height times the model's fit, it leans back from the camera (kPropLean) and turns about
    // its leaning axis: in step with the card's flipbook when the card has one (at kFlipSpeed), else at the model's spin
    // rate (phase from the item node).
    // icon: the item's icon meshes (scene_props.h gather()): the model stands on their lowest point, centred on their
    // bounds, as tall as they are times fit.
    Mat34 prop_world(const PropModel& m, const SceneObject& card, const Mesh& g, float time, const Mat34& cam, const PropLibrary::Icon* icon = nullptr) const {
        float lo = 1e30f, hi = -1e30f;
        for (size_t i = 0; i < g.vertex_count(); ++i) { lo = std::min(lo, g.pos[i * 3 + 1]); hi = std::max(hi, g.pos[i * 3 + 1]); }
        if (!(hi > lo)) { lo = -0.5f; hi = 0.5f; }
        const Mat34& w = card.world;
        const float sy = std::sqrt(w[3] * w[3] + w[4] * w[4] + w[5] * w[5]);         // length of the card's local y axis
        const float card_h = icon ? icon->height : (hi - lo) * (sy > 0.0f ? sy : 1.0f);
        // kPropFitBox: into the height and the width of what it replaces (a heap is wide and low; a model of other proportions must not spill over)
        const float fit_h = (icon && (m.flags & kPropFitBox)) ? std::min(card_h, icon->width / m.width) : card_h;
        const float pop = props.pop_scale(card, time);
        const float size = fit_h * m.fit * prop_pulse(m.flags, time) * pop;
        const float phase = static_cast<float>((card.parent * 2654435761u) >> 8) * (6.2831853f / 16777216.0f);
        // kPropPart: one particular draw of the item, followed in its own frame (scene_props.h part_world)
        if (m.flags & kPropPart) {
            Mat34 pw = PropLibrary::part_world(m, w, g);
            if (pop < 1.0f) for (int k = 0; k < 9; ++k) pw[k] *= pop;
            return pw;
        }
        // kPropGameYaw: the game turns this draw itself (power-up icons); take its yaw from the world x axis
        // kPropRock: flat things with no flipbook swing to and fro about facing the camera instead of turning right round,
        // so they are never seen edge-on
        float a = (m.flags & kPropGameYaw) ? (icon ? icon->yaw : std::atan2(-w[2], w[0]))
                : (m.flags & kPropRock) ? 0.85f * std::sin(m.spin * time + phase) : m.spin * time + phase;
        // A card that is a flipbook of the item turning (scene_props.h flip_turn): the model turns with the pictures, one
        // turn per kFlipCycles picture cycles (kFlipSpeed: half speed), whatever kPropRock / spin say, the same way round: the near side
        // goes towards the picture's left. The angle is the one of frame time props_time, extrapolated for other times
        // (the previous frame's motion vectors).
        float turn = 0.0f, rate = 0.0f, right[3] = {};
        const bool flip = !icon && !(m.flags & kPropGameYaw) && props.flip_turn(g, turn, rate);
        if (flip) {
            float mx = 0.0f, mu = 0.0f, sxu = 0.0f;              // the picture's right: the card's local x, signed by how u runs
            const size_t nv = std::min(g.vertex_count(), g.uv.size() / 2);
            for (size_t i = 0; i < nv; ++i) { mx += g.pos[i * 3]; mu += g.uv[i * 2]; }
            if (nv) { mx /= static_cast<float>(nv); mu /= static_cast<float>(nv); }
            for (size_t i = 0; i < nv; ++i) sxu += (g.pos[i * 3] - mx) * (g.uv[i * 2] - mu);
            for (int k = 0; k < 3; ++k) right[k] = (sxu < 0.0f ? -1.0f : 1.0f) * w[k];
            a = 6.2831853f * PropLibrary::kFlipSpeed * (turn + rate * (time - props_time));
        }
        // A card model leans back, its top away from the camera (as a card facing the camera would), by kPropLean of the camera's elevation as seen from the item: the game
        // looks down steeply, and seen from above an upright key or bottle shows mostly its top and stops reading as what
        // it is (the arcade's pictures were drawn from the side on upright cards). It turns about its own leaning axis.
        float u[3] = {0.0f, 1.0f, 0.0f}, e1[3] = {1.0f, 0.0f, 0.0f}, e2[3] = {0.0f, 0.0f, 1.0f};
        if (!icon) {
            const float dx = cam[9] - w[9], dy = cam[10] - w[10], dz = cam[11] - w[11], hl = std::sqrt(dx * dx + dz * dz);
            if (hl > 1e-3f && dy > 0.0f) {
                const float th = PropLibrary::kPropLean * std::atan2(dy, hl), hx = -dx / hl, hz = -dz / hl;   // away from the camera
                u[0] = std::sin(th) * hx; u[1] = std::cos(th); u[2] = std::sin(th) * hz;
                e1[0] = hz; e1[1] = 0.0f; e1[2] = -hx;                                 // horizontal, across the lean
                e2[0] = e1[1] * u[2] - e1[2] * u[1]; e2[1] = e1[2] * u[0] - e1[0] * u[2]; e2[2] = e1[0] * u[1] - e1[1] * u[0];
            }
        }
        // flipbook direction: the near side (local -z, facing the camera at a = 0) sits at -sin(a) e1, so it moves to the
        // picture's left as a grows when e1 points to the picture's right; otherwise a has to fall
        if (flip && e1[0] * right[0] + e1[1] * right[1] + e1[2] * right[2] < 0.0f) a = -a;
        // kPropTurnBack: measured for the realm boss keys (tools/props3d/bosskey_compare.py, camera raised 24 degrees: the dragon's
        // snout comes towards the camera, then goes to the picture's right): their near side moves to the picture's right
        if (flip && (m.flags & kPropTurnBack)) a = -a;
        const float c = std::cos(a), sn = std::sin(a);
        Mat34 out{};
        for (int k = 0; k < 3; ++k) {
            out[k] = (c * e1[k] - sn * e2[k]) * size;          // column x
            out[3 + k] = u[k] * size;                          // column y (the model's up)
            out[6 + k] = (sn * e1[k] + c * e2[k]) * size;      // column z
        }
        // the card's bottom edge (card origin + lo along its local y), lifted by the model's lift
        out[9] = w[9] + w[3] * lo; out[10] = w[10] + w[4] * lo + card_h * m.lift; out[11] = w[11] + w[5] * lo;
        if (icon) {
            out[9] = icon->base[0]; out[10] = icon->base[1] + card_h * m.lift; out[11] = icon->base[2];
        }
        return out;
    }
    // Green-barrel poison (item BARPOI, broken): the game hangs a green gas mesh (mesh type 9, no billboard bits) at local
    // +2.48 above the barrel's base, radius about 6.7. In the high top-down camera it reads as a slab of ooze floating at
    // barrel height with a straight lower edge where the floor cuts it. Enhanced modes lay it on the ground: flattened
    // along the world vertical to kOozeFlat of its height, its lowest point just above the base (the parent group's origin:
    // the node's local translation, node +0x60..+0x68, taken off its world position). Arcade-exact mode keeps the cloud.
    static constexpr float kOozeFlat = 0.06f, kOozeLift = 0.035f;
    // the cloud is object 0xA2 of the /weapons pack (animated textures 0x20D.. of that pack), found from a recorded break
    static constexpr uint32_t kOozeObject = 0xA2;
    static bool ooze_pack_dir(const std::string& dir) { return dir == "/weapons"; }
    bool ooze_model(const GuestRam& ram, const Mesh& g) {
        if (!tsrc) return false;
        auto [it, inserted] = ooze_models.try_emplace(g.model_base, 0);
        if (inserted) it->second = ooze_pack_dir(tsrc->model_dir(ram, g.model)) ? 1 : 0;
        return it->second != 0;
    }
    bool ooze_world(const GuestRam& ram, const SceneObject& o, const Mesh& g, Mat34& out) {
        if (g.mesh_type != 9 || ((o.flags >> 24) & 15u) || !ooze_model(ram, g) || !ram.ok(o.node, 0x6C)) return false;
        if ((o.obj_id & 0xFFFFu) != kOozeObject) return false;
        const Mat34& w = o.world;
        const float local_y = ram.f32(o.node + 0x64);
        if (!std::isfinite(local_y) || local_y < 0.5f || local_y > 6.0f) return false;
        float lowest = 1e30f;
        for (size_t i = 0; i < g.vertex_count(); ++i)
            lowest = std::min(lowest, w[1] * g.pos[i * 3] + w[4] * g.pos[i * 3 + 1] + w[7] * g.pos[i * 3 + 2]);
        if (!(lowest < 1e29f)) return false;
        const float base = w[10] - local_y;
        out = w;
        out[1] *= kOozeFlat; out[4] *= kOozeFlat; out[7] *= kOozeFlat;
        out[10] = base + kOozeLift - kOozeFlat * lowest;
        return true;
    }
    static D3D12_RESOURCE_DESC map_desc(uint32_t format, uint32_t w, uint32_t h, unsigned levels) {
        return tex_desc(w, h, format == kMapFormatBC5 ? DXGI_FORMAT_BC5_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, 1, levels, D3D12_RESOURCE_FLAG_NONE);
    }
    // Any thread: reads the pack entry of a content hash and stages its maps (bounded by the VRAM budget); null when
    // there is none, it is damaged, or the budget is used up (the draw then keeps the derived PBR path).
    std::shared_ptr<PreparedMaterial> prepare_material(uint64_t hash) {
        if (!maps_on || !hash) return nullptr;
        MaterialPack* source = pack.contains(hash) ? &pack : props_maps.contains(hash) ? &props_maps : props_world_maps.contains(hash) ? &props_world_maps : nullptr;
        if (!source) return nullptr;
        std::unique_ptr<MaterialEntry> entry = source->read(hash, map_max_dim);
        if (!entry) return nullptr;
        if (map_resident->load() + entry->gpu_bytes > map_budget) return nullptr;
        auto out = std::make_shared<PreparedMaterial>();
        out->info = entry->info;
        for (uint32_t k = 0; k < kMapCount; ++k) {
            const MaterialMapData& m = entry->maps[k];
            if (m.format == kMapFormatNone || m.levels.empty()) { out->info.map_mask &= ~(1u << k); continue; }
            const unsigned n = static_cast<unsigned>(m.levels.size());
            const D3D12_RESOURCE_DESC d = map_desc(m.format, m.width, m.height, n);
            out->tex[k] = texture_storage(d);
            out->fp[k].resize(n);
            std::vector<UINT> rows(n);
            std::vector<UINT64> row_bytes(n);
            UINT64 total = 0;
            device->GetCopyableFootprints(&d, 0, n, 0, out->fp[k].data(), rows.data(), row_bytes.data(), &total);
            uint64_t upload_offset = 0;
            uint8_t* p = texture_upload(out->up[k], total, upload_offset);
            for (unsigned l = 0; l < n; ++l) {
                const size_t src_row = m.levels[l].size / std::max<UINT>(rows[l], 1);
                for (UINT y = 0; y < rows[l]; ++y)
                    std::memcpy(p + out->fp[k][l].Offset + static_cast<size_t>(y) * out->fp[k][l].Footprint.RowPitch,
                                m.levels[l].data + static_cast<size_t>(y) * src_row, static_cast<size_t>(std::min<UINT64>(row_bytes[l], src_row)));
                out->fp[k][l].Offset += upload_offset;
            }
        }
        if (!(out->info.map_mask & 7u)) return nullptr;
        out->bytes = entry->gpu_bytes;
        out->resident = map_resident;
        out->live_count = map_textures;
        map_resident->fetch_add(out->bytes);
        ++*map_textures;
        return out;
    }
    // Render thread, command list open: neutral stand-ins for the descriptors of absent maps (and the "no maps" draw)
    void ensure_neutral_materials() {
        if (neutral_ready) return;
        neutral_ready = true;
        static const uint8_t texel[kMapCount][4] = {{128, 128, 0, 255}, {255, 0, 0, 255}, {128, 0, 0, 255}, {0, 0, 0, 0}};
        for (uint32_t k = 0; k < kMapCount; ++k) {
            const D3D12_RESOURCE_DESC d = tex_desc(1, 1, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE);
            neutral_tex[k] = texture_storage(d);
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
            UINT rows = 0; UINT64 row_bytes = 0, total = 0;
            device->GetCopyableFootprints(&d, 0, 1, 0, &fp, &rows, &row_bytes, &total);
            Com<ID3D12Resource> up;
            uint64_t upload_offset = 0;
            uint8_t* p = texture_upload(up, total, upload_offset);
            std::memcpy(p + fp.Offset, texel[k], 4);
            fp.Offset += upload_offset;
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = neutral_tex[k].get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.pResource = up.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp;
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            const D3D12_RESOURCE_BARRIER b = transition(neutral_tex[k].get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            cmd->ResourceBarrier(1, &b);
            fx->pending_uploads.push_back(std::move(up));
            device->CreateShaderResourceView(neutral_tex[k].get(), nullptr, srv_cpu(kSrvMatNone + k));
            if (k > 0) device->CreateShaderResourceView(neutral_tex[k].get(), nullptr, srv_cpu(kSrvSoftBlock + k));    // t4..t6 of the soft-shaft block (t3 is the depth copy)
        }
    }
    // Render thread, command list open: copies the maps once and gives this texture entry four consecutive descriptors.
    void install_material(const std::shared_ptr<PreparedMaterial>& shared, Tex& t) {
        if (next_srv + kMapCount >= kSrvTextureEnd) return;
        PreparedMaterial& pm = *shared;
        if (!pm.leased) { pm.leased = true; material_leases.push_back(shared); }       // counted as resident until the cache flush
        if (!pm.installed) {
            for (uint32_t k = 0; k < kMapCount; ++k) {
                if (!pm.tex[k]) continue;
                for (unsigned l = 0; l < pm.fp[k].size(); ++l) {
                    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                    dst.pResource = pm.tex[k].get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = l;
                    src.pResource = pm.up[k].get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = pm.fp[k][l];
                    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
                }
                const D3D12_RESOURCE_BARRIER b = transition(pm.tex[k].get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                if (defer_install_barriers) install_barriers.push_back(b);
                else cmd->ResourceBarrier(1, &b);
                fx->pending_uploads.push_back(std::move(pm.up[k]));
            }
            pm.installed = true;
        }
        ensure_neutral_materials();
        t.mat_srv = next_srv;
        next_srv += kMapCount;
        for (uint32_t k = 0; k < kMapCount; ++k) {
            ID3D12Resource* r = pm.tex[k] ? pm.tex[k].get() : neutral_tex[k].get();
            device->CreateShaderResourceView(r, nullptr, srv_cpu(t.mat_srv + k));
            if (pm.tex[k]) textures.push_back(pm.tex[k]);
        }
        t.mat = pm.info;
    }

    // ---- textures
    // Any thread (device calls only): the texture and its filled upload buffer.
    // hud_alias: HUD pack key to show instead of the texels' own (code_char_art: a code character's select column).
    std::shared_ptr<PreparedTexture> prepare(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t texture_mode, bool world_texture=false, bool hud_hd=false,
                                             const std::string* hud_alias=nullptr, const std::string& character_model={}) {
        const uint32_t logical_w=w,logical_h=h;
        const uint8_t* const original=rgba;   // the decoded arcade texels: hashes and class maps are keyed by them
        std::vector<uint8_t> hd_replacement;
        uint32_t hd_scale=4;
        const bool hud_pack=hud_hd&&!world_texture;
        std::string hud_id;
        if(hud_pack&&gdl::textures::hud_enabled.load()&&w&&h&&w<=256&&h<=256)hud_id=hud_alias?*hud_alias:gdl::textures::identity(rgba,w,h);
        const bool hd_hud_art=hud_pack?!hud_id.empty()&&gdl::textures::replacement_key(hud_id,w,h,hd_replacement,true,&hd_scale)
                                      :world_texture&&gdl::textures::replacement(rgba,w,h,hd_replacement,false,&hd_scale,character_model);
        if(hd_hud_art){rgba=hd_replacement.data();w*=hd_scale;h*=hd_scale;}
        const auto prep_t0 = std::chrono::steady_clock::now();
        auto out = std::make_shared<PreparedTexture>();
        out->hd_art = hd_hud_art && hud_hd && !world_texture;
        if (hud_pack && !hud_alias && !hud_id.empty()) out->hud_key = std::strtoull(hud_id.c_str(), nullptr, 16);
        static const bool audit_keys = std::getenv("GDL_SCENE_AUDIT") != nullptr;
        if (audit_keys) out->pack_key = std::strtoull(gdl::textures::identity(original, logical_w, logical_h).c_str(), nullptr, 16);
        std::vector<std::vector<uint8_t>> levels;
        levels.emplace_back(rgba, rgba + static_cast<size_t>(w) * h * 4);
        uint32_t lw = w, lh = h;
        while (opt.mips && (lw > 1 || lh > 1)) {
            const uint32_t nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
            const std::vector<uint8_t>& src = levels.back();
            std::vector<uint8_t> dst(static_cast<size_t>(nw) * nh * 4);
            // 2 x 2 box, rounded; the last row / column repeats on odd sizes (row pointers and offsets hoisted out of the
            // texel loop: the same sums as the per-channel form)
            for (uint32_t y = 0; y < nh; ++y) {
                const uint8_t* r0 = src.data() + static_cast<size_t>(std::min(y * 2, lh - 1)) * lw * 4;
                const uint8_t* r1 = src.data() + static_cast<size_t>(std::min(y * 2 + 1, lh - 1)) * lw * 4;
                uint8_t* o = dst.data() + static_cast<size_t>(y) * nw * 4;
                for (uint32_t x = 0; x < nw; ++x) {
                    const size_t a = static_cast<size_t>(std::min(x * 2, lw - 1)) * 4, b = static_cast<size_t>(std::min(x * 2 + 1, lw - 1)) * 4;
                    for (int c = 0; c < 4; ++c)
                        o[x * 4 + c] = static_cast<uint8_t>((static_cast<unsigned>(r0[a + c]) + r0[b + c] + r1[a + c] + r1[b + c] + 2) / 4);
                }
            }
            levels.push_back(std::move(dst));
            lw = nw; lh = nh;
        }
        const unsigned n = static_cast<unsigned>(levels.size());
        const D3D12_RESOURCE_DESC d = tex_desc(w, h, kColour, 1, n, D3D12_RESOURCE_FLAG_NONE);
        const auto prep_t1 = std::chrono::steady_clock::now();
        out->tex = texture_storage(d);
        const auto prep_t2 = std::chrono::steady_clock::now();
        prep_ns_mips += std::chrono::duration_cast<std::chrono::nanoseconds>(prep_t1 - prep_t0).count();
        prep_ns_storage += std::chrono::duration_cast<std::chrono::nanoseconds>(prep_t2 - prep_t1).count();
        out->fp.resize(n);
        std::vector<UINT> rows(n);
        UINT64 total = 0;
        device->GetCopyableFootprints(&d, 0, n, 0, out->fp.data(), rows.data(), nullptr, &total);
        uint64_t upload_offset = 0;
        uint8_t* p = texture_upload(out->up, total, upload_offset);
        for (unsigned l = 0; l < n; ++l) {
            const uint32_t rw = out->fp[l].Footprint.Width;
            for (UINT y = 0; y < rows[l]; ++y)
                std::memcpy(p + out->fp[l].Offset + static_cast<size_t>(y) * out->fp[l].Footprint.RowPitch, levels[l].data() + static_cast<size_t>(y) * rw * 4, static_cast<size_t>(rw) * 4);
        }
        out->w = logical_w; out->h = logical_h; out->texture_mode = texture_mode;
        prep_ns_copy += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - prep_t2).count();
        ++prep_count;
        for (auto& footprint : out->fp) footprint.Offset += upload_offset;
        {
            // mean colour and cut-out test for the ray-traced lighting (cheap: one pass over the largest level)
            uint64_t emission[3]{}, emission_weight = 0;
            uint64_t sum[3] = {0, 0, 0}, holes = 0, translucent = 0, partial = 0;
            uint8_t max_a = 0;
            const size_t n_px = static_cast<size_t>(w) * h;
            for (size_t i = 0; i < n_px; ++i) {
                const uint8_t* q = rgba + i * 4;
                sum[0] += q[0]; sum[1] += q[1]; sum[2] += q[2];
                const unsigned weight = q[3] * std::max({q[0], q[1], q[2]});
                emission_weight += weight;
                for (int c = 0; c < 3; ++c) emission[c] += q[c] * weight;
                holes += q[3] < 128;
                translucent += q[3] != 255;
                partial += q[3] >= 8 && q[3] <= 247;
                if (q[3] > max_a) max_a = q[3];
            }
            out->partial_share = n_px ? static_cast<float>(partial) / static_cast<float>(n_px) : 0.0f;
            out->max_alpha = n_px ? max_a : 255u;
            if (emission_weight)
                for (int c = 0; c < 3; ++c) out->emitter_rgb[c] = float(emission[c]) / (255.f * emission_weight);
            if (n_px) for (int c = 0; c < 3; ++c) out->avg[c] = static_cast<float>(sum[c]) / (255.0f * n_px);
            out->cutout = holes != 0;
            out->opaque = n_px != 0 && translucent == 0;
        }
        if (spfx_palettes) out->spfx_pal = gdl::spfx::extract_palette(rgba, w, h);   // special_fx (§6.5): once per texture
        if (world_texture && (maps_on || dump_textures || water_level)) {
            // authored material maps are keyed by the content hash of the decoded texels; the original texture is untouched
            out->content_hash = material_content_hash(original, logical_w, logical_h);
            if (maps_on && logical_w >= 4 && logical_h >= 4) out->material = prepare_material(out->content_hash);
        }
        // ray-traced scenes only; from the uploaded picture at its own size (an HD replacement is 4x the logical size)
        if (world_texture) delit_prepare(*out, rgba, w, h, texture_mode);
        if (world_texture && character_level && logical_w <= 512 && logical_h <= 512 && logical_w >= 2 && logical_h >= 2) {   // class map input
            if (character_level >= 2 && hd_hud_art) {
                // Ultra + HD texture: feed crisp HD mip (up to 256x256) so skin/metal/leather/hair boundaries stay sharp
                uint32_t cw = w, ch = h;
                size_t lvl = 0;
                while (lvl + 1 < levels.size() && (cw > 256 || ch > 256)) {
                    ++lvl; cw = std::max(1u, cw / 2); ch = std::max(1u, ch / 2);
                }
                const auto& src = levels[lvl];
                out->chr_texels = std::make_shared<const std::vector<uint8_t>>(src);
                out->chr_w = cw; out->chr_h = ch;
                out->chr_hash = charclass::texel_hash(src.data(), src.size()) ^ (static_cast<uint64_t>(cw) << 40) ^ (static_cast<uint64_t>(ch) << 48);
            } else {
                const size_t bytes = static_cast<size_t>(logical_w) * logical_h * 4;
                out->chr_texels = std::make_shared<const std::vector<uint8_t>>(original, original + bytes);
                out->chr_w = logical_w; out->chr_h = logical_h;
                out->chr_hash = charclass::texel_hash(original, bytes) ^ (static_cast<uint64_t>(logical_w) << 40) ^ (static_cast<uint64_t>(logical_h) << 48);
            }
        }
        return out;
    }
    // Render thread, command list open: the copy, the state change and the descriptor.
    Tex install(PreparedTexture& pt, uint32_t texture_mode) {
        Tex t;
        if (next_srv >= kSrvTextureEnd || !pt.tex) return t;
        if (!pt.installed) {
            for (unsigned l = 0; l < pt.fp.size(); ++l) {
                D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                dst.pResource = pt.tex.get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = l;
                src.pResource = pt.up.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = pt.fp[l];
                cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            }
            const D3D12_RESOURCE_BARRIER b = transition(pt.tex.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            if (defer_install_barriers) install_barriers.push_back(b);     // install_adopted(): one barrier call for the batch
            else cmd->ResourceBarrier(1, &b);
            fx->pending_uploads.push_back(std::move(pt.up));
            pt.installed = true;       // a second id, or the cache after a flush, only needs a descriptor
        }
        t.srv = next_srv++;
        device->CreateShaderResourceView(pt.tex.get(), nullptr, srv_cpu(t.srv));
        t.w = pt.w; t.h = pt.h; t.clamp_s = (texture_mode & 0x40) != 0; t.clamp_t = (texture_mode & 0x80) != 0; t.valid = true;
        t.cutout = pt.cutout; t.opaque = pt.opaque; t.max_alpha = pt.max_alpha; t.partial_share = pt.partial_share; t.hd_art = pt.hd_art; t.pack_key = pt.pack_key;
        t.content_hash = pt.content_hash; t.hud_key = pt.hud_key;
        if (pt.material) install_material(pt.material, t);
        if (pt.delit) { const Tex d = install(*pt.delit, texture_mode); if (d.valid) t.delit_srv = d.srv; }   // de-lit copy (ray-traced frames)
        t.chr_texels = pt.chr_texels; t.chr_w = pt.chr_w; t.chr_h = pt.chr_h; t.chr_hash = pt.chr_hash;
        std::copy_n(pt.emitter_rgb, 3, t.emitter_rgb);
        t.avg[0] = pt.avg[0]; t.avg[1] = pt.avg[1]; t.avg[2] = pt.avg[2];
        t.spfx_pal = pt.spfx_pal;
        textures.push_back(pt.tex);
        return t;
    }
    Tex upload(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t texture_mode, bool world_texture=false,
               bool hud_hd=false, const std::string& character_model={}) {
        if (next_srv >= kSrvTextureEnd) return Tex();
        return install(*prepare(rgba, w, h, texture_mode, world_texture, hud_hd, nullptr, character_model), texture_mode);
    }
    // ---- HD movies (import/movie_frames.h, docs/HD_MOVIES.md): the movie blit draws the HD frame in place of the
    // arcade texture, with the same placement, fade and text. One texture of its own, rewritten when the frame changes
    // (a new texture per frame would use up descriptors); reset by flush_caches.
    Com<ID3D12Resource> hd_movie_res;
    Tex hd_movie_tex;
    std::string hd_movie_name;
    int32_t hd_movie_frame = -1;
    const Tex* hd_movie_texture(const GuestRam& ram, const BlitRecord& b, const Tex& arcade) {
        const auto hook = gdl::movies::hd_frame_hook.load(std::memory_order_acquire);
        if (!hook) return nullptr;
        // The movie playing (src/game/movie.h): G_MOVIE 0x8021CEA0 indexes the MovieDef table at 0x8015463C (0x28 bytes,
        // +0 model directory "movies/<name>"); the blit's texture id is (model << 16) | frame.
        constexpr uint32_t kMovie = 0x8021CEA0u, kMovies = 0x8015463Cu;
        if (!ram.ok(kMovie)) return nullptr;
        const int32_t movie = ram.i32(kMovie);
        if (movie < 0 || movie >= 36) return nullptr;
        const uint32_t str = ram.u32(kMovies + static_cast<uint32_t>(movie) * 0x28u);
        if (!ram.ok(str, 48)) return nullptr;
        char path[49] = {};
        for (uint32_t i = 0; i < 48; ++i) { path[i] = static_cast<char>(ram.u8(str + i)); if (!path[i]) break; }
        if (std::strncmp(path, "movies/", 7) != 0 || !path[7]) return nullptr;
        const char* name = path + 7;
        const int32_t frame = static_cast<int32_t>(b.tex & 0xFFFFu);
        gdl::movies::HdFrame hf;
        if (!hook(name, frame, hf) || !hf.rgba || !hf.width || !hf.height || hf.rgba->size() < size_t(hf.width) * hf.height * 4) return nullptr;
        if (hd_movie_tex.valid && hd_movie_frame == hf.frame && hd_movie_name == name && hd_movie_tex.w == hf.width && hd_movie_tex.h == hf.height)
            return &hd_movie_tex;
        const D3D12_RESOURCE_DESC d = tex_desc(hf.width, hf.height, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE);
        if (!hd_movie_res || !hd_movie_tex.valid || hd_movie_tex.w != hf.width || hd_movie_tex.h != hf.height) {
            if (next_srv >= kSrvTextureEnd) return nullptr;
            hd_movie_res = committed(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "HD movie frame");
            textures.push_back(hd_movie_res);   // released with the other textures (flush_caches)
            hd_movie_tex = Tex();
            hd_movie_tex.srv = next_srv++;
            device->CreateShaderResourceView(hd_movie_res.get(), nullptr, srv_cpu(hd_movie_tex.srv));
            hd_movie_tex.w = hf.width; hd_movie_tex.h = hf.height;
        } else {
            const D3D12_RESOURCE_BARRIER to_copy = transition(hd_movie_res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            cmd->ResourceBarrier(1, &to_copy);
        }
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT rows = 0; UINT64 row_bytes = 0, total = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &fp, &rows, &row_bytes, &total);
        Com<ID3D12Resource> up;
        uint64_t upload_offset = 0;
        uint8_t* dst_bytes = texture_upload(up, total, upload_offset);
        const uint8_t* src_bytes = hf.rgba->data();
        for (UINT y = 0; y < rows; ++y)
            std::memcpy(dst_bytes + fp.Offset + size_t(y) * fp.Footprint.RowPitch, src_bytes + size_t(y) * hf.width * 4, size_t(hf.width) * 4);
        fp.Offset += upload_offset;
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = hd_movie_res.get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = up.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        const D3D12_RESOURCE_BARRIER to_read = transition(hd_movie_res.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &to_read);
        fx->pending_uploads.push_back(std::move(up));
        hd_movie_tex.clamp_s = arcade.clamp_s; hd_movie_tex.clamp_t = arcade.clamp_t;
        hd_movie_tex.valid = true; hd_movie_tex.opaque = true;
        std::copy_n(arcade.avg, 3, hd_movie_tex.avg);
        hd_movie_name = name; hd_movie_frame = hf.frame;
        ++stats.textures;
        return &hd_movie_tex;
    }
    // The 2D layer is drawn at output resolution (hud_style high_res or inline): the HUD pack (hd_hud/) may replace its
    // textures. On the arcade grid (original_pixels) and in the exact 5-6-5 mode the HUD keeps the arcade texels.
    bool hud_hd_on() const {
        // Not "layer size != target size": the targets are the 3D render size, which differs from the output-size
        // layer with an upscaler or render scale, and a 4:3 HUD layer inside a wide picture differs in width.
        return !opt.layer_arcade_grid && !opt.exact565;
    }
    std::function<void(std::shared_ptr<void>)> retire_sink;
    void retire(std::vector<Com<ID3D12Resource>>& list) {
        if (list.empty()) return;
        if (retire_sink) retire_sink(std::make_shared<std::vector<Com<ID3D12Resource>>>(std::move(list)));
        list.clear();
    }
    // What a worker prepared, waiting for the next render().
    struct AdoptTex { bool lightmap; uint32_t tid; std::pair<uint32_t, uint32_t> key; std::shared_ptr<PreparedTexture> tex; int16_t uv_slot; uint8_t aspect; uint32_t texture_mode; };
    std::vector<AdoptTex> adopt_textures;
    bool defer_install_barriers = false;
    std::vector<D3D12_RESOURCE_BARRIER> install_barriers;
    void install_adopted() {
        // the copies of all new textures first, then their transitions in one call (nothing draws in between)
        defer_install_barriers = true;
        for (AdoptTex& a : adopt_textures) {
            Tex t;
            if (a.tex) { t = install(*a.tex, a.texture_mode); t.uv_slot = a.uv_slot; t.aspect = a.aspect; }
            if (a.lightmap) {
                auto [it, fresh] = lm_cache.try_emplace(a.key, t);
                if (!fresh) { ++tex_gen; it->second = t; }
                if (t.valid) ++stats.lightmaps; else ++stats.textures_missing;
            } else {
                auto [it, fresh] = tex_cache.try_emplace(a.tid, t);
                if (!fresh) { ++tex_gen; it->second = t; }
                if (t.valid) ++stats.textures; else ++stats.textures_missing;
            }
        }
        defer_install_barriers = false;
        if (!install_barriers.empty()) cmd->ResourceBarrier(static_cast<UINT>(install_barriers.size()), install_barriers.data());
        install_barriers.clear();
        adopt_textures.clear();
    }
    void forget_mesh(const Mesh* m) {
        mesh_cache.erase(m); mask_card_cache.erase(m); soft_obj_cache.erase(m); glow_obj_cache.erase(m);
        fluid_lava_mesh.erase(m); ws_mesh.erase(m);
        for (auto it = fluid_uv_basis_cache.begin(); it != fluid_uv_basis_cache.end();) it = it->first.mesh == m ? fluid_uv_basis_cache.erase(it) : std::next(it);
        if (rt) rt->forget_mesh(m);
        for (auto it = rt_ghosts.begin(); it != rt_ghosts.end();) it = it->second.mesh == m ? rt_ghosts.erase(it) : std::next(it);
        for (auto it = world_res.begin(); it != world_res.end();) it = it->second.mesh == m ? world_res.erase(it) : std::next(it);
    }
    void adopt_mesh(uint32_t lodrec, std::unique_ptr<Mesh> mesh) {
        std::unique_ptr<Mesh> old = geo.put(lodrec, std::move(mesh));
        if (old) {
            forget_mesh(old.get());
            for (auto it = limb_meshes.begin(); it != limb_meshes.end();) {
                if (it->second.base != old.get()) { ++it; continue; }
                if (it->second.mesh) forget_mesh(it->second.mesh.get());
                it = limb_meshes.erase(it);
            }
        }    // its vertices stay in the static buffer until the next flush
    }
    // Dismemberment (scene_limbs.h): a flying piece of an enemy draws the triangles of its piece of the body mesh.
    struct LimbMesh { const Mesh* base = nullptr; size_t base_tris = 0; std::unique_ptr<Mesh> mesh; };
    std::unordered_map<uint64_t, LimbMesh> limb_meshes;
    const Mesh* limb_mesh(const Mesh& base, uint32_t lodrec, uint8_t code, uint8_t limb_mat) {
        LimbMesh& e = limb_meshes[(static_cast<uint64_t>(lodrec) << 16) | (static_cast<uint64_t>(limb_mat) << 8) | code];
        if (e.base != &base || e.base_tris != base.tris.size()) {
            if (e.mesh) forget_mesh(e.mesh.get());
            e.base = &base; e.base_tris = base.tris.size();
            e.mesh = gdl::scene::limb_submesh(base, code, limb_mat);
        }
        return e.mesh.get();
    }

    std::unordered_set<uint32_t> animated_tids;      // texture ids whose record the game has swapped for another frame (until the flush)
    // Smooth floor arrows (GDL_SCENE_ARROWS, default on; 0 = the arcade's wipe-on flipbook): which texture ids are arrows (by
    // texture name, until the flush). The filled-in copy of a frame lives in tex_cache under kArrowSolidKey | frame id.
    static constexpr uint32_t kArrowSolidKey = 0x40000000u;   // above every model << 16 | index, below the prop ids
    bool smooth_arrows = true;
    bool smooth_keys = true;    // keyframe morph of creature flipbooks (GDL_SCENE_KEYMORPH=0: the arcade's stepped keys)
    std::unordered_map<uint32_t, bool> arrow_tids;
    bool arrow_texture(const GuestRam& ram, uint32_t tid) {
        auto it = arrow_tids.find(tid);
        if (it == arrow_tids.end()) {
            bool arrow = false;
            if (tsrc) {
                const auto names = tsrc->texture_names(ram, tid >> 16);
                if ((tid & 0xFFFF) < names.size()) arrow = names[tid & 0xFFFF].rfind("RED_ARROW", 0) == 0;
            }
            it = arrow_tids.emplace(tid, arrow).first;
        }
        return it->second;
    }
    Tex texture(const GuestRam& ram, uint32_t tid, bool world_texture=true) {
        if (tid == kLimbCapFleshTex || tid == kLimbCapIchorTex) {
            auto it = tex_cache.find(tid);
            if (it == tex_cache.end()) {
                constexpr unsigned S = 32;
                std::array<uint8_t, S * S * 4> rgba{};
                const bool flesh = tid == kLimbCapFleshTex;
                for (unsigned y = 0; y < S; ++y) for (unsigned x = 0; x < S; ++x) {
                    const float u = (x + 0.5f) * (2.0f / S) - 1.0f, v = (y + 0.5f) * (2.0f / S) - 1.0f;
                    const float r = std::sqrt(u * u + v * v);
                    const uint32_t h = (x + 7u) * 0x9E3779B1u ^ (y + 13u) * 0x85EBCA77u;
                    const float n = static_cast<float>((h ^ (h >> 15)) & 255u) / 255.0f;
                    const float fiber = 0.5f + 0.5f * std::sin(r * 14.0f + std::atan2(v, u) * 5.0f + n * 1.4f);
                    float R, G, B;
                    if (flesh) {
                        // Raw wet crimson meat cross-section with a pale ivory bone-marrow core in the center
                        const float bone = std::clamp(1.0f - (r - 0.16f) / 0.14f, 0.0f, 1.0f);
                        const float meat_r = 0.34f + 0.22f * fiber + 0.08f * n;
                        const float meat_g = 0.025f + 0.025f * fiber;
                        const float meat_b = 0.025f + 0.02f * fiber;
                        R = meat_r * (1.0f - bone) + 0.78f * bone;
                        G = meat_g * (1.0f - bone) + 0.68f * bone;
                        B = meat_b * (1.0f - bone) + 0.54f * bone;
                    } else {
                        // Toxic glowing ichor/acid cross-section
                        R = 0.14f + 0.18f * fiber;
                        G = 0.44f + 0.28f * fiber + 0.10f * n;
                        B = 0.04f + 0.05f * n;
                    }
                    const size_t o = (static_cast<size_t>(y) * S + x) * 4u;
                    rgba[o] = static_cast<uint8_t>(std::clamp(R, 0.0f, 1.0f) * 255.0f);
                    rgba[o + 1] = static_cast<uint8_t>(std::clamp(G, 0.0f, 1.0f) * 255.0f);
                    rgba[o + 2] = static_cast<uint8_t>(std::clamp(B, 0.0f, 1.0f) * 255.0f);
                    rgba[o + 3] = 255;
                }
                it = tex_cache.emplace(tid, upload(rgba.data(), S, S, 0xC0)).first;
            }
            return it->second;
        }
        if (is_prop_texture(tid)) return cached_texture(ram, tid, world_texture);
        const uint32_t frame = tsrc ? tsrc->frame_id(ram, tid) : tid;
        Tex t = cached_texture(ram, frame, world_texture);
        if (frame != tid && smooth_arrows && world_texture && arrow_texture(ram, tid)) {
            // Floor guide arrows (RED_ARROW): the game swaps their record through a wipe-on flipbook, 8 x 8 frames whose alpha
            // fills in column by column, then solid 4 x 4 frames, and restarts; sections of the arrow blink out at every
            // restart (the arcade does the same). Every frame is one red with only the alpha changing, so smooth arrows draw
            // a copy of the frame with its holes filled to the alpha of the solid frames (0xDF, 0xFF inside).
            if (t.valid && t.cutout) {
                auto it = tex_cache.find(kArrowSolidKey | frame);
                if (it == tex_cache.end()) {
                    Tex solid = t;
                    Image img;
                    TextureDesc d;
                    if (tsrc->describe(ram, frame, d) && tsrc->load(ram, frame, img) && img.width && img.height) {
                        for (size_t k = 3; k < img.rgba.size(); k += 4) img.rgba[k] = std::max<uint8_t>(img.rgba[k], 0xDF);
                        solid = upload(img.rgba.data(), img.width, img.height, d.texture_mode, true);
                        if (!solid.valid) solid = t;
                    }
                    it = tex_cache.emplace(kArrowSolidKey | frame, solid).first;
                }
                t = it->second;
            }
        }
        if (frame != tid) {
            TextureDesc target;
            if (tsrc->describe(ram, tid, target))
                t.uv_slot = (target.flags & 0x20) && target.uv_slot < 20 ? static_cast<int16_t>(target.uv_slot) : -1;
            animated_tids.insert(tid);
        }
        // An animated texture (the game swaps the record between frames: lava, 61 frames) draws every frame with one
        // material. The pack is keyed by content and holds maps for only some frames (7 of the lava's), so those frames
        // came up with relief, an emissive gain and another class for a few refreshes: the surface flickered. No frame of
        // an animated texture takes authored maps; all keep the derived path.
        if (t.mat_srv && animated_tids.count(tid)) { t.mat_srv = 0; t.mat = MaterialInfo{}; }
        return t;
    }
    // (fxperf) special_fx scan: texture(ram, tid) for its valid / avg / spfx_pal only, without copying the Tex (two copies with
    // a shared_ptr each) and without the uv-slot record read. Same cache entries, same creation on first use, same
    // animated_tids note; the smooth-arrow copy takes the full texture() into `hold`.
    const Tex& spfx_texture(const GuestRam& ram, uint32_t tid, Tex& hold) {
        if (is_prop_texture(tid)) return cached_texture(ram, tid, true);
        const uint32_t frame = tsrc ? tsrc->frame_id(ram, tid) : tid;
        const Tex& t = cached_texture(ram, frame, true);
        if (frame != tid && smooth_arrows && arrow_texture(ram, tid) && t.valid && t.cutout) { hold = texture(ram, tid); return hold; }
        if (frame != tid) animated_tids.insert(tid);
        return t;
    }

    // Authoring aid (GDL_SCENE_DUMP_TEXTURES=<folder>): one <hash>.rgba (u32 width, u32 height, RGBA bytes) per distinct world
    // texture drawn, and index.tsv rows "hash name model width height" for tools/materials.
    void dump_texture(const GuestRam& ram, uint32_t tid, const Image& img, uint64_t hash) {
        if (!dump_textures || !hash || !dumped_textures.insert(hash).second) return;
        char name[32];
        std::snprintf(name, sizeof name, "/%016llx.rgba", static_cast<unsigned long long>(hash));
        const std::string dir = dump_textures;
        if (FILE* f = std::fopen((dir + name).c_str(), "wb")) {
            const uint32_t size[2] = {img.width, img.height};
            std::fwrite(size, 4, 2, f);
            std::fwrite(img.rgba.data(), 1, static_cast<size_t>(img.width) * img.height * 4, f);
            std::fclose(f);
        }
        std::string texture_name = "?";
        const auto names = tsrc ? tsrc->texture_names(ram, tid >> 16) : std::vector<std::string>();
        if ((tid & 0xffff) < names.size()) texture_name = names[tid & 0xffff];
        if (FILE* f = std::fopen((dir + "/index.tsv").c_str(), "ab")) {
            std::fprintf(f, "%016llx\t%s\t%u\t%u\t%u\n", static_cast<unsigned long long>(hash), texture_name.c_str(), tid >> 16, img.width, img.height);
            std::fclose(f);
        }
    }

    // A code character's select column (textures::hud_alias, runtime/code_char_art.cpp) in place of the HUD texture
    // `base` of tid; null when no alias holds or its image is not in the pack. Built once per pack key.
    const Tex* hud_alias_texture(const GuestRam& ram, uint32_t tid, const Tex& base) {
        const std::string alias = gdl::textures::hud_alias(base.hud_key);
        if (alias.empty()) return nullptr;
        auto it = hud_alias_cache.find(alias);
        if (it == hud_alias_cache.end()) {
            Tex t;
            Image img;
            TextureDesc d;
            if (next_srv < kSrvTextureEnd && tsrc && tsrc->describe(ram, tid, d) && tsrc->load(ram, tid, img)) {
                t = install(*prepare(img.rgba.data(), img.width, img.height, d.texture_mode, false, true, &alias), d.texture_mode);
                t.uv_slot = base.uv_slot; t.aspect = base.aspect;
            }
            it = hud_alias_cache.emplace(alias, t).first;
        }
        return it->second.valid && it->second.hd_art ? &it->second : nullptr;
    }

    const Tex& cached_texture(const GuestRam& ram, uint32_t tid, bool world_texture) {
        const bool hud_hd = !world_texture && hud_hd_on();
        auto& cache=world_texture?tex_cache:hud_hd?hud_hd_tex_cache:hud_tex_cache;
        auto it = cache.find(tid);
        if (it != cache.end()) {
            if (hud_hd && it->second.hud_key)
                if (const Tex* alias = hud_alias_texture(ram, tid, it->second)) return *alias;
            return it->second;
        }
        Tex t;
        Image img;
        TextureDesc d;
        const auto b0 = std::chrono::steady_clock::now();
        struct Timer { std::chrono::steady_clock::time_point t0; RenderStats& s; ~Timer() { s.tex_load_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++s.built_textures; } } timer{b0, stats};
        if (is_prop_texture(tid)) {
            if (const PropModel* m = props.model(tid & 0xFFFFFu)) {
                t = upload(m->albedo.data(), m->tex_w, m->tex_h, 0, world_texture);
                ++stats.textures;
            }
            return cache.emplace(tid, t).first->second;
        }
        gdl::scene::TextureKey source;
        if (tid != kNoTexture && tsrc && tsrc->describe(ram, tid, d) && tsrc->resolve(ram, tid, source) && tsrc->read(source, img)) {
            t = upload(img.rgba.data(), img.width, img.height, d.texture_mode, world_texture, hud_hd, source.character_model);
            if (dump_textures && world_texture && t.valid) dump_texture(ram, tid, img, t.content_hash);
            if ((d.flags & 0x20) && d.uv_slot < 20) t.uv_slot = static_cast<int16_t>(d.uv_slot);
            t.aspect = static_cast<uint8_t>((d.tlod >> 20) & 7);
            ++stats.textures;
        } else {
            ++stats.textures_missing;
        }
        const Tex& stored = cache.emplace(tid, t).first->second;
        if (hud_hd && stored.hud_key)
            if (const Tex* alias = hud_alias_texture(ram, tid, stored)) return *alias;
        return stored;
    }

    const Tex* stage_hud_art(int image) {
        const uint32_t id = 0xfffe0000u | static_cast<uint32_t>(image);
        const auto existing = hud_hd_tex_cache.find(id);
        if (existing != hud_hd_tex_cache.end())
            return existing->second.valid ? &existing->second : nullptr;
        char key[17];
        std::snprintf(key, sizeof(key), "a31e5e1ec70000%02x", static_cast<unsigned>(image));
        std::vector<uint8_t> rgba;
        uint32_t scale = 4;
        const uint32_t width = image >= 44 && image <= 64 ? 64 : image >= 37 && image <= 42 ? 32 : 128;
        const uint32_t height = image >= 65 && image <= 90 ? 16 : image == 64 ? 8 : image == 43 ? 64 : image == 12 ? 18 : (image == 35 || image == 36) ? 128 : 32;
        Tex art;
        if (gdl::textures::replacement_key(key, width, height, rgba, true, &scale))
            art = upload(rgba.data(), width * scale, height * scale, 0, false);
        art.hd_art = art.valid;   // pack art (stage titles / status plate): display colours
        auto& stored = hud_hd_tex_cache.emplace(id, art).first->second;
        return stored.valid ? &stored : nullptr;
    }

    const Tex* hud_btmbk_art(unsigned player, const char* key) {
        const uint32_t id = 0xfffd0000u | player;
        const auto existing = hud_hd_tex_cache.find(id);
        if (existing != hud_hd_tex_cache.end())
            return existing->second.valid ? &existing->second : nullptr;
        std::vector<uint8_t> rgba;
        uint32_t scale = 0;
        Tex art;
        if (gdl::textures::replacement_key(key, 128, 64, rgba, true, &scale) && scale > 0)
            art = upload(rgba.data(), 128 * scale, 64 * scale, 0, false);
        art.hd_art = art.valid;
        auto& stored = hud_hd_tex_cache.emplace(id, art).first->second;
        return stored.valid ? &stored : nullptr;
    }

    const Tex& lightmap(const GuestRam& ram, const LightMapDesc& lm) {
        const auto key = std::make_pair(lm.model, lm.offset_word_address);
        auto it = lm_cache.find(key);
        if (it != lm_cache.end()) return it->second;
        Tex t;
        Image img;
        const auto b0 = std::chrono::steady_clock::now();
        struct Timer { std::chrono::steady_clock::time_point t0; RenderStats& s; ~Timer() { s.tex_load_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++s.built_textures; } } timer{b0, stats};
        if (tsrc && tsrc->load_lightmap(ram, lm, img)) {
            t = upload(img.rgba.data(), img.width, img.height, lm.texture_mode);
            ++stats.lightmaps;
        } else {
            ++stats.textures_missing;
        }
        return lm_cache.emplace(key, t).first->second;
    }

    // texture id of a texture record address (particle systems hold the record pointer)
    uint32_t record_tid(const GuestRam& s, uint32_t rec, uint32_t model_count) {
        for (uint32_t m = 0; m < model_count && m < 0x700; ++m) {
            const uint32_t base = s.u32(0x80247F30 + 4 * m), tbl = s.u32(0x80249B30 + 4 * m);
            if (!s.ok(base, 0x68)) continue;
            const int32_t n = s.i32(base + 0x64);
            if (n > 0 && rec >= tbl && rec < tbl + static_cast<uint32_t>(n) * 0x50 && (rec - tbl) % 0x50 == 0) return (m << 16) | ((rec - tbl) / 0x50);
        }
        return kNoTexture;
    }

    // Swamp levelD1 stone crossing: five deck edges, but only two end walls
    // in the arcade mesh. Match the decoded asset, independent of RAM slot.
    // Backdrop rings (the desert panorama, skylines, sky domes): a ring of flat panels around the level whose pre-lit vertex
    // shades differ from panel to panel, so a seam (a step in brightness) shows at every panel joint once the art is smooth
    // (the backdrop panoramas, tools/textures/hd_backdrops.py). A ring: a pre-lit type-12 mesh, at least 16 vertices, every
    // vertex at least 60 % of the largest horizontal distance from the centre (no inner vertices) and that distance over 50
    // object units, spanning more than a quarter turn. Measured matches: desert C2, town G3, forest D2, battlefield H1 rings
    // (radius 220..450); the small type-11 discs (radius 1..4) and every other mesh are left alone.
    static bool is_backdrop_ring(const Mesh& m) {
        const size_t nv = m.vertex_count();
        if (m.mesh_type != 12 || nv < 16 || m.pos.size() < nv * 3) return false;
        bool shaded = false;
        for (int16_t s : m.shade) shaded = shaded || s >= 0;
        if (!shaded) return false;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < nv; ++i) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], m.pos[3 * i + k]); hi[k] = std::max(hi[k], m.pos[3 * i + k]); }
        const float cx = 0.5f * (lo[0] + hi[0]), cz = 0.5f * (lo[2] + hi[2]);
        double sum = 0.0;
        for (size_t i = 0; i < nv; ++i) sum += std::hypot(m.pos[3 * i] - cx, m.pos[3 * i + 2] - cz);
        const float mean = static_cast<float>(sum / nv);
        if (mean < 1.0f) return false;
        float amin = 10.0f, amax = -10.0f, rmax = 0.0f, rmin = 1e30f;
        for (size_t i = 0; i < nv; ++i) {
            const float r = std::hypot(m.pos[3 * i] - cx, m.pos[3 * i + 2] - cz);
            rmax = std::max(rmax, r); rmin = std::min(rmin, r);
            const float a = std::atan2(m.pos[3 * i + 2] - cz, m.pos[3 * i] - cx);
            amin = std::min(amin, a); amax = std::max(amax, a);
        }
        return rmax > 50.0f && rmin > 0.6f * rmax && amax - amin > 1.5f;
    }
    // Seam repair of a backdrop ring:
    //  * UV glitches of the arcade data (desert C2: one vertex at u -672 / v 85 where its neighbours at the same angle and
    //    height say -640 / 128, another at u 80 for 32) shear the art of two panels. A vertex whose u disagrees with every
    //    other vertex at its angle (modulo one texture width, 256 Glide units) while those agree with each other takes
    //    theirs (at its own wrap); a v that disagrees with the agreeing rest of its height row takes the row's v.
    //  * every vertex takes the mean pre-lit shade of its height row (rows: vertices within 2 % of the ring's height of each
    //    other): the gradient from top to bottom stays, steps between panels go.
    static void even_backdrop_ring(Mesh& m) {
        const size_t nv = m.vertex_count();
        if (m.uv.size() >= nv * 2) {
            float cx = 0.0f, cz = 0.0f;
            {
                float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
                for (size_t i = 0; i < nv; ++i) {
                    lo[0] = std::min(lo[0], m.pos[3 * i]); hi[0] = std::max(hi[0], m.pos[3 * i]);
                    lo[1] = std::min(lo[1], m.pos[3 * i + 2]); hi[1] = std::max(hi[1], m.pos[3 * i + 2]);
                }
                cx = 0.5f * (lo[0] + hi[0]); cz = 0.5f * (lo[1] + hi[1]);
            }
            auto ang = [&](size_t i) { return std::atan2(m.pos[3 * i + 2] - cz, m.pos[3 * i] - cx); };
            auto same_u = [](float a, float b) { const float r = std::fmod(std::fabs(a - b), 256.0f); return r < 0.5f || r > 255.5f; };
            std::vector<float> uv = m.uv;
            for (size_t i = 0; i < nv; ++i) {
                std::vector<size_t> grp;
                for (size_t j = 0; j < nv; ++j)
                    if (j != i && std::fabs(std::remainder(ang(j) - ang(i), 6.2831853f)) < 0.01f) grp.push_back(j);
                if (grp.size() < 2) continue;
                bool fits = false, agree = true;
                for (size_t j : grp) fits = fits || same_u(m.uv[2 * i], m.uv[2 * j]);
                for (size_t j : grp) agree = agree && same_u(m.uv[2 * grp[0]], m.uv[2 * j]);
                if (!fits && agree) {
                    const float ref = m.uv[2 * grp[0]];
                    uv[2 * i] = ref + 256.0f * std::round((m.uv[2 * i] - ref) / 256.0f);
                }
                std::vector<size_t> row;
                for (size_t j = 0; j < nv; ++j)
                    if (j != i && std::fabs(m.pos[3 * j + 1] - m.pos[3 * i + 1]) < 0.5f) row.push_back(j);
                if (row.size() < 3) continue;
                bool vfits = false, vagree = true;
                for (size_t j : row) vfits = vfits || std::fabs(m.uv[2 * i + 1] - m.uv[2 * j + 1]) < 0.5f;
                for (size_t j : row) vagree = vagree && std::fabs(m.uv[2 * row[0] + 1] - m.uv[2 * j + 1]) < 0.5f;
                if (!vfits && vagree) uv[2 * i + 1] = m.uv[2 * row[0] + 1];
            }
            m.uv = std::move(uv);
        }
        float ylo = 1e30f, yhi = -1e30f;
        for (size_t i = 0; i < nv; ++i) { ylo = std::min(ylo, m.pos[3 * i + 1]); yhi = std::max(yhi, m.pos[3 * i + 1]); }
        const float tol = std::max(0.02f * (yhi - ylo), 1e-3f);
        std::vector<int16_t> out = m.shade;
        for (size_t i = 0; i < nv; ++i) {
            if (m.shade[i] < 0) continue;
            int sum = 0, n = 0;
            for (size_t j = 0; j < nv; ++j)
                if (m.shade[j] >= 0 && std::fabs(m.pos[3 * j + 1] - m.pos[3 * i + 1]) <= tol) { sum += m.shade[j]; ++n; }
            out[i] = static_cast<int16_t>((sum + n / 2) / std::max(n, 1));
        }
        m.shade = std::move(out);
    }
    static bool is_open_swamp_bridge(const Mesh& mesh) {
        if (!mesh.complete || mesh.mesh_type != 7 || mesh.vertex_count() != 13 || mesh.tris.size() != 7)
            return false;
        static constexpr float deck[5][3] = {
            {-6.875f,5.625f,-0.625f}, {1.875f,5.625f,5.625f}, {-4.375f,5.625f,-5.625f},
            {6.875f,5.625f,1.2549972534179688f}, {1.875f,5.625f,-3.125f}
        };
        if (std::memcmp(mesh.pos.data()+24, deck, sizeof(deck)) != 0) return false;
        static constexpr unsigned corners[] = {8,8,10,10,9,11,9,11};
        for (unsigned i = 0; i < 8; ++i) {
            const float* v = &mesh.pos[i*3];
            const float* top = &mesh.pos[corners[i]*3];
            if (v[0] != top[0] || v[2] != top[2] ||
                v[1] != ((i==0 || i==2 || i==4 || i==5) ? -5.625f : 5.625f)) return false;
        }
        static constexpr unsigned first[] = {0,1,4,5,8,9,10};
        for (unsigned i = 0; i < 7; ++i) {
            const auto& t = mesh.tris[i];
            if (t.i0 != first[i] || t.i1 != first[i]+1 || t.i2 != first[i]+2 ||
                t.tex != mesh.tris.front().tex || t.lightmap < 0) return false;
        }
        return true;
    }

    static void complete_swamp_bridge(Mesh& mesh) {
        // Extend the first end wall along each open deck edge. Its UVs set the
        // brick size, and its vertical span sets the underside of the stone.
        const float span = std::hypot(mesh.pos[6]-mesh.pos[0], mesh.pos[8]-mesh.pos[2]);
        static constexpr unsigned edges[][2] = {{10,12},{12,11},{9,8}};
        for (const auto& edge : edges) {
            const uint32_t base = static_cast<uint32_t>(mesh.vertex_count());
            const auto a = edge[0]*3, b = edge[1]*3;
            const float scale = std::hypot(mesh.pos[b]-mesh.pos[a],mesh.pos[b+2]-mesh.pos[a+2]) / span;
            for (unsigned k = 0; k < 4; ++k) {
                const unsigned j = edge[k/2]*3;
                const float x = mesh.pos[j], y = mesh.pos[k*3+1], z = mesh.pos[j+2];
                mesh.pos.insert(mesh.pos.end(), {x,y,z});
                const float u = mesh.uv[0] + (mesh.uv[k*2]-mesh.uv[0])*scale;
                const float v = mesh.uv[k*2+1], lu = mesh.uv2[k*2], lv = mesh.uv2[k*2+1];
                mesh.uv.insert(mesh.uv.end(), {u,v});
                mesh.uv2.insert(mesh.uv2.end(), {lu,lv});
                mesh.nrm.insert(mesh.nrm.end(), {0,0,0});
                mesh.shade.push_back(mesh.shade[k]);
                mesh.vflags.push_back(mesh.vflags[k]);
            }
            for (unsigned i = 0; i < 2; ++i) {
                MeshTri t = mesh.tris[i];
                t.i0 += base; t.i1 += base; t.i2 += base;
                mesh.tris.push_back(t);
            }
        }
    }

    // Hell's cracked-rock crossings have separately textured decks and end walls.
    // Match positions across strip/lightmap seams when counting perimeter edges.
    static void complete_lava_crossing(Mesh& mesh) {
        using Point = std::array<float, 3>;
        struct Edge { unsigned a = 0, b = 0, decks = 0; bool wall = false; };
        std::map<std::pair<Point, Point>, Edge> edges;
        auto point = [&](unsigned i) -> Point {
            return {mesh.pos[3*i], mesh.pos[3*i+1], mesh.pos[3*i+2]};
        };
        const uint32_t wall_tex = (mesh.model << 16) | 32u;
        const uint32_t deck_tex = (mesh.model << 16) | 156u;
        size_t donor = mesh.tris.size();
        for (size_t i = 0; i < mesh.tris.size(); ++i) {
            const auto& tri = mesh.tris[i];
            if (tri.lightmap < 0 || (tri.tex != deck_tex && tri.tex != wall_tex)) return;
            if (tri.tex == wall_tex && donor == mesh.tris.size()) donor = i;
            const unsigned corners[] = {tri.i0, tri.i1, tri.i2};
            for (unsigned j = 0; j < 3; ++j) {
                unsigned a = corners[j], b = corners[(j+1)%3];
                const Point p = point(a), q = point(b), r = point(corners[(j+2)%3]);
                auto& edge = edges[std::minmax(p, q)];
                if (tri.tex == wall_tex) { edge.wall = true; continue; }
                if ((q[0]-p[0])*(r[2]-p[2]) > (q[2]-p[2])*(r[0]-p[0])) std::swap(a,b);
                edge.a = a; edge.b = b; ++edge.decks;
            }
        }
        if (donor + 1 >= mesh.tris.size()) return;
        const MeshTri first = mesh.tris[donor], second = mesh.tris[donor+1];
        const unsigned start = first.i0;
        if (second.tex != wall_tex || first.i1 != start+1 || first.i2 != start+2 ||
            second.i0 != start+1 || second.i1 != start+2 || second.i2 != start+3) return;
        const Point left = point(start), right = point(start+1);
        const float span = std::hypot(left[0]-right[0], left[2]-right[2]);
        if (span <= 0 || left[1] != right[1]) return;
        for (const auto& item : edges) {
            const Edge& edge = item.second;
            if (edge.decks != 1 || edge.wall) continue;
            const Point a = point(edge.a), b = point(edge.b);
            const float scale = std::hypot(a[0]-b[0], a[2]-b[2]) / span;
            const unsigned base = static_cast<unsigned>(mesh.vertex_count());
            for (unsigned k = 0; k < 4; ++k) {
                const Point& p = (k % 2) ? b : a;
                mesh.pos.insert(mesh.pos.end(), {p[0], k < 2 ? left[1] : p[1], p[2]});
                const unsigned v = start+k;
                const float u = mesh.uv[start*2] + (mesh.uv[v*2]-mesh.uv[start*2])*scale;
                mesh.uv.insert(mesh.uv.end(), {u, mesh.uv[v*2+1]});
                mesh.uv2.insert(mesh.uv2.end(), {mesh.uv2[v*2], mesh.uv2[v*2+1]});
                mesh.nrm.insert(mesh.nrm.end(), {0,0,0});
                mesh.shade.push_back(mesh.shade[v]);
                mesh.vflags.push_back(mesh.vflags[v]);
            }
            MeshTri t = first;
            t.i0 = base; t.i1 = base+1; t.i2 = base+2; mesh.tris.push_back(t);
            t = second;
            t.i0 = base+1; t.i1 = base+2; t.i2 = base+3; mesh.tris.push_back(t);
        }
    }

    const GpuMesh& gpu_mesh(const GuestRam& ram, const Mesh& source) {
        auto it = mesh_cache.find(&source);
        if (it != mesh_cache.end()) return it->second;
        if (!opt.exact565 && is_open_swamp_bridge(source)) {
            Mesh complete = source;
            complete_swamp_bridge(complete);
            return upload_mesh(complete, &source);
        }
        if (!opt.exact565 && is_backdrop_ring(source)) {
            Mesh even = source;
            even_backdrop_ring(even);
            return upload_mesh(even, &source);
        }
        if (!opt.exact565 && source.complete && source.mesh_type == 7 && !source.tris.empty() &&
            ((source.tris.front().tex & 0xffff) == 32 || (source.tris.front().tex & 0xffff) == 156) &&
            tsrc && tsrc->model_dir(ram, source.model) == "/levels/levelF1") {
            Mesh complete = source;
            complete_lava_crossing(complete);
            return upload_mesh(complete, &source);
        }
        return upload_mesh(source, &source);
    }

    const GpuMesh& upload_mesh(const Mesh& g, const Mesh* cache_key) {
        GpuMesh gm;
        const size_t nv = g.vertex_count();
        gm.shade = shade_mode(g);
        const bool subdivide = opt.geometry_detail != 0 && !opt.snap;
        // Two windings are possible when culling is disabled. Reserve the complete
        // four-triangle, two-winding outcome even when adaptive eligibility skips a triangle.
        const size_t vertex_budget = subdivide ? nv + g.tris.size() * 6 : nv;
        const size_t index_budget = g.tris.size() * (subdivide ? 96 : 24);
        if (vb_static_used + vertex_budget * sizeof(Vertex) > kStaticVb || ib_static_used + index_budget > kStaticIb)
            throw std::runtime_error("scene renderer: static geometry buffers are full");
        gm.vbase = static_cast<uint32_t>(vb_static_used / sizeof(Vertex));
        for (int k = 0; k < 3; ++k) { gm.bmin[k] = 1e30f; gm.bmax[k] = -1e30f; }
        for (size_t i = 0; i < nv; ++i) for (int k = 0; k < 3; ++k) { gm.bmin[k] = std::min(gm.bmin[k], g.pos[3 * i + k]); gm.bmax[k] = std::max(gm.bmax[k], g.pos[3 * i + k]); }
        gm.bounds_of_source = nv > 0 && g.pos.size() >= nv * 3 && &g == cache_key;
        std::vector<Vertex> vertices(nv);
        for (size_t i = 0; i < nv; ++i) {
            std::memcpy(vertices[i].pos, &g.pos[3 * i], 12);
            std::memcpy(vertices[i].uv, &g.uv[2 * i], 8);
            std::memcpy(vertices[i].uv2, &g.uv2[2 * i], 8);
            std::memcpy(vertices[i].nrm, &g.nrm[3 * i], 12);
            vertices[i].shade = static_cast<float>(g.shade[i]);
        }
        std::vector<uint32_t> indices;
        indices.reserve(g.tris.size() * (subdivide ? 24 : 6));
        // geometry detail: positions that carry one normal everywhere (smooth); a position with several normals is a
        // crease, and an edge touching it is not bent (see midpoint below)
        std::unordered_map<uint64_t, std::pair<std::array<float, 3>, bool>> creases;
        auto position_key = [](const Vertex& x) {
            uint64_t k = 1469598103934665603ull;
            for (float c : x.pos) { uint32_t u; std::memcpy(&u, &c, 4); k = (k ^ u) * 1099511628211ull; }
            return k;
        };
        if (subdivide) {
            for (const Vertex& x : vertices) {
                const float l = std::sqrt(x.nrm[0] * x.nrm[0] + x.nrm[1] * x.nrm[1] + x.nrm[2] * x.nrm[2]);
                if (l < 0.1f) continue;
                const std::array<float, 3> nn{x.nrm[0] / l, x.nrm[1] / l, x.nrm[2] / l};
                auto [it, added] = creases.try_emplace(position_key(x), nn, false);
                if (!added && nn[0] * it->second.first[0] + nn[1] * it->second.first[1] + nn[2] * it->second.first[2] < 0.999f)
                    it->second.second = true;
            }
        }
        auto smooth_vertex = [&](const Vertex& x) {
            const auto it = creases.find(position_key(x));
            return it != creases.end() && !it->second.second;
        };
        uint32_t first = static_cast<uint32_t>(ib_static_used / 4), n = 0;
        Batch cur{kNoTexture, -1, first, 0};
        bool open = false;
        for (const MeshTri& t : g.tris) {
            // With sampling disabled only the authored presence affects culling. Keep
            // refraction batches separate because each may read the previous draw.
            const int32_t lightmap = (!opt.lightmaps && !opt.transparent_surfaces && t.lightmap >= 0)
                ? 0 : t.lightmap;
            // two-texture items (combine_mode_uses_tex1): the second texture, its combine mode and parameter split batches
            const bool two = t.tex2 != kNoTexture && combine_mode_uses_tex1(t.tex2_mode);
            const uint32_t tex2 = two ? t.tex2 : kNoTexture;
            const uint8_t mode2 = two ? t.tex2_mode : 0xFF, param2 = two ? t.tex2_param : 0, env2 = two ? t.tex2_env : 0;
            if (!open || t.tex != cur.tex || lightmap != cur.lightmap || tex2 != cur.tex2 || mode2 != cur.tex2_mode || param2 != cur.tex2_param ||
                env2 != cur.tex2_env) {
                if (open && n) { cur.count = n; gm.batches.push_back(cur); }
                cur = Batch{t.tex, lightmap, first + static_cast<uint32_t>(indices.size()), 0};
                cur.tex2 = tex2; cur.tex2_mode = mode2; cur.tex2_param = param2; cur.tex2_env = env2;
                n = 0; open = true;
            }
            ++cur.triangles;
            for (int axis = 0; axis < 3; ++axis) {
                const float center = (g.pos[3*t.i0+axis] + g.pos[3*t.i1+axis] + g.pos[3*t.i2+axis]) / 3.f;
                cur.center[axis] += (center - cur.center[axis]) / cur.triangles;
            }
            auto append_winding = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
                auto edge2 = [&](const Vertex& a, const Vertex& b) {
                    const float dx = a.pos[0] - b.pos[0], dy = a.pos[1] - b.pos[1], dz = a.pos[2] - b.pos[2];
                    return dx * dx + dy * dy + dz * dz;
                };
                const Vertex& v0 = vertices[i0], &v1 = vertices[i1], &v2 = vertices[i2];
                const float max_edge = std::sqrt(std::max({edge2(v0, v1), edge2(v1, v2), edge2(v2, v0)}));
                auto normal_dot = [](const Vertex& a, const Vertex& b) {
                    const float na = std::sqrt(a.nrm[0] * a.nrm[0] + a.nrm[1] * a.nrm[1] + a.nrm[2] * a.nrm[2]);
                    const float nb = std::sqrt(b.nrm[0] * b.nrm[0] + b.nrm[1] * b.nrm[1] + b.nrm[2] * b.nrm[2]);
                    if (na < 0.1f || nb < 0.1f) return 1.0f;
                    return (a.nrm[0] * b.nrm[0] + a.nrm[1] * b.nrm[1] + a.nrm[2] * b.nrm[2]) / (na * nb);
                };
                const float min_normal = std::min({normal_dot(v0, v1), normal_dot(v1, v2), normal_dot(v2, v0)});
                // Curved faces only (the normals differ across the triangle), never the light-mapped world: its
                // architecture stays sharp. The old test (edges longer than 1.0 world unit) excluded nearly every
                // character and prop triangle, so the option changed almost nothing.
                const bool eligible = subdivide && g.mesh_type != 7 && min_normal < 0.995f && min_normal > 0.2f &&
                                      max_edge > (opt.geometry_detail > 1 ? 0.10f : 0.22f);
                if (!eligible) {
                    indices.push_back(i0); indices.push_back(i1); indices.push_back(i2); n += 3;
                    return;
                }
                auto midpoint = [&](uint32_t ia, uint32_t ib) {
                    const Vertex& a = vertices[ia];
                    const Vertex& b = vertices[ib];
                    Vertex m{};
                    for (int k = 0; k < 3; ++k) {
                        m.pos[k] = (a.pos[k] + b.pos[k]) * 0.5f;
                        m.nrm[k] = (a.nrm[k] + b.nrm[k]) * 0.5f;
                    }
                    for (int k = 0; k < 2; ++k) {
                        m.uv[k] = (a.uv[k] + b.uv[k]) * 0.5f;
                        m.uv2[k] = (a.uv2[k] + b.uv2[k]) * 0.5f;
                    }
                    m.shade = (a.shade + b.shade) * 0.5f;
                    // Rounded silhouette: the midpoint of the cubic Hermite curve through both ends with tangents
                    // perpendicular to their normals (PN-triangle edge), m = (a + b) / 2 + ((d.nb) nb - (d.na) na) / 8.
                    // It depends on the edge's two end vertices only, so the triangle on the other side computes the
                    // same point; edges touching a hard crease (one position, several normals) stay straight so that
                    // no crack can open there. Bounded to a fifth of the edge.
                    if (smooth_vertex(a) && smooth_vertex(b)) {
                        const float d[3] = {b.pos[0] - a.pos[0], b.pos[1] - a.pos[1], b.pos[2] - a.pos[2]};
                        const float la = std::sqrt(a.nrm[0] * a.nrm[0] + a.nrm[1] * a.nrm[1] + a.nrm[2] * a.nrm[2]);
                        const float lb = std::sqrt(b.nrm[0] * b.nrm[0] + b.nrm[1] * b.nrm[1] + b.nrm[2] * b.nrm[2]);
                        const float da = (d[0] * a.nrm[0] + d[1] * a.nrm[1] + d[2] * a.nrm[2]) / (la * la);
                        const float db = (d[0] * b.nrm[0] + d[1] * b.nrm[1] + d[2] * b.nrm[2]) / (lb * lb);
                        float off[3];
                        for (int k = 0; k < 3; ++k) off[k] = (db * b.nrm[k] - da * a.nrm[k]) * 0.125f;
                        const float len = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
                        const float limit = 0.2f * std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                        const float s = len > limit ? limit / len : 1.0f;
                        for (int k = 0; k < 3; ++k) m.pos[k] += off[k] * s;
                    }
                    const float normal_length = std::sqrt(m.nrm[0] * m.nrm[0] + m.nrm[1] * m.nrm[1] + m.nrm[2] * m.nrm[2]);
                    if (normal_length > 0.1f) {
                        // Preserve authored depth at seams and coplanar decals while smoothing lighting.
                        for (float& component : m.nrm) component /= normal_length;
                    }
                    const uint32_t index = static_cast<uint32_t>(vertices.size());
                    vertices.push_back(m);
                    return index;
                };
                const uint32_t ab = midpoint(i0, i1), bc = midpoint(i1, i2), ca = midpoint(i2, i0);
                const uint32_t sub[12] = {i0, ab, ca, ab, i1, bc, ca, bc, i2, ab, bc, ca};
                indices.insert(indices.end(), sub, sub + 12); n += 12;
            };
            // Voodoo culling sign to a fixed winding: front = counter-clockwise with y up
            if (!t.cull || t.sign) append_winding(t.i0, t.i1, t.i2);
            if (!t.cull || !t.sign) append_winding(t.i0, t.i2, t.i1);
        }
        if (open && n) { cur.count = n; gm.batches.push_back(cur); }
        if (g.mesh_type != 7 && vertices.size() <= kMorphMaxVertices) {
            uint64_t h = 1469598103934665603ull ^ vertices.size();
            for (uint32_t i : indices) h = (h ^ i) * 1099511628211ull;
            for (const Batch& b : gm.batches) h = (h ^ (static_cast<uint64_t>(b.first - first) << 32 | b.count)) * 1099511628211ull;
            gm.topology = h;
            gm.cpu = vertices;
        }
        std::memcpy(vb_static_p + vb_static_used, vertices.data(), vertices.size() * sizeof(Vertex));
        std::memcpy(ib_static_p + ib_static_used, indices.data(), indices.size() * sizeof(uint32_t));
        gm.vertex_count = static_cast<uint32_t>(vertices.size());
        vb_static_used += vertices.size() * sizeof(Vertex);
        ib_static_used += indices.size() * sizeof(uint32_t);
        ++stats.meshes;
        return mesh_cache.emplace(cache_key, std::move(gm)).first->second;
    }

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

    void reset_graphics_bindings() {
        bound_pso = nullptr;
        for (uint32_t& srv : bound_root_srv) srv = ~0u;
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
    void copy_destination_for_read() {
        if (opt.msaa == 1) {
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
    void resolve_soft_depth(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
        const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER to[2] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr),
                                        transition(soft_depth.get(), sr, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        const D3D12_CPU_DESCRIPTOR_HANDLE target = rtv(14);
        cmd->OMSetRenderTargets(1, &target, FALSE, nullptr);
        cmd->ResourceBarrier(2, to);
        set_graphics_root_descriptor_table(4, kSrvDepth);
        set_pipeline_state(pso_soft_depth.get());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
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
    void flush_water(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, bool fog_on, bool solid = false, bool ocean = false) {
        std::vector<WaterBatch>& pending = ocean ? ocean_pending : solid ? ice_pending : water_pending;
        if (pending.empty()) return;
        if (rt_frame && !rt_applied) return;       // ray-traced lighting not applied yet: the water waits for the lit picture and the acceleration structure
        ++stats.water_runs;
        copy_destination();                                    // the picture behind the water (single sample)
        // The depth copy holds what lies under the surfaces. Ocean water writes its surface depth, so a later run of the same frame must not take a new
        // copy: it would see the planes of the earlier runs as a bed at the surface (contact / shore foam along every join of two lake planes).
        // The copy of the first ocean run of the frame stays; non-ocean water takes a live copy as before.
        bool zw_run = false;
        for (const WaterBatch& w : pending) zw_run = zw_run || w.zw;
        if (!(zw_run && ocean_bed_ready)) {
        ocean_bed_ready = zw_run;
        {
            D3D12_RESOURCE_BARRIER b[2] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                           transition(water_depth.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
            cmd->ResourceBarrier(2, b);
            cmd->CopyResource(water_depth.get(), depth.get());
            std::swap(b[0].Transition.StateBefore, b[0].Transition.StateAfter);
            std::swap(b[1].Transition.StateBefore, b[1].Transition.StateAfter);
            cmd->ResourceBarrier(2, b);
        }
        }
        // the run works inside the screen bounds of its batches (clears, surface draws, resolve): the rest of the picture is not touched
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
        const D3D12_RECT saved_scissor = scissor_cur;
        if (run_rect.right <= run_rect.left || run_rect.bottom <= run_rect.top) { pending.clear(); return; }      // nothing of it is on screen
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
        if (rt_water && rt && rt_traced && rt->instances() > 0 && rt->tlas_address()) {
            // ray-traced reflection and refraction of the water surface against the frame's acceleration structure (clamped to this run's bounds)
            gdl::rt::WaterParams wp = water_frame;
            wp.surface_srv = kSrvWaterSurf;
            wp.need_refraction = !solid;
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
            { static const float dbg = [] { const char* e = std::getenv("GDL_SCENE_FLUID_DEBUG"); return e ? static_cast<float>(std::atoi(e)) : 0.0f; }(); cb.relief[3] = dbg; }   // test output of the resolve
            Tex base_tex, surf_tex;
            base_tex.valid = true; base_tex.srv = kSrvWaterBase; base_tex.mat_srv = kSrvWaterBlock;
            surf_tex.valid = true; surf_tex.srv = kSrvWaterSurf;
            DrawState state;
            state.fog = true;
            if (submit(state, cb, &base_tex, &surf_tex, false, fog_on)) {
                bound_vb = -1;
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                cmd->DrawInstanced(3, 1, 0, 0);
            }
        }
        override_pso = saved_override;
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(3, b);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->RSSetScissorRects(1, &saved_scissor);
        pending.clear();
        refraction_copy_at = ~0u;                              // glass after the water must copy the new picture
    }
    bool ocean_bed_ready = false;                              // the depth copy of the frame's first ocean run (the bed under the lake planes) is valid
    bool water_rt_ready = false;                               // the ray-traced water pass provided reflection / refraction this frame

    bool submit(const DrawState& st, DrawCB& cb, const Tex* t0, const Tex* t1, bool cull, bool fog_on) {
        if (draw_count >= kMaxDraws) { ++stats.draws_dropped; solid_draw = false; solid_variant = 0; return false; }
        if (st.zwrite) soft_depth_dirty = true;          // the scene depth changed: the soft-shaft copy is stale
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
        cmd->SetGraphicsRootConstantBufferView(0, fx->cb_draw->GetGPUVirtualAddress() + static_cast<UINT64>(draw_count) * kDrawStride);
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
        if (om.topology != gm.topology || om.cpu.size() != gm.cpu.size()) { ++stats.morph_mismatch; return own; }
        uint32_t first = 0;
        Vertex* d = dyn(static_cast<uint32_t>(gm.cpu.size()), first);
        if (!d) return own;
        const float w = std::min(o.morph_w, 1.0f), w0 = 1.0f - w;
        for (size_t i = 0; i < gm.cpu.size(); ++i) {
            const Vertex& a = gm.cpu[i];
            const Vertex& b = om.cpu[i];
            d[i] = a;
            for (int k = 0; k < 3; ++k) { d[i].pos[k] = a.pos[k] * w0 + b.pos[k] * w; d[i].nrm[k] = a.nrm[k] * w0 + b.nrm[k] * w; }
            d[i].shade = a.shade * w0 + b.shade * w;
        }
        ++stats.morphs;
        return static_cast<int32_t>(first);
    }

    Vertex* dyn(uint32_t count, uint32_t& first) {
        if (vb_dyn_used + static_cast<uint64_t>(count) * sizeof(Vertex) > kDynVb) { ++stats.dyn_dropped; return nullptr; }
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

    // ---- summoning (kSummoningEffects): per-object constants for materialising creatures and charging generators
    struct SummonTarget {
        uint32_t node = 0, rgb = 0;
        uint32_t form = 0, glow = 0;          // 0..255; form 0 = not materialising, glow 0 = no generator glow
        float origin[4] = {}, up[4] = {};
    };
    std::vector<SummonTarget> summon_targets_;
    static uint32_t pack_rgb(const std::array<float, 3>& c) {
        uint32_t rgb = 0;
        for (unsigned k = 0; k < 3; ++k) rgb |= static_cast<uint32_t>(std::clamp(c[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (k * 8);
        return rgb;
    }
    void gather_summon_targets(const SceneFrame& f, const ViewState& v, unsigned effects) {
        summon_targets_.clear();
        // spawn-in is only the flash-and-sparks pop now: no dissolve-in and no generator mesh glow (user, 2026-11-26)
        (void)f; (void)v; (void)effects;
    }
    // Summoning geometry, part of the additive gore glow draw (bloom, upscaler reactive mask and motion vectors as the
    // other host glows): per spawn only the "pop" - a flash at the body and sparks thrown out of it. The generator
    // charge-up, dissolve-in, shockwaves, pillar and arc were removed (user, 2026-11-26). room() guards every write.
    template <class Project, class Visible>
    void draw_summoning(const SceneFrame& f, Vertex* out, uint32_t& count, size_t capacity, Project& project,
                        Visible& visible, float xs, unsigned sparks) {
        constexpr float pi = 3.14159265358979323846f;
        const float time = f.state.game_time;
        const float dt = std::clamp(f.state.dt, 1.0f / 240.0f, 0.1f);
        auto room = [&](size_t n) { return count + n <= capacity; };
        auto hot_of = [](const float* c, float* hot) { for (unsigned k = 0; k < 3; ++k) hot[k] = std::min(1.0f, c[k] * 0.5f + 0.5f); };
        // a screen-facing glow disc of a world radius (the glow tile gives the falloff)
        auto glow_disc = [&](const float c[3], float world_radius, const float colour[3], float alpha, unsigned rays) {
            Vertex mid;
            if (alpha <= 0.003f || !project(c, c, mid, colour, std::min(alpha, 1.0f))) return;
            const float r = world_radius * mid.pos[2] * xs;
            for (unsigned j = 0; j < rays; ++j) {
                if (!room(3)) return;
                Vertex* t = out + count;
                const float a = j * 2.0f * pi / rays, b = (j + 1) * 2.0f * pi / rays;
                t[0] = t[1] = t[2] = mid;
                const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
                t[1].pos[0] += ca * r; t[1].pos[1] += sa * r; t[1].uv2[0] += ca * r; t[1].uv2[1] += sa * r;
                t[2].pos[0] += cb * r; t[2].pos[1] += sb * r; t[2].uv2[0] += cb * r; t[2].uv2[1] += sb * r;
                gore_texture_uv(GoreMaterial::kGlow, 0.5f, 0.5f, t[0].uv);
                gore_texture_uv(GoreMaterial::kGlow, 0.5f + ca * 0.48f, 0.5f + sa * 0.48f, t[1].uv);
                gore_texture_uv(GoreMaterial::kGlow, 0.5f + cb * 0.48f, 0.5f + sb * 0.48f, t[2].uv);
                count += 3;
            }
        };
        // a tapering streak from head (full width) to tail (a point)
        auto streak = [&](const Vertex& head, const Vertex& tail, float width, float tail_alpha) {
            if (!room(3)) return;
            const float dx = tail.pos[0] - head.pos[0], dy = tail.pos[1] - head.pos[1];
            const float len = std::hypot(dx, dy);
            if (!(len > 0.05f)) return;
            const float nx = -dy / len * width, ny = dx / len * width;
            Vertex* t = out + count;
            t[0] = head; t[1] = head; t[2] = tail;
            t[0].pos[0] += nx; t[0].pos[1] += ny; t[0].uv2[0] += nx; t[0].uv2[1] += ny;
            t[1].pos[0] -= nx; t[1].pos[1] -= ny; t[1].uv2[0] -= nx; t[1].uv2[1] -= ny;
            t[2].shade *= tail_alpha;
            for (unsigned k = 0; k < 3; ++k) gore_texture_uv(GoreMaterial::kGlow, 0.5f, 0.5f, t[k].uv);
            count += 3;
        };
        for (const SummonEvent& s : f.gore.summons) {
            const float age = time - s.born;
            if (age < 0.0f || age >= kSummonLife || !visible(s.origin)) continue;
            const float* colour = s.colour.data();
            float hot[3];
            hot_of(colour, hot);
            const float body[3] = {s.origin[0], s.origin[1] + s.height * 0.5f, s.origin[2]};
            const float reach = std::max(s.radius, s.height * 0.6f);
            // no flash disc at the body: it read as a bright white glow above the spawn holes (user, 2026-11-27)
            (void)glow_disc;
            // sparks thrown out of the burst
            for (unsigned k = 0; k < sparks; ++k) {
                uint32_t h = (s.seed + k * 0x85EBCA6Bu) | 1u;
                const float theta = random_wobble(h) * 2.0f * pi, speed = (2.5f + 4.5f * random_wobble(h)) * reach * 0.5f;
                const float up = (2.0f + 5.0f * random_wobble(h)) * s.height * 0.5f, life = 0.45f + 0.4f * random_wobble(h);
                if (age >= life) continue;
                const float gravity = 9.0f * s.height;
                auto at = [&](float a, float p[3]) {
                    a = std::max(a, 0.0f);
                    p[0] = body[0] + std::cos(theta) * speed * a;
                    p[1] = body[1] - s.height * 0.2f + up * a - 0.5f * gravity * a * a;
                    p[2] = body[2] + std::sin(theta) * speed * a;
                };
                float hp[3], tp[3], op[3];
                at(age, hp); at(age - 0.10f, tp); at(age - dt, op);
                Vertex head, tail;
                const float al = 1.0f - age / life;
                if (project(hp, op, head, hot, al) && project(tp, tp, tail, colour, al))
                    streak(head, tail, std::clamp(xs * head.pos[2] * s.height * 0.016f, 0.5f, 1.8f), 0.0f);
            }
        }
    }

    // The creature / generator node is often an invisible parent of the drawn meshes: walk up (as the gore walk does).
    const SummonTarget* summon_target(const GuestRam& ram, const SceneObject& o) const {
        if (summon_targets_.empty()) return nullptr;
        uint32_t node = o.node;
        for (unsigned depth = 0; node && depth < 24; ++depth) {
            const auto it = std::lower_bound(summon_targets_.begin(), summon_targets_.end(), node,
                                             [](const SummonTarget& t, uint32_t n) { return t.node < n; });
            if (it != summon_targets_.end() && it->node == node) return &*it;
            if (!ram.ok(node, 0x1Cu)) break;
            node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
        }
        return nullptr;
    }

    // ---- realm-select hub atmosphere (scene_realm_hub_fx.h): per-diorama god rays, fog, lights, bats, storms, grade
    realm_hub::HubFx hub_fx_;
    bool hub_built_ = false;        // hub_fx_ already built this frame (the sky curtain layer is drawn early, the rest after the scene)
    bool hub_sky_early_ = false;    // layer kSkyAlpha already drawn right after the sky ring
    bool hub_ring_seen_ = false;
    std::vector<std::pair<Mat34, char>> hub_key_fx_;   // stage-select keys drawn this frame (world matrix, realm letter): their subtle sparkle (pfx_draw)
    void realm_hub_pass(const GuestRam& ram, const SceneFrame& f, const ViewState& v, const ViewState& pv, float xs, float ys,
                        float cx, float cy, float pxs, float pys, float pcx, float pcy,
                        const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, unsigned layers = ~0u) {
        if (!hub_built_) realm_hub::build(f, v, [&](const SceneObject& o) { return geo.get(ram, o); }, hub_fx_);
        hub_built_ = true;
        if (hub_fx_.prims.empty() && hub_fx_.grade.weight <= 0.0f) return;
        auto gore_tex_it = tex_cache.find(kGoreTextureId);
        if (gore_tex_it == tex_cache.end())
            gore_tex_it = tex_cache.emplace(kGoreTextureId, upload(gore_texture_atlas().data(), kGoreAtlasWidth, kGoreAtlasHeight, 0xC0)).first;
        const Tex& glow = gore_tex_it->second;
        auto cloud_it = tex_cache.find(0xFFFFFFFCu);    // procedural cloud puffs (realm_hub::cloud_texture)
        if (cloud_it == tex_cache.end())
            cloud_it = tex_cache.emplace(0xFFFFFFFCu, upload(realm_hub::cloud_texture().data(), 512, 512, 0xC0)).first;
        const Tex& cloud = cloud_it->second;
        int cur_tex = 0, cur_var = 0;
        const float near_z = f.view.near_z > 0.0f ? f.view.near_z : 1.0f;
        struct P2 { float x, y, oow, px, py; };
        auto proj = [&](const float w[3], P2& o) {
            float a[3], b[3];
            mat_xform(v.view_matrix, w, a);
            mat_xform(pv.view_matrix, w, b);
            if (a[2] < near_z || b[2] < near_z) return false;
            o.oow = 1.0f / a[2];
            o.x = a[0] * o.oow * xs + cx; o.y = a[1] * o.oow * ys + cy;
            o.px = b[0] / b[2] * pxs + pcx; o.py = b[1] / b[2] * pys + pcy;
            return true;
        };
        auto put = [&](Vertex& vert, const P2& p, float dx, float dy, float u, float t, const float* c) {
            const float rgb[3] = {c[0], c[1], c[2]};
            screen_vertex(vert, p.x + dx, p.y + dy, p.oow, 0.0f, 0.0f, p.px + dx, p.py + dy, rgb, c[3]);
            if (cur_tex >= 2) {
                vert.uv[0] = static_cast<float>(cur_var & 15) + 0.002f + u * 0.996f;
                vert.uv[1] = static_cast<float>((cur_var >> 4) & 15) + 0.002f + t * 0.996f;
            } else if (cur_tex == 1) {
                vert.uv[0] = ((cur_var & 1) + 0.01f + u * 0.98f) * 0.5f;
                vert.uv[1] = ((cur_var >> 1) + 0.01f + t * 0.98f) * 0.5f;
            } else {
                gore_texture_uv(GoreMaterial::kGlow, u, t, vert.uv);
            }
        };
        const bool motion_was = no_motion;
        no_motion = true;
        bind_vb(1);
        static const unsigned layer_mask = [] { const char* e = std::getenv("GDL_SCENE_REALM_HUB_LAYERS"); return e && *e ? static_cast<unsigned>(std::strtoul(e, nullptr, 0)) : ~0u; }();   // diagnostic
        for (uint8_t layer = 0; layer < realm_hub::kLayers; ++layer) {
            if (!(layer_mask >> layer & 1u) || !(layers >> layer & 1u)) continue;
            if (layer == realm_hub::kGrade) {
                const auto& gr = hub_fx_.grade;
                if (gr.weight <= 0.001f) continue;
                cur_tex = 0; cur_var = 0;   // put() reads these: the grade quad must not inherit the last cloud layer's atlas UV
                constexpr int N = 8;
                uint32_t first = 0;
                Vertex* vv = dyn(N * N * 6, first);
                if (!vv) continue;
                uint32_t n = 0;
                auto col = [&](int i, int j, float out[4]) {
                    const float u = i / float(N) * 2.0f - 1.0f, w = j / float(N) * 2.0f - 1.0f;
                    const float r2 = std::min(1.0f, (u * u * 0.85f + w * w) * 0.6f);
                    const float e = r2 * r2 * (3.0f - 2.0f * r2);
                    for (int k = 0; k < 3; ++k) {
                        const float m = gr.centre[k] + (gr.edge[k] - gr.centre[k]) * e;
                        out[k] = 1.0f + (m - 1.0f) * gr.weight;
                    }
                    out[3] = 1.0f;
                };
                for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) {
                    const int ci[6][2] = {{i, j}, {i + 1, j}, {i + 1, j + 1}, {i, j}, {i + 1, j + 1}, {i, j + 1}};
                    for (auto& q : ci) {
                        float c4[4]; col(q[0], q[1], c4);
                        const float sx = game_w * q[0] / N - wide_dx * 0.0f, sy = 384.0f * q[1] / N;
                        const P2 p{sx, sy, 1.0f / 4096.0f, sx, sy};
                        put(vv[n++], p, 0, 0, 0.5f, 0.5f, c4);
                    }
                }
                DrawState ds = particle_state(0, 0x800000u);
                ds.blend_src = 2; ds.blend_dst = 0; ds.depth_test = false; ds.zwrite = false;
                DrawCB cb{}; cb.flags = F_SCREEN | F_HOST_GLOW;
                if (submit(ds, cb, &glow, nullptr, false, false)) cmd->DrawInstanced(n, 1, first, 0);
                continue;
            }
            for (int texi = 0; texi < 4; ++texi) {
            cur_tex = texi;
            size_t count = 0;
            for (const auto& p : hub_fx_.prims) if (p.layer == layer && p.tex == texi) count += p.kind == realm_hub::Prim::kTri ? 3 : 6;
            if (!count) continue;
            uint32_t first = 0;
            Vertex* vv = dyn(static_cast<uint32_t>(count), first);
            if (!vv) continue;
            uint32_t n = 0;
            for (const auto& p : hub_fx_.prims) {
                if (p.layer != layer || p.tex != texi) continue;
                cur_var = p.variant;
                if (p.kind == realm_hub::Prim::kSprite) {
                    P2 c;
                    if (!proj(p.p[0], c)) continue;
                    const float hx = p.size[0] * xs * c.oow, hy = p.size[1] * ys * c.oow;
                    if (hx < 0.05f && hy < 0.05f) continue;
                    const float cr = std::cos(p.rot), sr = std::sin(p.rot);
                    const float corner[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
                    for (auto& q : corner) {
                        const float a = (q[0] * 2 - 1) * hx, b = (q[1] * 2 - 1) * hy;
                        put(vv[n++], c, a * cr - b * sr, a * sr + b * cr, q[0], q[1], p.rgba[0]);
                    }
                } else if (p.kind == realm_hub::Prim::kBeam) {
                    P2 a, b;
                    if (!proj(p.p[0], a) || !proj(p.p[1], b)) continue;
                    float dx = b.x - a.x, dy = b.y - a.y;
                    const float l = std::sqrt(dx * dx + dy * dy);
                    if (l < 1e-3f) continue;
                    dx /= l; dy /= l;
                    const float nx = -dy, ny = dx;
                    const float wa = std::max(0.6f, p.size[0] * xs * a.oow), wb = std::max(0.6f, p.size[1] * xs * b.oow);
                    put(vv[n++], a, -nx * wa, -ny * wa, 0, 0.5f, p.rgba[0]);
                    put(vv[n++], a, nx * wa, ny * wa, 1, 0.5f, p.rgba[0]);
                    put(vv[n++], b, nx * wb, ny * wb, 1, 0.5f, p.rgba[1]);
                    put(vv[n++], a, -nx * wa, -ny * wa, 0, 0.5f, p.rgba[0]);
                    put(vv[n++], b, nx * wb, ny * wb, 1, 0.5f, p.rgba[1]);
                    put(vv[n++], b, -nx * wb, -ny * wb, 0, 0.5f, p.rgba[1]);
                } else {
                    P2 q[3];
                    if (!proj(p.p[0], q[0]) || !proj(p.p[1], q[1]) || !proj(p.p[2], q[2])) continue;
                    for (auto& x : q) put(vv[n++], x, 0, 0, 0.5f, 0.5f, p.rgba[0]);
                }
            }
            if (!n) continue;
            const bool additive = layer == realm_hub::kSkyAdd || layer == realm_hub::kGlowAdd;
            // Sky layers: a short soft fade (about 1.7 units at the ring) instead of a hard depth test. The painted sky ring is
            // only a few units behind the dioramas, so a hard test cut sky bands, beams and aurora along straight lines
            // wherever they crossed it (horizontal steps in the mountain sky, vertical edges on the desert beam).
            const bool sky = layer == realm_hub::kSkyAlpha || layer == realm_hub::kSkyAdd;
            const bool soft = (layer == realm_hub::kFogAlpha || sky) && soft_on;
            DrawState ds = particle_state(0, 0x800000u);
            ds.blend_src = 1; ds.blend_dst = additive ? 4 : 5;
            ds.depth_test = true; ds.zwrite = false;
            DrawCB cb{}; cb.flags = F_SCREEN | F_HOST_GLOW;
            if (texi >= 2) { cb.spfx[2] = f.state.game_time; cb.spfx[3] = static_cast<float>(texi); }
            Tex t0 = texi == 1 ? cloud : glow;
            if (soft) {
                if (soft_depth_dirty) { resolve_soft_depth(targets, dsv); bind_vb(1); }
                t0.mat_srv = kSrvSoftBlock; cb.flags |= F_SOFT;
                if (sky) cb.spfx[1] = 1.0f;   // fade length (scene_shaders.h F_SOFT): 1.0 x (1 + 0.02 z)
            }
            // The two heat-haze layers read a copy of the picture so far (dsttex, t2 = root table 4, bound explicitly:
            // nothing earlier in the pass guarantees it). scene_shaders.h F_HOST_GLOW: kHeat | F_ALPHA_MASK1 shifts the
            // picture by rgba.rg per sprite (dream, battlefield); kHaze | F_ENV1 ripples it (mountain, desert).
            if (layer == realm_hub::kHeat || layer == realm_hub::kHaze) {
                copy_destination_for_read();
                set_graphics_root_descriptor_table(4, kSrvDst);
                cb.flags |= layer == realm_hub::kHeat ? F_ALPHA_MASK1 : F_ENV1;
            }
            if (submit(ds, cb, &t0, nullptr, false, false)) cmd->DrawInstanced(n, 1, first, 0);
            }
        }
        no_motion = motion_was;
    }

    void draw_gore(const SceneFrame& f, const ViewState& v, const ViewState& pv, float xs, float ys,
                   float cx, float cy, float pxs, float pys, float pcx, float pcy, bool fog_on,
                   const OutputTargets& out) {
        const bool death_spectacle = (opt.enhancements & kDeathSpectacle) != 0;
        // projected decals take over the floor marks of the battle-marks enhancement
        const bool marks = (opt.enhancements & kBattleMarks) != 0 && !(opt.decals && fxr.gpu && fxr.gpu->has_decals());
        const bool remains = opt.gore_level != 0;
        const bool summoning = (opt.enhancements & kSummoningEffects) != 0 && !opt.exact565 &&
                               !(f.gore.generators.empty() && f.gore.summons.empty());
        if (!(death_spectacle || marks || remains || summoning || (opt.enhancements & (kDamageReactions | kProjectileFeedback)))) return;
        static const bool gore_perf = std::getenv("GDL_GORE_PERF") != nullptr;
        const auto gore_t0 = gore_perf ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const float near_z = f.view.near_z > 0.0f ? f.view.near_z : 1.0f;
        auto gore_tex_it = tex_cache.find(kGoreTextureId);
        if (gore_tex_it == tex_cache.end())
            gore_tex_it = tex_cache.emplace(kGoreTextureId,
                                            upload(gore_texture_atlas().data(), kGoreAtlasWidth,
                                                   kGoreAtlasHeight, 0xC0)).first;
        const Tex& gore_tex = gore_tex_it->second;
        constexpr float pi = 3.14159265358979323846f;
        const float time = f.state.game_time;
        auto project = [&](const float world[3], const float previous[3], Vertex& vertex, const float colour[3],
                           float alpha, float alpha2 = -1.0f) {
            float now[3], old[3];
            mat_xform(v.view_matrix, world, now);
            mat_xform(pv.view_matrix, previous, old);
            if (now[2] < near_z || old[2] < near_z) return false;
            const float oow = 1.0f / now[2], poow = 1.0f / old[2];
            const float sx = now[0] * oow * xs + cx, sy = now[1] * oow * ys + cy;
            const float psx = old[0] * poow * pxs + pcx, psy = old[1] * poow * pys + pcy;
            screen_vertex(vertex, sx, sy, oow, 0.0f, 0.0f, psx, psy, colour, alpha2 < 0.0f ? alpha : alpha2);
            return true;
        };
        auto visible = [&](const float world[3]) {
            float p[3];
            mat_xform(v.view_matrix, world, p);
            if (p[2] < near_z) return false;
            const float sx = p[0] / p[2] * xs + cx, sy = p[1] / p[2] * ys + cy;
            return sx > -game_w * 0.5f && sx < game_w * 1.5f && sy > -384.0f && sy < 768.0f;
        };
        auto terrain_triangle = [&](Vertex* out, const float center[3], const float a[3], const float b[3],
                                    const float colour[3], float alpha, GoreMaterial material,
                                    float uc, float vc, float ua, float va, float ub, float vb) {
            if (!project(center, center, out[0], colour, alpha) ||
                !project(a, a, out[1], colour, alpha) ||
                !project(b, b, out[2], colour, alpha)) return false;
            gore_pool_uv(material, uc, vc, out[0].uv);
            gore_pool_uv(material, ua, va, out[1].uv);
            gore_pool_uv(material, ub, vb, out[2].uv);
            return true;
        };
        // A triangle fan (centre + closed ring of n points, n <= 20) with every vertex projected once and built in local
        // memory, then copied out: the per-triangle form projected the centre n times and each ring point twice and read
        // back the (write-combined) vertex buffer for the tint. Same vertices, same triangles (benchmark 2026-12-05).
        auto emit_fan = [&](Vertex* out, const float center[3], const float (*ring)[3], const float (*ring_uv)[2], unsigned n,
                            const float colour[3], float alpha, GoreMaterial material, float sheen, float rim, bool tint) {
            Vertex c;
            if (!project(center, center, c, colour, alpha)) return 0u;
            gore_pool_uv(material, 0.5f, 0.5f, c.uv);
            // Multiplicative tint preserves deep arterial hue (additive white turns stacked blood pools milky pink-white!)
            if (tint) for (int k = 0; k < 3; ++k) c.nrm[k] = std::min(1.0f, c.nrm[k] * (1.0f + sheen));
            Vertex rv[20]; bool ok[20];
            for (unsigned i = 0; i < n; ++i) {
                ok[i] = project(ring[i], ring[i], rv[i], colour, alpha);
                if (!ok[i]) continue;
                gore_pool_uv(material, ring_uv[i][0], ring_uv[i][1], rv[i].uv);
                if (tint) for (int k = 0; k < 3; ++k) rv[i].nrm[k] *= rim;
            }
            Vertex tri[60]; unsigned count = 0;
            for (unsigned i = 0; i < n; ++i) {
                const unsigned j = i + 1 < n ? i + 1 : 0;
                if (!ok[i] || !ok[j]) continue;
                tri[count] = c; tri[count + 1] = rv[i]; tri[count + 2] = rv[j]; count += 3;
            }
            if (count) std::memcpy(out, tri, count * sizeof(Vertex));
            return count;
        };
        struct FanTable { float cs[20][2]; float uv[20][2]; };
        static const auto fan_table = [](unsigned n) {
            FanTable t{};
            for (unsigned i = 0; i < n; ++i) {
                const float a = i * 2.0f * 3.14159265358979323846f / n;
                t.cs[i][0] = std::cos(a); t.cs[i][1] = std::sin(a);
                t.uv[i][0] = 0.5f + t.cs[i][0] * 0.48f; t.uv[i][1] = 0.5f + t.cs[i][1] * 0.48f;
            }
            return t;
        };
        static const FanTable fan20 = fan_table(20), fan8 = fan_table(8);

        // Persistent, irregular pools are one batched alpha-blended draw. Their seed is stable, so
        // the silhouette never crawls while the camera or interpolation phase changes. Pools bleed
        // outwards after they are born; fresh pools catch a view-dependent wet specular glint.
        const uint32_t pool_vertices = static_cast<uint32_t>(
            (remains ? f.gore.pools.size() * 78u + f.gore.drops.size() * 18u : 0u) +
            (marks ? f.gore.marks.size() * 60u : 0u) +
            ((remains || death_spectacle) ? f.gore.fragments.size() * 24u : 0u));
        uint32_t first = 0;
        Vertex* pools = dyn(pool_vertices, first);
        uint32_t pool_count = 0;
        static const auto hexagon = [] {
            std::array<std::array<float, 2>, 6> points{};
            for (unsigned i = 0; i < points.size(); ++i)
                points[i] = {std::cos(i * pi / 3.0f), std::sin(i * pi / 3.0f)};
            return points;
        }();
        static const auto hex_uv = [] {
            std::array<std::array<float, 2>, 6> uv{};
            for (unsigned i = 0; i < 6; ++i) uv[i] = {0.5f + hexagon[i][0] * 0.48f, 0.5f + hexagon[i][1] * 0.48f};
            return uv;
        }();
        static constexpr float key_light[3] = {0.3328f, 0.8875f, 0.3189f};
        const float cam_pos[3] = {v.cam_matrix[9], v.cam_matrix[10], v.cam_matrix[11]};
        auto draw_pool = [&](const GorePool& pool, bool remains_pool) {
            const float spread = pool.grow > 0.0f ? gore_spread(time - pool.born, pool.grow)
                                                  : (time >= pool.born ? 1.0f : 0.0f);
            if (spread <= 0.0f || !visible(pool.center)) return;
            // Liquids land glossy and dry over about 15 s: the sheen goes, the colour darkens
            // (blood to a dark coagulated maroon-black, slime to a duller green) and the rim dries darkest.
            float colour[3] = {pool.colour[0], pool.colour[1], pool.colour[2]};
            float sheen = 0.0f, rim = 1.0f, dry = 1.0f;
            const bool liquid = pool.material == GoreMaterial::kFlesh || pool.material == GoreMaterial::kIchor ||
                                pool.material == GoreMaterial::kAcid;
            if (remains_pool && liquid) {
                dry = gore_dryness(time - pool.born);
                // Deep wet oxblood crimson drying to dark coagulated maroon-black
                if (pool.material == GoreMaterial::kFlesh) {
                    colour[0] *= 0.80f; colour[1] *= 0.55f; colour[2] *= 0.55f;
                }
                const float keep[3] = {0.42f, 0.55f, 0.55f}, brown[3] = {0.045f, 0.022f, 0.018f};
                for (int k = 0; k < 3; ++k) {
                    const float dried = pool.material == GoreMaterial::kFlesh ? colour[k] * keep[k] + brown[k] : colour[k] * 0.62f;
                    colour[k] += (dried - colour[k]) * dry;
                }
                sheen = 0.22f * (1.0f - dry);
                rim = 0.88f - 0.24f * dry;
            }
            uint32_t seed = pool.seed ? pool.seed : 1u;
            const unsigned segments = 20;
            float ring[20][3];
            const float ca = std::cos(pool.angle), sa = std::sin(pool.angle);
            const float ph1 = random_wobble(seed) * 6.2831853f;
            const float ph2 = random_wobble(seed) * 6.2831853f;
            for (unsigned i = 0; i < segments; ++i) {
                const float ang = i * (2.0f * pi / segments);
                const float w = random_wobble(seed);
                // Organic multi-lobe silhouette with occasional radiating splatter fingers
                const float lobes = 0.14f * std::sin(ang * 3.0f + ph1) + 0.09f * std::cos(ang * 5.0f + ph2);
                const float finger = (liquid && w > 0.78f) ? (w - 0.78f) * 1.65f : 0.0f;
                const float wobble = (0.72f + lobes + w * 0.28f + finger) * spread;
                const float x = fan20.cs[i][0] * pool.radius_x * wobble;
                const float z = fan20.cs[i][1] * pool.radius_z * wobble;
                ring[i][0] = pool.center[0] + ca * x - sa * z * 0.86f;
                ring[i][1] = pool.center[1] + ((i % 3 == 0) ? 0.0025f : 0.0f);
                ring[i][2] = pool.center[2] + sa * x + ca * z * 0.86f;
            }
            pool_count += emit_fan(pools + pool_count, pool.center, ring, fan20.uv, segments, colour, pool.alpha, pool.material,
                                   sheen, rim, true);
            // View-dependent glossy wet specular glint on fresh liquid pools (fades out as blood dries)
            if (remains_pool && liquid && dry < 0.85f && pool.radius_x * spread > 0.35f) {
                float vx = cam_pos[0] - pool.center[0], vy = cam_pos[1] - pool.center[1], vz = cam_pos[2] - pool.center[2];
                const float vl = std::sqrt(vx * vx + vy * vy + vz * vz);
                if (vl > 1e-3f) {
                    vx /= vl; vy /= vl; vz /= vl;
                    float hx = vx + key_light[0], hy = vy + key_light[1], hz = vz + key_light[2];
                    const float hl = std::sqrt(hx * hx + hy * hy + hz * hz);
                    if (hl > 1e-3f) {
                        const float ndh = std::max(0.0f, hy / hl);
                        const float spec = std::pow(ndh, 14.0f) * (1.0f - dry);
                        if (spec > 0.04f) {
                            const float gx = pool.center[0] + (hx / hl) * pool.radius_x * spread * 0.22f;
                            const float gz = pool.center[2] + (hz / hl) * pool.radius_z * spread * 0.22f;
                            const float gc[3] = {gx, pool.center[1] + 0.004f, gz};
                            const float grx = pool.radius_x * spread * 0.34f, grz = pool.radius_z * spread * 0.22f;
                            float gring[6][3];
                            for (unsigned i = 0; i < 6; ++i) {
                                const float x = hexagon[i][0] * grx, z = hexagon[i][1] * grz;
                                gring[i][0] = gc[0] + ca * x - sa * z;
                                gring[i][1] = gc[1];
                                gring[i][2] = gc[2] + sa * x + ca * z;
                            }
                            const float glint_col[3] = {
                                std::min(1.0f, colour[0] * 1.4f + 0.45f),
                                std::min(1.0f, colour[1] * 1.4f + 0.22f),
                                std::min(1.0f, colour[2] * 1.4f + 0.22f)
                            };
                            pool_count += emit_fan(pools + pool_count, gc, gring, reinterpret_cast<const float(*)[2]>(hex_uv.data()), 6,
                                                   glint_col, std::min(0.28f, spec * 0.34f), GoreMaterial::kGlow, 0.0f, 1.0f, false);
                        }
                    }
                }
            }
            ++stats.gore_pools;
        };
        if (pools && remains) for (const auto& pool : f.gore.pools) draw_pool(pool, true);
        if (pools && marks) for (const auto& pool : f.gore.marks) draw_pool(pool, false);
        // Single-pass fragment evaluation (avoids running the multi-hop bounce solver twice for shadows + 3D chunks).
        struct FragEval {
            uint32_t idx = 0;
            float age = 0.0f;
            float px_r = 0.0f;
            GoreFragmentPath path{};
            GoreFragmentPose pose{};
        };
        std::vector<FragEval> visible_frags;
        if (remains || death_spectacle) {
            visible_frags.reserve(f.gore.fragments.size());
            for (uint32_t fi = 0; fi < f.gore.fragments.size(); ++fi) {
                const GoreFragment& fragment = f.gore.fragments[fi];
                const float age = time - fragment.born;
                if (age < 0.0f) continue;
                const GoreFragmentPath path = gore_fragment_path(fragment);
                if (fragment.fall && age >= path.contact) continue;
                const GoreFragmentPose pose = gore_fragment_pose(fragment, path, age);
                if (pose.shrink >= 0.99f) continue;
                float vp[3];
                mat_xform(v.view_matrix, pose.position.data(), vp);
                if (vp[2] < near_z) continue;
                const float oow = 1.0f / vp[2];
                const float sx = vp[0] * oow * xs + cx, sy = vp[1] * oow * ys + cy;
                if (!(sx > -game_w * 0.5f && sx < game_w * 1.5f && sy > -384.0f && sy < 768.0f)) continue;
                const float px_r = fragment.radius * oow * xs;
                if (px_r < 0.7f) continue;   // sub-pixel LOD cull
                visible_frags.push_back({fi, age, px_r, path, pose});
            }
        }
        // Contact shadows: a soft dark disc on the floor under every visible chunk (skipped for tiny <1.5px chunks).
        if (pools && !visible_frags.empty()) for (const FragEval& fe : visible_frags) {
            const GoreFragment& fragment = f.gore.fragments[fe.idx];
            if (fragment.fall || fe.px_r < 1.5f) continue;
            const float rest_y = fragment.floor_y + gore_rest_lift(fragment);
            const float above = std::max(0.0f, fe.pose.position[1] - rest_y);
            const float strength = std::clamp(1.0f - above / 2.5f, 0.0f, 1.0f) * (1.0f - fe.pose.shrink);
            if (strength <= 0.02f) continue;
            const float centre[3] = {fe.pose.position[0], fragment.floor_y + 0.03f, fe.pose.position[2]};
            const GoreShapeDims dims = gore_shape_dims(fragment.shape);
            const float radius = fragment.radius * std::max(dims.width, dims.length) * 1.25f * (1.0f + 0.25f * above) * (1.0f - fe.pose.shrink);
            static constexpr float black[3] = {0.0f, 0.0f, 0.0f};
            constexpr unsigned segments = 8;
            float ring[segments][3];
            for (unsigned i = 0; i < segments; ++i) {
                ring[i][0] = centre[0] + fan8.cs[i][0] * radius; ring[i][1] = centre[1]; ring[i][2] = centre[2] + fan8.cs[i][1] * radius;
            }
            pool_count += emit_fan(pools + pool_count, centre, ring, fan8.uv, segments, black, 0.55f * strength, GoreMaterial::kGlow,
                                   0.0f, 1.0f, false);
        }
        if (pools && remains) for (const GoreDrop& drop : f.gore.drops) {
            const float landed = time - drop.born - drop.flight;
            if (landed < 0.0f || drop.fall) continue;
            const auto p = gore_drop_at(drop, drop.flight);
            if (!visible(p.data())) continue;
            const float spread = gore_spread(landed, 0.12f);
            const float speed = std::hypot(drop.velocity[0], drop.velocity[2]);
            const float ux = speed > 1e-3f ? drop.velocity[0] / speed : 1.0f;
            const float uz = speed > 1e-3f ? drop.velocity[2] / speed : 0.0f;
            // Faster drops leave longer, narrower splats that lead in their direction of travel.
            const float stretch = 1.0f + std::clamp(speed * 0.16f, 0.0f, 1.85f);
            const float r = drop.radius * spread * 1.15f;
            float drop_col[3] = {drop.colour[0], drop.colour[1], drop.colour[2]};
            const bool liquid_drop = drop.material == GoreMaterial::kFlesh || drop.material == GoreMaterial::kIchor ||
                                     drop.material == GoreMaterial::kAcid;
            float drop_sheen = 0.0f, drop_rim = 1.0f;
            if (liquid_drop) {
                const float dry = gore_dryness(landed);
                if (drop.material == GoreMaterial::kFlesh) {
                    drop_col[0] *= 0.78f; drop_col[1] *= 0.55f; drop_col[2] *= 0.55f;
                }
                const float keep[3] = {0.42f, 0.55f, 0.55f}, brown[3] = {0.045f, 0.022f, 0.018f};
                for (int k = 0; k < 3; ++k) {
                    const float dried = drop.material == GoreMaterial::kFlesh ? drop_col[k] * keep[k] + brown[k] : drop_col[k] * 0.62f;
                    drop_col[k] += (dried - drop_col[k]) * dry;
                }
                drop_sheen = 0.16f * (1.0f - dry);
                drop_rim = 0.90f - 0.20f * dry;
            }
            uint32_t seed = drop.seed ? drop.seed : 1u;
            float ring[7][3] = {};
            for (unsigned i = 0; i < 6; ++i) {
                const float jitter = 0.76f + random_wobble(seed) * 0.44f;
                const float along = (hexagon[i][0] * stretch + 0.38f * (stretch - 1.0f)) * r * jitter;
                const float side = hexagon[i][1] * r * jitter / std::sqrt(stretch);
                ring[i][0] = p[0] + ux * along - uz * side;
                ring[i][1] = p[1] + 0.002f;
                ring[i][2] = p[2] + uz * along + ux * side;
            }
            pool_count += emit_fan(pools + pool_count, p.data(), ring, reinterpret_cast<const float(*)[2]>(hex_uv.data()), 6,
                                   drop_col, 0.88f, drop.material, drop_sheen, drop_rim, liquid_drop);
        }
        if (pool_count) {
            bind_vb(1);
            DrawState ds = particle_state(0, 0);
            ds.zwrite = false;
            DrawCB cb{};
            cb.flags = F_SCREEN | F_AFFINE;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on)) {
                cmd->DrawInstanced(pool_count, 1, first, 0);
            }
        }

        // Flying blood / slime teardrops + continuous whipping 3D arterial blood ribbons.
        uint32_t flying_first = 0;
        const uint32_t flying_budget = static_cast<uint32_t>(f.gore.drops.size() * 6u + f.gore.ribbons.size() * 48u);
        Vertex* flying = (remains || death_spectacle) && flying_budget ? dyn(flying_budget, flying_first) : nullptr;
        uint32_t flying_count = 0;
        const float step = std::max(f.state.dt, 1.0f / 120.0f);
        if (flying) for (const GoreRibbon& rib : f.gore.ribbons) {
            const float age = time - rib.born;
            if (age <= 0.0f || age >= rib.flight + rib.duration) continue;
            const float t_head = std::min(age, rib.flight);
            const float t_tail = std::max(0.0f, age - rib.duration);
            if (t_head - t_tail < 0.012f) continue;
            constexpr unsigned N = 9;
            float sx[N], sy[N], soow[N], psx[N], psy[N];
            const float g = rib.gravity > 0.0f ? rib.gravity : 20.0f;
            const float wave_ph = static_cast<float>(rib.seed & 255u) * 0.02454f;
            bool ok = true;
            for (unsigned i = 0; i < N; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(N - 1);
                const float ti = t_tail + (t_head - t_tail) * u;
                const float pti = std::max(0.0f, ti - step);
                const float wobble = std::sin(u * 9.0f + wave_ph) * rib.width * 0.45f * (1.0f - u);
                const float wpos[3] = {
                    rib.origin[0] + rib.velocity[0] * ti + wobble,
                    std::max(rib.floor_y, rib.origin[1] + rib.velocity[1] * ti - 0.5f * g * ti * ti),
                    rib.origin[2] + rib.velocity[2] * ti - wobble
                };
                const float pwpos[3] = {
                    rib.origin[0] + rib.velocity[0] * pti + wobble,
                    std::max(rib.floor_y, rib.origin[1] + rib.velocity[1] * pti - 0.5f * g * pti * pti),
                    rib.origin[2] + rib.velocity[2] * pti - wobble
                };
                float now_v[3], old_v[3];
                mat_xform(v.view_matrix, wpos, now_v);
                mat_xform(pv.view_matrix, pwpos, old_v);
                if (now_v[2] < near_z || old_v[2] < near_z) { ok = false; break; }
                soow[i] = 1.0f / now_v[2];
                const float poow = 1.0f / old_v[2];
                sx[i] = now_v[0] * soow[i] * xs + cx; sy[i] = now_v[1] * soow[i] * ys + cy;
                psx[i] = old_v[0] * poow * pxs + pcx; psy[i] = old_v[1] * poow * pys + pcy;
            }
            if (!ok) continue;
            const float fade = age > rib.flight ? std::clamp(1.0f - (age - rib.flight) / std::max(0.01f, rib.duration), 0.0f, 1.0f) : 1.0f;
            float lx[N], ly[N], rx[N], ry[N], plx[N], ply[N], prx[N], pry[N], al[N];
            for (unsigned i = 0; i < N; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(N - 1);
                const unsigned a = i > 0 ? i - 1 : 0, b = i + 1 < N ? i + 1 : N - 1;
                float tx = sx[b] - sx[a], ty = sy[b] - sy[a];
                const float tl = std::hypot(tx, ty);
                if (tl > 1e-3f) { tx /= tl; ty /= tl; } else { tx = 1.0f; ty = 0.0f; }
                const float taper = std::sin(u * pi) * (0.35f + 0.65f * u);
                const float hw = std::max(0.45f, rib.width * taper * soow[i] * xs);
                const float nx = -ty * hw, ny = tx * hw;
                lx[i] = sx[i] + nx; ly[i] = sy[i] + ny;
                rx[i] = sx[i] - nx; ry[i] = sy[i] - ny;
                plx[i] = psx[i] + nx; ply[i] = psy[i] + ny;
                prx[i] = psx[i] - nx; pry[i] = psy[i] - ny;
                al[i] = (0.18f + 0.78f * std::sin(u * pi)) * fade;
            }
            const bool flesh_rib = rib.material == GoreMaterial::kFlesh;
            const float head_col[3] = {
                std::min(1.0f, rib.colour[0] * (flesh_rib ? 0.96f : 1.08f)),
                std::min(1.0f, rib.colour[1] * (flesh_rib ? 0.42f : 0.90f)),
                std::min(1.0f, rib.colour[2] * (flesh_rib ? 0.42f : 0.90f))
            };
            const float body_col[3] = {
                rib.colour[0] * (flesh_rib ? 0.72f : 0.85f),
                rib.colour[1] * (flesh_rib ? 0.32f : 0.65f),
                rib.colour[2] * (flesh_rib ? 0.32f : 0.65f)
            };
            for (unsigned i = 0; i + 1 < N; ++i) {
                const float* col0 = i >= N - 3 ? head_col : body_col;
                const float* col1 = i + 1 >= N - 3 ? head_col : body_col;
                const float u0 = static_cast<float>(i) / static_cast<float>(N - 1);
                const float u1 = static_cast<float>(i + 1) / static_cast<float>(N - 1);
                Vertex* q = flying + flying_count;
                screen_vertex(q[0], lx[i],   ly[i],   soow[i],   0, 0, plx[i],   ply[i],   col0, al[i]);
                screen_vertex(q[1], rx[i],   ry[i],   soow[i],   0, 0, prx[i],   pry[i],   col0, al[i]);
                screen_vertex(q[2], lx[i+1], ly[i+1], soow[i+1], 0, 0, plx[i+1], ply[i+1], col1, al[i+1]);
                screen_vertex(q[3], rx[i],   ry[i],   soow[i],   0, 0, prx[i],   pry[i],   col0, al[i]);
                screen_vertex(q[4], rx[i+1], ry[i+1], soow[i+1], 0, 0, prx[i+1], pry[i+1], col1, al[i+1]);
                screen_vertex(q[5], lx[i+1], ly[i+1], soow[i+1], 0, 0, plx[i+1], ply[i+1], col1, al[i+1]);
                gore_pool_uv(rib.material, 0.25f, 0.2f + 0.6f * u0, q[0].uv);
                gore_pool_uv(rib.material, 0.75f, 0.2f + 0.6f * u0, q[1].uv);
                gore_pool_uv(rib.material, 0.25f, 0.2f + 0.6f * u1, q[2].uv);
                gore_pool_uv(rib.material, 0.75f, 0.2f + 0.6f * u0, q[3].uv);
                gore_pool_uv(rib.material, 0.75f, 0.2f + 0.6f * u1, q[4].uv);
                gore_pool_uv(rib.material, 0.25f, 0.2f + 0.6f * u1, q[5].uv);
                flying_count += 6;
            }
        }
        if (flying) for (const GoreDrop& drop : f.gore.drops) {
            const float age = time - drop.born;
            if (age < 0.0f || age >= drop.flight) continue;
            const auto p = gore_drop_at(drop, age);
            if (!visible(p.data())) continue;
            const auto pp = gore_drop_at(drop, std::max(0.0f, age - step));
            const auto tail = gore_drop_at(drop, std::max(0.0f, age - 0.035f));
            float now[3], old[3], back[3];
            mat_xform(v.view_matrix, p.data(), now); mat_xform(pv.view_matrix, pp.data(), old);
            mat_xform(v.view_matrix, tail.data(), back);
            if (now[2] < near_z || old[2] < near_z || back[2] < near_z) continue;
            const float oow = 1.0f / now[2], poow = 1.0f / old[2];
            const float sx = now[0] * oow * xs + cx, sy = now[1] * oow * ys + cy;
            const float psx = old[0] * poow * pxs + pcx, psy = old[1] * poow * pys + pcy;
            const float tx = back[0] / back[2] * xs + cx, ty = back[1] / back[2] * ys + cy;
            const float r = std::max(0.45f, drop.radius * oow * xs);
            const float pr = drop.radius * poow * pxs / std::max(r, 1e-3f);
            float dx = sx - tx, dy = sy - ty;
            float len = std::hypot(dx, dy);
            if (len < 1e-3f) { dx = 0.0f; dy = -1.0f; len = 0.0f; } else { dx /= len; dy /= len; }
            len = std::clamp(len, r * 1.15f, r * 8.5f);
            const float nx = -dy * r * 0.85f, ny = dx * r * 0.85f;
            const float offsets[6][2] = {
                {dx * r * 0.92f, dy * r * 0.92f}, {nx, ny}, {-nx, -ny},
                {nx, ny}, {-dx * len, -dy * len}, {-nx, -ny}};
            const float alpha[6] = {0.96f, 0.88f, 0.88f, 0.88f, 0.24f, 0.88f};
            constexpr float tex[6][2] = {{0.5f, 0.1f}, {0.9f, 0.5f}, {0.1f, 0.5f},
                                         {0.9f, 0.5f}, {0.5f, 0.9f}, {0.1f, 0.5f}};
            const float bright[3] = {std::min(1.0f, drop.colour[0] * 1.28f + 0.04f),
                                     std::min(1.0f, drop.colour[1] * 1.15f),
                                     std::min(1.0f, drop.colour[2] * 1.15f)};
            for (unsigned k = 0; k < 6; ++k) {
                Vertex& vertex = flying[flying_count++];
                screen_vertex(vertex, sx + offsets[k][0], sy + offsets[k][1], oow, 0, 0,
                              psx + offsets[k][0] * pr, psy + offsets[k][1] * pr, k == 0 ? bright : drop.colour, alpha[k]);
                gore_texture_uv(drop.material, tex[k][0], tex[k][1], vertex.uv);
            }
            ++stats.gore_drops;
        }
        if (flying_count) {
            bind_vb(1);
            DrawState ds = particle_state(0, 0x800000u);
            ds.zwrite = false;
            DrawCB cb{};
            cb.flags = F_SCREEN | F_AFFINE | F_PARTICLE;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on)) {
                cmd->DrawInstanced(flying_count, 1, flying_first, 0);
                if (out.particle_mask) mask_draws.push_back({flying_first, flying_count, ds, cb, gore_tex});
            }
        }

        // Chunks are solid, depth-tested and persistent. Screen-size LOD: close/large chunks (>= 4.2 px) use
        // 12-vertex organic icosahedrons (20 faces); smaller/distant chunks use fast 6-vertex octahedrons (8 faces).
        static constexpr uint8_t shard_indices[] = {
            0,11,5,  0,5,1,  0,1,7,  0,7,10,  0,10,11,
            1,5,9,   5,11,4, 11,10,2, 10,7,6,  7,1,8,
            3,9,4,   3,4,2,  3,2,6,   3,6,8,   3,8,9,
            4,9,5,   2,4,11, 6,2,10,  8,6,7,   9,8,1
        };
        static constexpr uint8_t oct_indices[] = {
            0, 2, 3, 0, 3, 4, 0, 4, 5, 0, 5, 2,
            1, 3, 2, 1, 4, 3, 1, 5, 4, 1, 2, 5
        };
        static constexpr float kPhi = 0.8506508f, kInv = 0.5257311f;
        static constexpr float shard[12][3] = {
            {-kInv,  kPhi,  0.0f}, { kInv,  kPhi,  0.0f}, {-kInv, -kPhi,  0.0f}, { kInv, -kPhi,  0.0f},
            { 0.0f, -kInv,  kPhi}, { 0.0f,  kInv,  kPhi}, { 0.0f, -kInv, -kPhi}, { 0.0f,  kInv, -kPhi},
            { kPhi,  0.0f, -kInv}, { kPhi,  0.0f,  kInv}, {-kPhi,  0.0f, -kInv}, {-kPhi,  0.0f,  kInv}
        };
        static constexpr float oct_verts[6][3] = {
            {-.18f,.12f,-1.f}, {.22f,-.08f,1.f}, {-1.f,0.f,-.12f},
            {-.10f,1.f,.06f}, {1.f,.15f,.18f}, {.08f,-1.f,-.04f}
        };
        uint32_t frag_budget = 0, frags_hi = 0, frags_lo = 0;
        for (const FragEval& fe : visible_frags) {
            const bool hi = fe.px_r >= 4.2f;
            frag_budget += hi ? static_cast<uint32_t>(std::size(shard_indices)) : static_cast<uint32_t>(std::size(oct_indices));
            if (hi) ++frags_hi; else ++frags_lo;
        }
        uint32_t fragment_first = 0;
        Vertex* fragments = frag_budget ? dyn(frag_budget, fragment_first) : nullptr;
        uint32_t fragment_count = 0;
        if (fragments) for (const FragEval& fe : visible_frags) {
            const GoreFragment& fragment = f.gore.fragments[fe.idx];
            const float age = fe.age;
            const GoreFragmentPath& path = fe.path;
            const GoreFragmentPose& pose = fe.pose;
            const bool hi_lod = fe.px_r >= 4.2f;
            const unsigned nverts = hi_lod ? 12u : 6u;
            const uint8_t* indices = hi_lod ? shard_indices : oct_indices;
            const unsigned nfaces = hi_lod ? 20u : 8u;
            const auto* base_v = hi_lod ? shard : oct_verts;
            // a resting chunk can still be settling its splat or dissolving: sample the previous pose then too
            const bool still = pose.resting && pose.shrink <= 0.0f && age - path.contact > 0.4f;
            const GoreFragmentPose prev = still ? pose : gore_fragment_pose(fragment, path, std::max(0.0f, age - step));
            float m[9], pm[9];
            gore_rotation_matrix(pose.rotation, m);
            if (pose.resting) std::memcpy(pm, m, sizeof m); else gore_rotation_matrix(prev.rotation, pm);
            const GoreShapeDims dims = gore_shape_dims(fragment.shape);
            float corners[12][3], previous[12][3];
            uint32_t corner_seed = fragment.seed ? fragment.seed : 1u;
            for (unsigned i = 0; i < nverts; ++i) {
                const float jitter = 0.70f + random_wobble(corner_seed) * 0.48f;
                const float radius = fragment.radius * jitter;
                float local[3] = {base_v[i][0] * radius * dims.width, base_v[i][1] * radius * dims.height,
                                  base_v[i][2] * radius * dims.length};
                if (hi_lod) {
                    if (fragment.shape == 1) {
                        const float znorm = shard[i][2] / kPhi;
                        local[1] += (1.0f - znorm * znorm) * radius * 0.42f;
                        if (std::fabs(znorm) > 0.7f) { local[0] *= 1.35f; local[1] *= 1.25f; }
                    } else if (fragment.shape == 3) {
                        if (i & 1u) local[2] *= 1.25f;
                    } else if (fragment.shape == 4) {
                        for (int a = 0; a < 3; ++a) local[a] = shard[i][a] * fragment.radius * (0.85f + 0.18f * (jitter - 0.70f)) *
                                                                (a == 0 ? dims.width : a == 1 ? dims.height : dims.length);
                    } else if (fragment.shape == 6) {
                        if ((i % 3u) == 0u) { local[0] *= 1.18f; local[1] *= 1.14f; }
                    }
                }
                for (int axis = 0; axis < 3; ++axis) {
                    const float size = 1.0f - pose.shrink, psize = 1.0f - prev.shrink;
                    const float flat = axis == 1 ? 1.0f - pose.flatten : 1.0f, pflat = axis == 1 ? 1.0f - prev.flatten : 1.0f;
                    const float lift = axis == 1 ? pose.rise - fragment.radius * dims.height * 0.82f * pose.flatten : 0.0f;
                    const float plift = axis == 1 ? prev.rise - fragment.radius * dims.height * 0.82f * prev.flatten : 0.0f;
                    corners[i][axis] = pose.position[axis] + lift + size * flat * (m[axis * 3] * local[0] +
                                       m[axis * 3 + 1] * local[1] + m[axis * 3 + 2] * local[2]);
                    previous[i][axis] = prev.position[axis] + plift + psize * pflat * (pm[axis * 3] * local[0] +
                                        pm[axis * 3 + 1] * local[1] + pm[axis * 3 + 2] * local[2]);
                }
            }
            const bool wet = fragment.material == GoreMaterial::kFlesh || fragment.material == GoreMaterial::kIchor ||
                             fragment.material == GoreMaterial::kAcid || fragment.material == GoreMaterial::kEctoplasm ||
                             fragment.material == GoreMaterial::kIce;
            bool complete = true;
            const uint32_t fragment_start = fragment_count;
            for (unsigned face = 0; face < nfaces && complete; ++face) {
                const float* a = corners[indices[face * 3]];
                const float* b = corners[indices[face * 3 + 1]];
                const float* c = corners[indices[face * 3 + 2]];
                float n[3] = {(b[1]-a[1])*(c[2]-a[2]) - (b[2]-a[2])*(c[1]-a[1]),
                              (b[2]-a[2])*(c[0]-a[0]) - (b[0]-a[0])*(c[2]-a[2]),
                              (b[0]-a[0])*(c[1]-a[1]) - (b[1]-a[1])*(c[0]-a[0])};
                const float out_dir = (a[0]+b[0]+c[0]-3*pose.position[0])*n[0] +
                                      (a[1]+b[1]+c[1]-3*pose.position[1])*n[1] +
                                      (a[2]+b[2]+c[2]-3*pose.position[2])*n[2];
                const float length = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
                const float sign = (out_dir < 0.0f ? -1.0f : 1.0f) / std::max(length, 1e-12f);
                const float lambert = std::max(0.0f, (n[0]*key_light[0] + n[1]*key_light[1] + n[2]*key_light[2]) * sign);
                const float variation = 0.88f + static_cast<float>((face * 11u + fragment.seed) % 17u) / 17.0f * 0.20f;
                const float shade = (0.34f + 0.68f * lambert) * variation;
                const bool drying = wet && fragment.material != GoreMaterial::kIce && fragment.material != GoreMaterial::kEctoplasm;
                const float dry = drying ? gore_dryness(age) : 0.0f;
                const float spec = wet ? (0.22f - 0.17f * dry) * std::pow(lambert, 16.0f) : 0.0f;
                float colour[3];
                for (int k = 0; k < 3; ++k) colour[k] = std::min(1.0f, fragment.colour[k] * shade * (1.0f - 0.22f * dry) + spec);
                if (fragment.element == 1 && age < 3.0f) {
                    const float heat = (1.0f - age / 3.0f) * (1.0f - age / 3.0f);
                    const float flicker = 0.78f + 0.22f * std::sin(time * 15.0f + static_cast<float>(fragment.seed & 255u));
                    const float ember[3] = {1.0f, 0.44f, 0.08f};
                    for (int k = 0; k < 3; ++k) colour[k] = std::min(1.0f, colour[k] + ember[k] * heat * flicker * (0.65f + 0.45f * (1.0f - lambert)));
                } else if (fragment.element == 2 && age < 1.4f) {
                    const uint32_t tick = static_cast<uint32_t>(time * 32.0f) * 2654435761u ^ fragment.seed * 40503u ^ face * 97u;
                    if (((tick >> 13) & 7u) < 3u) {
                        const float arc[3] = {0.65f, 0.80f, 1.0f};
                        for (int k = 0; k < 3; ++k) colour[k] = std::min(1.0f, colour[k] + arc[k] * (1.0f - age / 1.4f));
                    }
                }
                for (unsigned corner = 0; corner < 3; ++corner) {
                    const uint8_t index = indices[face * 3 + corner];
                    if (!project(corners[index], previous[index], fragments[fragment_count], colour, 1.0f)) {
                        complete = false;
                        break;
                    }
                    gore_texture_uv(fragment.material, corner == 0 ? 0.5f : (corner == 1 ? 0.f : 1.f),
                                    corner == 0 ? 0.f : 1.f, fragments[fragment_count].uv);
                    ++fragment_count;
                }
            }
            if (!complete) fragment_count = fragment_start;
            ++stats.gore_fragments;
        }
        if (fragment_count) {
            bind_vb(1);
            DrawState ds = particle_state(0, 0);
            ds.zwrite = true;
            DrawCB cb{};
            cb.flags = F_SCREEN | F_AFFINE;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on))
                cmd->DrawInstanced(fragment_count, 1, fragment_first, 0);
        }
        if (gore_perf) {
            static uint32_t perf_n = 0;
            if ((++perf_n % 30u) == 0u && (pool_count || flying_count || fragment_count)) {
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - gore_t0).count();
                std::fprintf(stderr, "GORE PERF: %lld us | pools %zu | drops %zu | ribbons %zu | frags %u/%u (hi/lo) | verts %u\n",
                             static_cast<long long>(us), f.gore.pools.size(), f.gore.drops.size(), f.gore.ribbons.size(),
                             frags_hi, frags_lo, pool_count + flying_count + fragment_count);
            }
        }

        uint32_t burst_first = 0;
        const bool dense_volley = f.gore.combat.size() > 16 || adaptive_scale_ < .75f;
        const unsigned ring_segments = dense_volley ? 8 : 16;
        size_t burst_vertices = (f.gore.bursts.size() + f.gore.impacts.size()) * 96 + (f.gore.bursts.size() + f.gore.impacts.size()) * 32;
        if (opt.enhancements & kProjectileFeedback) for (const auto& cue : f.gore.combat) {
            switch (cue.cue) {
            case CombatCue::Ring: case CombatCue::WeaponPulse: burst_vertices += ring_segments * 6; break;
            case CombatCue::Shot: burst_vertices += 15; break;
            case CombatCue::Chips: burst_vertices += 9; break;
            case CombatCue::SpellImpact: burst_vertices += dense_volley ? 12 : 24; break;
            }
        }
        constexpr unsigned kSummonSparks = 20;
        if (summoning) burst_vertices += f.gore.summons.size() * (24 * 3 + kSummonSparks * 3);
        Vertex* bursts = burst_vertices ? dyn(static_cast<uint32_t>(burst_vertices), burst_first) : nullptr;
        uint32_t burst_count = 0;
        // Hit puff (kGoreHitPuff): a soft puff of the body's material thrown out of the far side of the body along the
        // blow, stretched along its screen direction, with four smaller lobes ahead of it in a cone. Unlit.
        auto draw_hit_puff = [&](const GoreBurst& burst) {
            const float life = burst.life > 0.0f ? burst.life : kGoreHitPuffLife;   // death puffs and mists last longer
            const float age = time - burst.born;
            if (age < 0.0f || age >= life) return;
            const float step = std::max(f.state.dt, 1.0f / 120.0f);
            auto centre = [&](float a, float reach, float rise, float out[3]) {
                const float p = std::clamp(a / life, 0.0f, 1.0f);
                const float ease = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
                for (unsigned k = 0; k < 3; ++k) out[k] = burst.origin[k] + burst.dir[k] * burst.radius * reach * ease;
                out[1] += burst.radius * rise * p + burst.rise * (1.0f - (1.0f - p) * (1.0f - p));   // smoke and vapour climb
            };
            float base[3]; centre(age, 0.9f, 0.18f, base);
            if (!visible(base)) return;
            float tip[3] = {base[0] + burst.dir[0], base[1], base[2] + burst.dir[2]};
            float bn[3], tn[3];
            mat_xform(v.view_matrix, base, bn); mat_xform(v.view_matrix, tip, tn);
            if (bn[2] < near_z || tn[2] < near_z) return;
            float sdx = tn[0] / tn[2] - bn[0] / bn[2], sdy = tn[1] / tn[2] - bn[1] / bn[2];
            const float slen = std::hypot(sdx * xs, sdy * ys);
            const bool aimed = slen > 1e-4f && (burst.dir[0] != 0.0f || burst.dir[2] != 0.0f);
            if (aimed) { sdx = sdx * xs / slen; sdy = sdy * ys / slen; } else { sdx = 1.0f; sdy = 0.0f; }
            const float progress = age / life;
            const float fade = (1.0f - progress) * std::sqrt(1.0f - progress);
            auto blob = [&](float reach, float rise, float lateral, float size, float stretch, float alpha, unsigned segments) {
                float now_w[3], old_w[3];
                centre(age, reach, rise, now_w); centre(std::max(0.0f, age - step), reach, rise, old_w);
                // lateral spread perpendicular to the blow, in the floor plane
                const float lx = -burst.dir[2] * lateral * burst.radius, lz = burst.dir[0] * lateral * burst.radius;
                const float ep = 1.0f - (1.0f - progress) * (1.0f - progress);
                now_w[0] += lx * ep; now_w[2] += lz * ep;
                old_w[0] += lx * ep; old_w[2] += lz * ep;
                float now[3], old[3];
                mat_xform(v.view_matrix, now_w, now); mat_xform(pv.view_matrix, old_w, old);
                if (now[2] < near_z || old[2] < near_z) return;
                const float oow = 1.0f / now[2], poow = 1.0f / old[2];
                const float x = now[0] * oow * xs + cx, y = now[1] * oow * ys + cy;
                const float px = old[0] * poow * pxs + pcx, py = old[1] * poow * pys + pcy;
                const float grow = 0.35f + 0.80f * (1.0f - (1.0f - progress) * (1.0f - progress));
                const float r = std::max(0.6f, burst.radius * size * grow * oow * xs);
                const float pr = burst.radius * size * grow * poow * pxs / r;
                const float along = aimed ? r * (stretch - 0.35f * progress * (stretch - 1.0f)) : r, across = r;
                for (unsigned i = 0; i < segments; ++i) {
                    const float a = i * 2.0f * pi / segments, b = (i + 1) * 2.0f * pi / segments;
                    const float ox = std::cos(a) * along, oy = std::sin(a) * across;
                    const float qx = std::cos(b) * along, qy = std::sin(b) * across;
                    const float ax = ox * sdx - oy * sdy, ay = ox * sdy + oy * sdx;
                    const float bx = qx * sdx - qy * sdy, by = qx * sdy + qy * sdx;
                    screen_vertex(bursts[burst_count++], x, y, oow, 0.5f, 0.5f, px, py, burst.colour, alpha);
                    screen_vertex(bursts[burst_count++], x + ax, y + ay, oow, 1.0f, 1.0f, px + ax * pr, py + ay * pr, burst.colour, 0.0f);
                    screen_vertex(bursts[burst_count++], x + bx, y + by, oow, 0.0f, 1.0f, px + bx * pr, py + by * pr, burst.colour, 0.0f);
                    const unsigned v0 = burst_count - 3;
                    gore_texture_uv(burst.material, 0.5f, 0.5f, bursts[v0].uv);
                    gore_texture_uv(burst.material, 0.5f + std::cos(a) * 0.48f, 0.5f + std::sin(a) * 0.48f, bursts[v0 + 1].uv);
                    gore_texture_uv(burst.material, 0.5f + std::cos(b) * 0.48f, 0.5f + std::sin(b) * 0.48f, bursts[v0 + 2].uv);
                }
            };
            blob(0.9f, 0.18f, 0.0f, 0.62f, 1.7f, 0.78f * fade, 16);
            if (aimed) {
                // lobes: faster and smaller, fanned across the blow (fixed per burst, so they do not flicker)
                const uint32_t seed = static_cast<uint32_t>(burst.born * 977.0f) ^ static_cast<uint32_t>(burst.origin[0] * 131.0f);
                for (unsigned j = 0; j < 4; ++j) {
                    const float jitter = static_cast<float>((seed >> (j * 7)) & 127u) / 127.0f;
                    const float lateral = (static_cast<float>(j) - 1.5f) * 0.32f + (jitter - 0.5f) * 0.18f;
                    blob(1.5f + 0.7f * jitter, 0.10f + 0.25f * jitter, lateral, 0.26f + 0.10f * jitter, 1.4f, 0.62f * fade * fade, 6);
                }
            }
        };
        auto draw_burst = [&](const GoreBurst& burst) {
            // No soft clouds at all (user, 2026-11-29, 4th report: "white overblown mist clouds ... TOTALLY REMOVE"):
            // hit/death puffs, spray mist, dust and the round blasts were additive blobs with host glow, so their lobes
            // stacked and bloomed into white clouds over kills and spawn holes. Only the small spiky hit flash stays.
            if (burst.kind != 6) return;
            if (burst.kind == kGoreHitPuff || (burst.kind == kGoreMistBurst && (burst.dir[0] != 0.0f || burst.dir[2] != 0.0f))) {
                draw_hit_puff(burst);            // directed: thrown along the blow
                return;
            }
            // no white death flash on kills (user, 2026-11-27); blasts, mist and hit flashes remain
            if (burst.kind == 7) return;
            const float age = std::max(0.0f, time - burst.born);
            const bool mist = burst.kind == kGoreMistBurst;
            const float lifetime = burst.kind == 6 ? 0.24f : mist ? 0.60f : 0.72f;
            if (time < burst.born || age >= lifetime || !visible(burst.origin)) return;
            float now[3], old[3];
            mat_xform(v.view_matrix, burst.origin, now); mat_xform(pv.view_matrix, burst.origin, old);
            if (now[2] < near_z || old[2] < near_z) return;
            const float oow = 1.0f / now[2], poow = 1.0f / old[2];
            const float x = now[0] * oow * xs + cx, y = now[1] * oow * ys + cy;
            const float px = old[0] * poow * pxs + pcx, py = old[1] * poow * pys + pcy;
            const float progress = age / lifetime;
            const float grow0 = mist ? 0.40f : 0.28f, grow1 = mist ? 0.85f : 1.25f;
            const float radius = burst.radius * (grow0 + progress * grow1) * oow * xs;
            const float old_radius = std::max(0.1f, radius / (grow0 + progress * grow1) * (grow0 + std::max(0.0f, progress - 0.08f) * grow1));
            const float alpha = mist ? 0.62f * (1.0f - progress) * std::sqrt(1.0f - progress)
                                     : (1.0f - progress) * (1.0f - progress);
            const unsigned rays = burst.kind == 7 ? 32 : burst.kind == 6 ? 12 : mist ? 18 : 20;
            const bool spiky = burst.kind == 6 || burst.kind == 7;
            for (unsigned i = 0; i < rays; ++i) {
                const float a = i * 2.0f * pi / rays;
                const float b = (i + (spiky ? 0.30f : 1.0f)) * 2.0f * pi / rays;
                screen_vertex(bursts[burst_count++], x, y, oow, 0.5f, 0.5f, px, py, burst.colour, alpha);
                screen_vertex(bursts[burst_count++], x + std::cos(a) * radius, y + std::sin(a) * radius,
                              oow, 1.0f, 1.0f, px + std::cos(a) * old_radius, py + std::sin(a) * old_radius, burst.colour, alpha * 0.5f);
                screen_vertex(bursts[burst_count++], x + std::cos(b) * radius, y + std::sin(b) * radius,
                              oow, 0.0f, 1.0f, px + std::cos(b) * old_radius, py + std::sin(b) * old_radius, burst.colour, 0.0f);
                const unsigned base = burst_count - 3;
                const auto material = spiky ? GoreMaterial::kGlow : burst.material;
                gore_texture_uv(material, 0.5f, 0.5f, bursts[base].uv);
                gore_texture_uv(material, 0.5f + std::cos(a) * 0.48f,
                                0.5f + std::sin(a) * 0.48f, bursts[base + 1].uv);
                gore_texture_uv(material, 0.5f + std::cos(b) * 0.48f,
                                0.5f + std::sin(b) * 0.48f, bursts[base + 2].uv);
            }
        };
        if (bursts) {
            if (remains || death_spectacle) for (const auto& burst : f.gore.bursts) draw_burst(burst);
            for (const auto& burst : f.gore.impacts) draw_burst(burst);
            if (opt.enhancements & kProjectileFeedback) for (const CombatAccent& cue : f.gore.combat) {
                const float* p = cue.position;
                if (!visible(p)) continue;
                const float* colour = cue.colour.data();
                if (cue.cue == CombatCue::Ring || cue.cue == CombatCue::WeaponPulse) {
                    const bool potion = cue.cue == CombatCue::Ring;
                    const float t = std::clamp(cue.age / (potion ? .36f : .32f), 0.f, 1.f);
                    const float radius = potion ? (.18f + .82f * t) * cue.scale : 1.15f - .85f * t;
                    static const auto circle = [] {
                        std::array<std::array<float, 2>, 16> points{};
                        for (unsigned j = 0; j < points.size(); ++j) {
                            const float angle = j * (2.f * pi / 16.f);
                            points[j] = {std::cos(angle), std::sin(angle)};
                        }
                        return points;
                    }();
                    for (unsigned j = 0; j < ring_segments; ++j) {
                        float corners[4][3];
                        for (unsigned k = 0; k < 4; ++k) {
                            const auto& axis = circle[((j + k / 2) * (16 / ring_segments)) % 16];
                            const float r = radius * ((k & 1) ? 1.f : .84f);
                            corners[k][0] = p[0] + axis[0] * r;
                            corners[k][1] = p[1] + .08f;
                            corners[k][2] = p[2] + axis[1] * r;
                        }
                        for (unsigned side = 0; side < 2; ++side) {
                            if (terrain_triangle(bursts + burst_count, corners[side], corners[side+1], corners[side+2],
                                colour, .8f * (1.f-t), GoreMaterial::kGlow, .5f,.45f,.54f,.56f,.46f,.56f))
                                burst_count += 3;
                        }
                    }
                    continue;
                }
                Vertex head;
                if (!project(p, p, head, colour, 1.f)) continue;
                const float unit = std::clamp(xs * head.pos[2], 1.f, 24.f);
                auto streak = [&](float dx, float dy, float tx, float ty, float width, float opacity) {
                    const float len = std::hypot(tx, ty);
                    if (!(len > .01f)) return;
                    const float nx = -ty / len * width, ny = tx / len * width;
                    const float offsets[3][2] = {{dx+nx,dy+ny},{dx-nx,dy-ny},{dx+tx,dy+ty}};
                    for (unsigned k = 0; k < 3; ++k) {
                        auto& vert = bursts[burst_count++];
                        vert = head;
                        vert.pos[0] += offsets[k][0]; vert.pos[1] += offsets[k][1];
                        vert.uv2[0] += offsets[k][0]; vert.uv2[1] += offsets[k][1];
                        vert.shade *= k == 2 ? opacity * .18f : opacity;
                        gore_texture_uv(GoreMaterial::kGlow, .5f, .5f, vert.uv);
                    }
                };
                if (cue.cue == CombatCue::Shot) {
                    const float launch = std::max(0.f, 1.f - cue.age / .085f);
                    float tail[3];
                    for (unsigned k = 0; k < 3; ++k)
                        tail[k] = p[k] - cue.velocity[k] * (.023f + .024f * launch);
                    Vertex back;
                    if (project(tail, tail, back, colour, 1.f))
                        streak(0, 0, back.pos[0]-head.pos[0], back.pos[1]-head.pos[1],
                               (.09f + .13f * launch) * unit * cue.scale, .75f);
                    if (launch > 0) {
                        float release[3];
                        for (unsigned k = 0; k < 3; ++k)
                            release[k] = p[k] - cue.velocity[k] * cue.age;
                        Vertex muzzle;
                        if (project(release, release, muzzle, colour, 1.f)) for (unsigned j = 0; j < 4; ++j) {
                            const float a = j * pi * .5f;
                            streak(muzzle.pos[0]-head.pos[0], muzzle.pos[1]-head.pos[1],
                                   std::cos(a)*unit*.65f, std::sin(a)*unit*.65f, unit*.10f, launch);
                        }
                    }
                } else {
                    const bool chips = cue.cue == CombatCue::Chips;
                    const unsigned rays = chips ? 3 : dense_volley ? 4 : 8;
                    const float t = cue.age / .16f;
                    for (unsigned j = 0; j < rays; ++j) {
                        const float a = chips ? -2.55f + .98f*j : j*2.f*pi/rays;
                        const float dx = std::cos(a)*unit, dy = std::sin(a)*unit;
                        streak(dx*t, dy*t + (chips ? unit*t*t*.6f : 0.f), dx*.45f, dy*.45f,
                               unit*(chips ? .11f : .16f), 1.f-t);
                    }
                }
            }
            if (summoning) draw_summoning(f, bursts, burst_count, burst_vertices, project, visible, xs, kSummonSparks);
        }
        if (burst_count) {
            bind_vb(1);
            DrawState ds = particle_state(0, 0x800000u);
            ds.blend_src = 1; ds.blend_dst = 4;  // source alpha plus the existing scene
            ds.depth_test = true; ds.zwrite = false;
            DrawCB cb{};
            cb.flags = F_SCREEN | F_HOST_GLOW;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on)) {
                cmd->DrawInstanced(burst_count, 1, burst_first, 0);
                if (out.particle_mask) mask_draws.push_back({burst_first, burst_count, ds, cb, gore_tex});
            }
        }
    }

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
        scissor_cur = r;
        cmd->RSSetScissorRects(1, &r);
    }
    D3D12_RECT scissor_cur{0, 0, 0, 0};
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
        const auto cpu0 = std::chrono::steady_clock::now();
        // record into the context that is not in flight; it was last used two frames ago, so its
        // fence has normally passed and nothing waits
        ctx_index ^= 1;
        fx = &ctx[ctx_index];
        if (fx->submitted && fence->GetCompletedValue() < fx->fence) { wait_value(fx->fence); ++waits_total; }
        read_gpu_time(*fx);
        if (ctx[ctx_index ^ 1].submitted && fence->GetCompletedValue() >= ctx[ctx_index ^ 1].fence) read_gpu_time(ctx[ctx_index ^ 1]);
        retire(fx->pending_uploads);
        sky_begin_frame();
        character_begin_frame(ram);
        rt_frame = rt && (rt_level > 0 || rt_gi_level > 0 || rt_pt_level > 0);
        n_targets = rt_frame ? 5 : 2;
        rt_applied = false; rt_traced = false;
        if (rt_frame) {
            ++rt_frame_no;
            world_emitted = world_built = 0;
            rt_keys.clear();
            rt->begin_frame(ctx_index, queue.get());
            rt->set_character_composite(character_level > 0);    // character shading: the composite with skin / armour weights (scene_character.inl)
            const bool ext = opt.rt_external_denoiser || gdl::rt::ray_reconstruction_requested();
            if (ext != rt_ext) rt->reset_history();       // the own denoiser restarts from this frame's samples
            rt_ext = ext;
        }
        check(fx->alloc->Reset(), "allocator Reset");
        check(cmd->Reset(fx->alloc.get(), nullptr), "list Reset");
        reset_graphics_bindings();
        draw_count = 0; vb_dyn_used = 0; bound_vb = -1; refraction_copy_at = ~0u; soft_depth_dirty = true;
        displaced_budget = opt.geometry_detail >= 3 ? 160 : 48;
        pn_budget = opt.geometry_detail >= 3 ? 160 : 0;
        mask_draws.clear();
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
        install_adopted();
        if (adopting > 200 && std::getenv("GDL_SCENE_PREP_SPLIT"))
            std::fprintf(stderr, "SCENE ADOPT: install_adopted %zu textures took %.2f ms\n", adopting, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - adopt_t0).count());
        const ViewState& v = f.view;
        const ViewState& pv = prev ? prev->view : f.view;
        const FrameState& st = f.state;
        fluid_frame_begin(ram, f, v, sky_realm_of(ram, f));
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
        } else if ((opt.environment_lighting || water_on || water_level) && !opt.exact565) {
            // environment lighting needs world "up" for its hemisphere (the shader reads world_y.xyz only)
            float rows[3][4];
            rows_from(v.cam_matrix, rows);
            std::copy_n(rows[0], 4, fc.world_x);
            std::copy_n(rows[1], 4, fc.world_y);
            std::copy_n(rows[2], 4, fc.world_z);
        }
        gore_stains.begin(f.gore.epoch, opt.gore_level != 0, f.state.game_time);
        const int wx_realm = sky_realm_of(ram, f);
        const int wx_level_idx = static_cast<int>(ram.u32(0x8021CBE8u) & 255u);
        const bool wx_play = relight::lit_as_play(st.game_state);
        cur_weather = wx_play ? weather::profile_for(wx_realm, wx_level_idx, weather_level) : weather::Profile{};
        character_update_wear(ram, f);
        static const bool wx_lt_test = std::getenv("GDL_SCENE_WEATHER_LIGHTNING_TEST") != nullptr;
        cur_lightning = wx_play && weather_level > 0
            ? (wx_lt_test ? std::max(cur_weather.lightning, 0.85f) : weather::lightning_pulse(st.game_time, cur_weather.lightning))
            : 0.0f;
        weather::publish_live(cur_weather.kind, cur_weather.intensity, cur_lightning);
        death_fx.update(ram, f, f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame + 1u), !opt.exact565 && opt.three_d);
        teleport_fx.update(f, f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame + 1u), !opt.exact565 && opt.three_d);
        fx_begin_frame(ram, f, v);
        gather_summon_targets(f, v, effects);
        ssp_scan(ram, f, v, fc);                                // living slime spawners (scene_slime_spawner.inl)
        const bool has_hits = (effects & kDamageReactions) &&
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
            if (cur_weather.wetness_boost > 0.0f) {
                fc.weather[0][1] = std::min(1.0f, fc.weather[0][1] + cur_weather.wetness_boost);
                fc.weather[0][2] = std::min(1.0f, fc.weather[0][2] + cur_weather.wetness_boost * 0.72f);
            }
            if (cur_weather.snow_drift > 0.0f)
                fc.weather[1][1] = std::min(1.0f, fc.weather[1][1] + cur_weather.snow_drift * 0.25f);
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
            if (relight_.on() && play && relight_.forward_lights && !rt_frame) {
                gdl::rt::Params lights;
                lights.level = 2;      // budget 8 = relight::kForwardLights
                gather_dynamic_lights(ram, f, v, lights);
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
            info->window[0] = static_cast<uint32_t>(std::floor(wx0 * kx + 0.5f)); info->window[2] = static_cast<uint32_t>(std::floor(wx1 * kx + 0.5f));
            info->window[1] = static_cast<uint32_t>(std::floor((384.0f - wy1) * ky + 0.5f)); info->window[3] = static_cast<uint32_t>(std::floor((384.0f - wy0) * ky + 0.5f));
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
        std::memcpy(fx->cb_frame_p, &fc, sizeof fc);

        // ---- pass setup
        ID3D12DescriptorHeap* heaps[] = {srv_heap.get()};
        cmd->SetDescriptorHeaps(1, heaps);
        ripple_srv_active = kSrvWhite;
        if (ripples && wx_play) {
            RippleFrame rf{};
            const uint32_t lvl_id = ram.u32(0x8021CBE8u);
            const float dt = prev ? std::clamp(st.game_time - prev->state.game_time, 0.0f, 0.05f) : (1.0f / 60.0f);
            rf.reset = (lvl_id != ripple_last_level) || (ripple_last_time >= 0.0f && (st.game_time < ripple_last_time - 0.5f || st.game_time - ripple_last_time > 1.5f));
            ripple_last_level = lvl_id; ripple_last_time = st.game_time;
            rf.dt = dt; rf.time = st.game_time; rf.rain_rate = cur_weather.rain_ripples;
            // Focus on live players' centroid (or camera target)
            float fx_sum = 0.0f, fz_sum = 0.0f; unsigned fn = 0;
            auto add_stamp = [&](float x, float z, float rad, float wave, float trail, float wake) {
                if (rf.stamp_count >= 32u) return;
                rf.stamps[rf.stamp_count++] = RippleStamp{x, z, rad, wave, trail, wake, 0.0f, 0.0f};
            };
            for (unsigned p = 0; p < 4; ++p) {
                const uint32_t pl = 0x8021E3F0u + p * 0x964u;
                if (!ram.ok(pl, 0xCCu) || ram.u32(pl + 0xC8u) != 1) continue;
                const float px = ram.f32(pl + 0x34u), pz = ram.f32(pl + 0x3Cu);
                if (!std::isfinite(px) || !std::isfinite(pz)) continue;
                fx_sum += px; fz_sum += pz; ++fn;
                add_stamp(px, pz, 1.35f, 0.85f, 0.95f, 0.72f);
                // On cold/first frame, seed 3 trailing boot steps behind hero's facing so snow/sand/mud tracks & wakes read naturally right away
                if (rf.reset) {
                    const float ang = ram.f32(pl + 0x44u);
                    const float bx = -std::sin(ang), bz = -std::cos(ang);
                    if (std::isfinite(bx) && std::isfinite(bz)) {
                        for (int s = 1; s <= 3; ++s) {
                            const float side = (s & 1) ? 0.28f : -0.28f;
                            add_stamp(px + bx * (s * 1.15f) - bz * side, pz + bz * (s * 1.15f) + bx * side,
                                      0.85f, 0.40f / s, 0.85f - 0.14f * s, 0.35f / s);
                        }
                    }
                }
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
            ripples->execute(cmd.get(), ctx_index, rf);
            ripples->fill_frame(fc.ripple_grid, true);
            ripple_srv_active = ripples->current_srv();
            std::memcpy(fx->cb_frame_p, &fc, sizeof fc);
        }
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->EndQuery(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        pass_n[ctx_index] = 0;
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
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        if (sky) { sky_prepare(ram, f, prev, v, jx, jy); sky_background(v, vp, targets, dsv); }   // sky option: where the level draws nothing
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
            if (!opt.exact565) scan_broken_wood_barrels(ram, st.game_time);
            if (props_on) {
                props.scan_items(ram, st.game_time);
                props_time = st.game_time;
                for (const SceneObject& o : f.objects)              // icon meshes: bounds and carrier per item (scene_props.h)
                    if (props.has_item(o)) if (const Mesh* g = geo.get(ram, o)) props.gather(o, *g);
                if (PropLibrary::log_level() >= 2) for (const SceneObject& o : f.objects) if (const Mesh* g = geo.get(ram, o)) props.note(o, *g);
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
                    const Mesh* g = geo.get(ram, o);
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
                    const Mesh* g = geo.get(ram, o);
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
                    const Mesh* g = geo.get(ram, o);
                    if (!g || g->tris.empty()) return false;
                    const uint64_t sig = (static_cast<uint64_t>(g->tris.size()) << 32) ^ (static_cast<uint64_t>(g->tris.front().tex) * 0x9E3779B1u) ^ g->tris.back().tex;
                    const auto hit = soft_obj_cache.find(g);
                    if (hit != soft_obj_cache.end() && hit->second.first == sig) return hit->second.second;
                    size_t soft = 0, textured = 0;
                    bool known = true;
                    for (const MeshTri& t : g->tris) {
                        if (t.tex == kNoTexture) continue;
                        ++textured;
                        const Tex tx = texture(ram, t.tex);
                        known = known && tx.valid;
                        if (tx.valid && tx.partial_share > 0.5f) ++soft;
                    }
                    const bool r = soft > 0 && soft * 2 >= textured;
                    if (!known) return r;                 // a texture still loading: decided again next frame
                    if (soft_obj_cache.size() > 8192) soft_obj_cache.clear();
                    soft_obj_cache[g] = {sig, r};
                    return r;
                };
                for (uint16_t oi : f.draw_order) {
                    const SceneObject& o = f.objects[oi];
                    if (!o.deferred || (o.transparency == 0 && !(o.flags & 0x40800000u) && !o.in_alpha_subtree && !mask_card(o) && !glow_obj(o) && !soft_obj(o)) ||
                        (props_on && props.carries(o.node))) rt_order.push_back(oi);   // the draw a 3D pickup model replaces: opaque (scene_props.h)
                    else rt_rest.push_back(oi);
                    if (props_on && props.keeps(o.node)) rt_rest.push_back(oi);   // kPropKeep: the replaced draw itself, at its own place
                }
                rt_split = rt_order.size();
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
            if (!rt_frame && props_on && props.any_carrier()) {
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
                if (!water_pending.empty() && next_sprite != sprites.end() && next_sprite->first >= minimum_key) flush_water(targets, dsv, fog_on);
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
                    const Tex& tex = texture(ram, b.tex);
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
                    state.depth_test = !(sprite.flags & 0x40);
                    state.zwrite = !(sprite.flags & 0x80);
                    DrawCB cb{};
                    cb.flags = F_SCREEN | F_AFFINE;
                    if (opt.exact565) copy_destination();
                    bind_vb(1);
                    if (!submit(state, cb, &tex, nullptr, false, false)) return;
                    cmd->DrawInstanced(6, 1, first, 0);
                    // translucent or depth-less billboards (glows, flames) go into the reactive mask like particles do:
                    // they own no depth, and their pixels mix with what is behind them
                    if (out.particle_mask && (!state.zwrite || opacity < 250.0f)) mask_draws.push_back({first, 6, state, cb, tex});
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
                draw_gore(f, v, pv, xs, ys, cx, cy, pxs, pys, pcx, pcy, fog_on, out);
                no_motion = motion_was;
            };
            const bool hub_hide_on = opt.three_d && !opt.exact565 && realm_hub::hub_state(f.state.game_state) &&
                                     (realm_hub::env_gate() > 0 || (realm_hub::env_gate() < 0 && (opt.enhancements & kRealmAtmosphere)));
            hub_built_ = hub_sky_early_ = hub_ring_seen_ = false;
            hub_key_fx_.clear();
            for (size_t k = 0; k < order->size(); ++k) {
                const uint16_t oi = (*order)[k];
                const bool rt_only = oi >= f.objects.size();      // a world object of the ray-traced scene: records only, never drawn
                const SceneObject& o_src = rt_only ? rt_extra_objs[oi - f.objects.size()] : f.objects[oi];
                if (rt_frame && !rt_applied && k == rt_split) rt_apply(ram, f, prev, vp, v, targets, dsv, jx, jy);
                if (!fx_decals_done && (rt_frame ? k >= rt_split : o_src.deferred)) { fx_decals_done = true; flush_water(targets, dsv, fog_on); flush_water(targets, dsv, fog_on, false, true); fx_decals(f, v, jx, jy, targets, dsv); spfx_stage(gdl::spfx::kStageAfterOpaque, targets, dsv); }
                if (sky && !sky_done && (rt_frame ? (rt_applied && k >= rt_split) : o_src.deferred)) sky_aerial_apply(v, vp, targets, dsv);
                if (fx_decals_done && !gore_done && (!sky || sky_done)) gore_pass();
                if (o_src.deferred && !rt_only && (rt_frame ? k >= rt_split : k >= prop_split || prop_split == f.draw_order.size())) draw_sprites(o_src.sort_key);
                if (!rt_only) ++stats.objects;
                if (!rt_only && hub_hide_on && realm_hub::hub_hidden_object(o_src.obj_id)) continue;   // GDL_HUB_HIDE diagnostic (the hub's rune wheel draws by default)
                if (!rt_only && o_src.deferred) if (const Mesh* gs = geo.get(ram, o_src); gs && sky_skips_object(o_src, *gs)) continue;   // the Sky Dominion's arcade cloud bowl seen from a raised camera (scene_sky.inl, GDL_SCENE_SKY_BOWL)
                const uint64_t misses0 = geo.misses;
                const auto g0 = misses0 ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
                const Mesh* g = geo.get(ram, o_src);
                if (g && o_src.limb_piece) { g = limb_mesh(*g, o_src.lodrec, o_src.limb_piece, o_src.limb_mat); if (!g) continue; }
                if (g && !rt_only && pfx_hides(o_src, *g)) continue;   // an effect pickup's arcade effect: drawn by pfx_draw instead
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
                const GpuMesh& gm = gpu_mesh(ram, *g);
                // keyframe morph: the creature's body blended towards the neighbouring key of its flipbook (scene_interp.h)
                const int32_t draw_vbase = rt_only || prop || ooze || prop_fx > 0.0f || o_src.limb_piece ? static_cast<int32_t>(gm.vbase)
                                                                                                          : morph_vertices(ram, o_src, gm);
                const int draw_vb = draw_vbase != static_cast<int32_t>(gm.vbase) ? 1 : 0;
                DrawState ds = object_state(o, *g, o.model_view[11], st.shade);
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
                        realm_hub_pass(ram, f, v, pv, xs, ys, cx, cy, pxs, pys, pcx, pcy, targets, dsv, 1u << realm_hub::kSkyAlpha);
                        hub_sky_early_ = true;
                    }
                }
                const bool rt_inst = rt_frame && !rt_applied && ds.zwrite && !(summon && summon->form) && !backdrop;   // opaque: casts and receives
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
                                impact_rgb |= uint32_t(found->colour[k] * 255.0f) << (k * 8);
                            const float left = 1.0f - (st.game_time - found->born) / kHitFlashLife;   // snappy: bright, then quickly gone
                            // special_fx: the flash follows the weight of the attacker's move (hit_reaction.h, plan 4F)
                                            impact_strength = static_cast<uint32_t>(std::min(255.0f, left * left * 255.0f * (spfx.on ? hit_attack_scale(f, *found) : 1.0f)));
                            break;
                        }
                        if (!ram.ok(node, 0x1Cu)) break;   // same guard as the gore walk below: node words may be stale
                        node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
                    }
                }
                std::array<SurfaceStain, 8> stains{};
                // Surface stains go on the level and its props only (2026-12-05). On characters the bead pattern of every
                // nearby kill stacked up: heroes ended up mottled all over and a crowd of enemies (and their dismembered
                // pieces, kept as non-body surfaces with no fade) turned near black under dark fluids such as zombie blood.
                // Characters show blood through the hit spray, drops and pools instead.
                if (opt.gore_level && ds.zwrite && !rt_only && !o.limb_piece && o.node < 0xC0000000u) {
                    bool body = false;
                    uint32_t node = o.node;
                    for (unsigned depth = 0; node && depth < 24; ++depth) {
                        if (std::find(f.gore.actor_nodes.begin(), f.gore.actor_nodes.end(), node) != f.gore.actor_nodes.end()) {
                            body = true; break;
                        }
                        if (!ram.ok(node, 0x1Cu)) break;
                        node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
                    }
                    if (!body) stains = gore_stains.sample(o, f.gore, st.game_time, false);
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
                object_cb.tint[0] = object_cb.tint[1] = object_cb.tint[2] = 1.0f; object_cb.tint[3] = static_cast<float>(o.bright);
                const bool death_flash = is_enemy_death_flash(ram, o);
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
                    // node texture override (+0x28 / +0x2C): replaces the texture whose index equals the
                    // selector, or every texture when the selector is below -1
                    uint32_t tid = b.tex;
                    if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 || (o.tex_sel >= 0 && (tid & 0xFFFF) == static_cast<uint16_t>(o.tex_sel))))
                        tid = o.tex_override;
                    Tex frame_texture = tid != kNoTexture ? texture(ram, tid) : Tex{};
                    bool preserve_outline = false;
                    if (tid != b.tex) {
                        const Tex authored = texture(ram, b.tex);
                        if (death_flash && authored.valid && authored.cutout) {
                            // The weapon/attachment silhouette lives in this texture's alpha.
                            tid = b.tex;
                            frame_texture = authored;
                            preserve_outline = true;
                        } else if (!death_flash && authored.valid && authored.cutout && !(frame_texture.valid && frame_texture.cutout)) {
                            // Hit flash (FlashApplyToNode, every texture of the body and its attachments): a solid flash
                            // texture over a card whose shape is its alpha (spark/glow cards, cut-out attachments) drew
                            // the whole quad as a pale square at every arrow hit. Such a card keeps its own texture; the
                            // body still flashes, and the impact tint (rtpad) still reaches the card.
                            tid = b.tex;
                            frame_texture = authored;
                        }
                    }
                    const Tex* t0 = tid != kNoTexture ? &frame_texture : nullptr;
                    const std::pair<TextureFinish, bool> fin_tid = finish_for(ram, tid);   // one lookup per batch (tid is final here)
                    const bool authored_lightmap = b.lightmap >= 0 && static_cast<size_t>(b.lightmap) < g->lightmaps.size();
                    const Tex* t1 = (opt.lightmaps && authored_lightmap) ? &lightmap(ram, g->lightmaps[b.lightmap]) : nullptr;
                    DrawCB cb = object_cb;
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
                    Tex mask_texture;
                    if (b.tex2 != kNoTexture && !(t1 && t1->valid) && t0 && t0->valid) {
                        mask_texture = texture(ram, b.tex2);
                        if (mask_texture.valid) {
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
                                                                                 : named_glass(ram, tid);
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
                    const bool beacon_card = !opt.exact565 && named_beacon(ram, tid);
                    bool glow_card = false;
                    if (beacon_card || (!opt.exact565 && t0 && t0->valid && !t0->opaque && material.cls != MaterialClass::kEmissiveEffect &&
                        material.cls != MaterialClass::kSmoke && fin_tid.second &&
                        fin_tid.first != TextureFinish::Vapour &&      // light shafts (LIGHTRAY) keep the soft-shaft path
                        fx_kind_of(ram, tid) == 0)) {      // fire, lava and spell art keep their measured look (GPU flames stand in)
                        material = material_profile_for(SurfaceMaterial{MaterialClass::kEmissiveEffect}, opt.material_model != 0);
                        material.emission = std::clamp(static_cast<float>(o.bright) / 255.0f + 0.5f, 0.5f, 2.0f);
                        glow_card = true;
                        if (beacon_card) { cb.uvs[0] = 2.0f / 256.0f; cb.uvs[1] = 1.0f / 256.0f; }
                    }
                    if (water_level && !ds.zwrite && t0 && t0->valid && (fluid_hash::is_water(t0->content_hash) || fluid_named_water(ram, tid)) &&
                        material.cls != MaterialClass::kWater && material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke)
                        material = material_profile_for(SurfaceMaterial{MaterialClass::kWater}, opt.material_model != 0);   // known water texture the colour rule missed (green swamp)
                    float map_rt_emission = 0.0f;
                    // [matcheck] a pack entry that the colour rule called water / glass, drawn opaque, is a blue / grey wall, not a
                    // liquid: its near-mirror roughness map made brick and carpet glossy. Named liquids and panes (frozen pools) keep it.
                    const bool pack_liquid_on_opaque = t0 && t0->mat_srv && ds.zwrite &&
                        (t0->mat.cls == static_cast<uint32_t>(MaterialClass::kWater) || t0->mat.cls == static_cast<uint32_t>(MaterialClass::kGlass)) &&
                        fin_tid.first != TextureFinish::Liquid && !named_glass(ram, tid);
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
                            cb.matmap[0] = static_cast<float>(mi.map_mask & 15u);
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
                        frame_texture.srv = frame_texture.delit_srv;
                        ++stats.delit_draws;
                    }
                    bool displace_this = false;
                    if (relief_level && ds.zwrite && t0 && t0->valid && !t0->cutout && !t0->clamp_s && !t0->clamp_t &&
                        material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke &&
                        material.cls != MaterialClass::kWater && material.cls != MaterialClass::kGlass) {
                        float depth = 0.0f;
                        bool authored = false;
                        if (cb.matmap[0] > 0.5f && (static_cast<uint32_t>(cb.matmap[0]) & 4u) && cb.matmap[3] >= 0.008f && relief_profile(t0->mat.profile)) {
                            authored = true;
                            depth = cb.matmap[3] * (relief_level > 1 ? 0.62f : 0.45f);
                        } else if (cb.rtclass == 1u && fin_tid.first == TextureFinish::Stone) {
                            depth = relief_level > 1 ? 0.022f : 0.016f;       // derived height: the stone textures only
                        }
                        if (depth > 0.0f) {
                            cb.relief[0] = relief_level > 1 ? 1.0f : 0.85f;
                            cb.relief[1] = depth;
                            cb.relief[2] = relief_level > 1 ? 28.0f : 12.0f;
                            uint32_t packed = (authored ? 1u : 0u) | ((relief_level > 1 ? 3u : 1u) << 2) | ((relief_level > 1 ? 10u : 4u) << 4);
                            // true displacement: close architecture with an authored height map (the world and its props), not
                            // characters (animated joints would crack): the draw becomes a patch list, and the parallax keeps
                            // the finer half of the relief
                            if (relief_level > 1 && authored && ds.zwrite && displaced_budget > 0) {
                                const float z = o.model_view[2] * b.center[0] + o.model_view[5] * b.center[1] + o.model_view[8] * b.center[2] + o.model_view[11];
                                const float max_z = opt.geometry_detail >= 3 ? 115.0f : 80.0f;
                                if (z > 1.0f && z < max_z && b.triangles >= 2 && b.triangles <= 4000) {
                                    const uint32_t max_f = opt.geometry_detail >= 3 ? 14u : 10u;
                                    packed |= 256u | (max_f << 9) | (opt.geometry_detail >= 3 ? 8192u : 0u);
                                    cb.relief[1] = depth * (opt.geometry_detail >= 3 ? 0.58f : 0.55f);
                                    --displaced_budget;
                                    displace_this = true;
                                }
                            }
                            cb.relief[3] = static_cast<float>(packed);
                            ++stats.relief_draws;
                        }
                    }
                    const Mat34 fluid_world = water_level ? mat_concat(v.cam_matrix, o.model_view) : Mat34{};
                    const uint32_t fluid_k = water_level ? fluid_classify(t0, ds, tid, cb, map_rt_emission, fx_kind_of(ram, tid) == kFxLava, fluid_named_water(ram, tid), fluid_goo_kind(ram, tid),
                                                                    !fluid_steep_water(ram, g, fluid_world, tid, b.tex), g, fluid_world, b.tex) : 0u;     // lava, ice, opaque water: scene_fluids.inl ([art-surfaces] level only)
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
                        wi.liquid = fluid_k != 0u || (cb.rtpad[2] & ((3u << 12) | (7u << 18) | kSlimePoolBit)) != 0u || fluid_named_water(ram, tid) ||
                                    fluid_goo_kind(ram, tid) != 0u || fluid_hash::is_water(t0->content_hash) || fluid_hash::is_lava(t0->content_hash);
                        wi.world = &o.world[0]; wi.node_key = world_node_key(o); wi.mesh = g;
                        wi.luminous = glow_card || fin_tid.second || fx_kind_of(ram, tid) != 0 || material.emission > 0.0f || map_rt_emission > 0.0f;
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
                    if (relight_.shader_on() && relight::keeps_level(cb.rtclass, material_id, material.emission, fx_kind_of(ram, tid) == kFxLava || fluid_named_water(ram, tid) ||
                            fin_tid.first == TextureFinish::Liquid || fin_tid.first == TextureFinish::Vapour, o.radius, relight_.big_radius))
                        cb.rtpad[2] |= relight::kKeepBit;
                    if (t0 && t0->mat_srv && t0->mat.profile < 24) ++stats.fluid_profile[t0->mat.profile];
                    if (!fluid_log_path.empty()) fluid_log(ram, tid, t0, t1, ds, g->mesh_type, material.cls, st, b.count / 3);
                    // water proper: the material pack calls the texture water, or (no pack entry) it is a light-mapped world surface; the
                    // colour rule alone also catches blue magic floors and spirit tails, which keep the arcade composition
                    const bool pack_water = (t0 && t0->mat_srv && t0->mat.cls == static_cast<uint32_t>(MaterialClass::kWater)) ||
                                            (t0 && t0->valid && (fluid_hash::is_water(t0->content_hash) || fluid_named_water(ram, tid)));
                    const bool world_water = g->mesh_type == 7 && t1 && t1->valid && !(t0 && t0->mat_srv);
                    // ocean water (fluid_classify bit 17) the game draws in the alpha-sorted list: collected like translucent water, the run is resolved
                    // before the next other batch, so everything drawn before it in the sorted order lies in the picture and the depth the resolve reads
                    // RT frames resolve the sorted ocean water at the end, after everything: a light card (mesh type 12, node flag 0x80000) the game draws behind
                    // the water in the sorted list must not write the depth the water is tested against (a black half-quad over the lake, hairline along its diagonal)
                    if (rt_frame && ds.zwrite && ds.blend_src == 1 && ds.blend_dst == 5 && g->mesh_type == 12 && (o.flags & 0x80000u) && (!water_pending.empty() || !ocean_pending.empty())) ds.zwrite = false;
                    const bool ocean_batch = fluid_k == 3u && water_on && ((cb.rtpad[2] >> 17) & 1u) != 0u;
                    const bool ocean_sorted = ocean_batch && o_src.deferred;
                    const bool water_batch = ocean_sorted || (water_on && !ds.zwrite && material.cls == MaterialClass::kWater && (pack_water || world_water));
                    if (!water_batch && !water_pending.empty()) flush_water(targets, dsv, fog_on);
                    if (water_batch) {
                        // collected: drawn into the water targets at the end of the run (flush_water)
                        WaterBatch w;
                        w.ds = ds; w.cb = cb;
                        w.cb.flags |= F_WATER;
                        fluid_flow(w.cb, t0, g, fluid_world, b.tex);
                        w.zw = ocean_sorted;
                        if (ocean_sorted) { ++stats.ocean_batches; }
                        w.cb.relief[0] = static_cast<float>(water_level);
                        if (t0 && t0->valid) { w.t0 = *t0; w.has_t0 = true; }
                        if (t1 && t1->valid) { w.t1 = *t1; w.has_t1 = true; }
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
                    if (refraction && draw_count != refraction_copy_at) copy_destination_for_read();
                    if (rt_inst || rt_shadow_obj) {
                        gdl::rt::GeoRecord r;
                        r.vbase = gm.vbase; r.ibase = b.first;
                        r.tex = (t0 && t0->valid) ? t0->srv : 0u; r.lm = (t1 && t1->valid) ? t1->srv : 0u;
                        r.uvs[0] = cb.uvs[0]; r.uvs[1] = cb.uvs[1]; r.lms[0] = cb.uvs[2]; r.lms[1] = cb.uvs[3];
                        std::memcpy(r.uvx, cb.uvx, 16);
                        r.c0[0] = static_cast<float>(o.bright); r.c0[1] = ds.atest_ref >= 0x80 ? 0.5f : 0.25f;
                        r.c0[2] = static_cast<float>(gm.shade); r.c0[3] = static_cast<float>(cb.rtclass);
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
                    if (rt_only) continue;       // a world object of the ray-traced scene: records only
                    const bool two_sided = !opt.exact565 && opaque_world_two_sided(
                        *g, ds, authored_lightmap, t0 && t0->valid && t0->opaque);
                    bool pn_this = false;
                    if (!displace_this && opt.geometry_detail >= 3 && !opt.exact565 && hs_pn && ds_pn && pn_budget > 0 &&
                        !prop && !backdrop && ds.zwrite && !water_batch && !ocean_batch && g->mesh_type != 7 && g->mesh_type != 9 &&
                        !(cb.flags & (F_SCREEN | F_PARTICLE | F_EXACT | F_HOST_GLOW | F_WATER | F_SOFT | F_GLOW_CARD)) &&
                        b.triangles >= 4 && b.triangles <= 4000) {
                        const float z = o.model_view[2] * b.center[0] + o.model_view[5] * b.center[1] + o.model_view[8] * b.center[2] + o.model_view[11];
                        if (z > 0.5f && z < 75.0f) { pn_this = true; --pn_budget; }
                    }
                    tess_mode = (displace_this && hs_disp && ds_disp) ? 1u : (pn_this ? 2u : 0u);
                    // Soft light shaft: translucent, bright, not water or glass (those kept the arcade blend, 20.1): fades against the scene depth
                    const Tex* submit_t0 = t0;
                    Tex soft_t0;
                    if (soft_debug && soft_on && !ds.zwrite && material.cls == MaterialClass::kTransparentSurface && t0 && t0->valid)
                        std::fprintf(stderr, "SOFTDBG node 0x%08X lod 0x%08X type %d shade %u blend %u/%u alpha %.2f avg %.2f %.2f %.2f tris %zu c0 %.2f %.2f %.2f %.2f flags %08X\n", o.flags, o.lod_flags, g->mesh_type, gm.shade,
                                     ds.blend_src, ds.blend_dst, ds.c0[3], t0->avg[0], t0->avg[1], t0->avg[2], gm.batches.size(), ds.c0[0], ds.c0[1], ds.c0[2], ds.c0[3], cb.flags);
                    if (soft_on && !ds.zwrite && !rt_only && material.cls == MaterialClass::kTransparentSurface && t0 && t0->valid &&
                        !(cb.flags & (F_PARTICLE | F_SCREEN)) &&
                        g->mesh_type == 12 && (o.flags & 0x80000u)) {
                        // mesh type 12 with node flag 0x80000: the light-shaft quads (temple: 0x00081880, pre-lit). Other translucent draws
                        // (blob shadows type 2, decals and sprites type 9, faded world pieces type 7, lava glow type 12 without the flag) keep the arcade blend.
                        if (soft_depth_dirty) resolve_soft_depth(targets, dsv);
                        soft_t0 = *t0; soft_t0.mat_srv = kSrvSoftBlock; submit_t0 = &soft_t0;
                        cb.flags |= F_SOFT; cb.matmap[0] = 0.0f;
                        ++stats.soft_draws;
                    }
                    // special_fx L1: emissive lift and soft depth fade of a recognised additive effect draw (spfx_core.inl)
                    Tex spfx_t0;
                    if (spfx.scanned && !rt_only && !(cb.flags & F_SOFT) && submit_t0 &&
                        spfx_batch(o_src.node, static_cast<uint32_t>(&b - gm.batches.data()), 0, ds, cb) && spfx.soft && cb.spfx[1] > 0.0f) {
                        if (soft_depth_dirty) resolve_soft_depth(targets, dsv);
                        spfx_t0 = *submit_t0; spfx_t0.mat_srv = kSrvSoftBlock; submit_t0 = &spfx_t0;
                        cb.flags |= F_SOFT; cb.matmap[0] = 0.0f;
                    }
                    char_map_srv = char_srv;
                    bool soft_glow_no_zwrite = false;
                    if (glow_card) {
                        cb.flags |= F_GLOW_CARD; glow_overlay = true;
                        if (beacon_card) {
                            cb.rtpad[2] |= kBeaconCardBit;
                            cb.particle[0] = f.state.game_time;
                            cb.particle[1] = static_cast<float>(o.node & 0xFFFFu) * (1.0f / 65536.0f);
                        }
                    }
                    else if (!opt.exact565 && opt.gpu_fx > 0 && fx_active() && !fin_tid.second && (fx_kind_of(ram, tid) & 15u) == kFxFuse &&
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
                        if (t0 && t0->valid) { w.t0 = *t0; w.has_t0 = true; }
                        if (t1 && t1->valid) { w.t1 = *t1; w.has_t1 = true; }
                        w.cull = !two_sided;
                        w.zw = true;
                        w.count = b.count; w.first = b.first; w.vbase = static_cast<int32_t>(gm.vbase);
                        if (!mesh_screen_rect(gm, &o.model_view[0], xs, ys, cx, cy, v.near_z > 0 ? v.near_z : 1.0f, w.rect)) std::fill(w.rect, w.rect + 4, 0);
                        ocean_pending.push_back(std::move(w));
                        ++stats.ocean_batches;
                        char_map_srv = 0; tess_mode = 0;
                        continue;
                    }
                    if (fluid_k >= 2u && water_on && water_level >= 2) {
                        // ice and opaque water: also collected for the reflection resolve (flush_water, solid run), drawn into the water targets at the end of the objects
                        WaterBatch w;
                        w.ds = ds; w.cb = cb;
                        w.cb.flags |= F_WATER;
                        w.cb.relief[0] = static_cast<float>(water_level);
                        if (t0 && t0->valid) { w.t0 = *t0; w.has_t0 = true; }
                        if (t1 && t1->valid) { w.t1 = *t1; w.has_t1 = true; }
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
                    solid_draw = solid_ok(card_ds, cb, submit_t0);
                    const bool submitted = submit(card_ds, cb, submit_t0, (cb.flags & F_ALPHA_MASK1) ? &mask_texture : t1, !two_sided, fog_on);
                    glow_overlay = false; cutout_overlay = false;
                    char_map_srv = 0;
                    if (audit_on())
                        audit("B %08X %zu %d %s %s tex%d blend %u/%u z%d atest %u cls %s fl %08X x %.4f y %.4f r %.1f zv %.1f bright %d key %016llx\n", o.node, static_cast<size_t>(&b - gm.batches.data()), g->mesh_type,
                              audit_tex_name(ram, tid), submitted ? "drawn" : "submit_fail", (t0 && t0->valid) ? 1 : 0, ds.blend_src, ds.blend_dst, ds.zwrite ? 1 : 0, ds.atest_ref,
                              material_class_name(material.cls), o.flags, (ac[0] / std::max(ac[2], 1.0f) * xs + cx) / (game_w), (ac[1] / std::max(ac[2], 1.0f) * ys + cy) / 384.0f,
                              o.radius * xs / std::max(ac[2], 1.0f), ac[2], static_cast<int>(o.bright), static_cast<unsigned long long>(t0 ? t0->pack_key : 0));
                    if (!submitted) { tess_mode = 0; break; }
                    const bool draw_patch = tess_mode != 0;
                    tess_mode = 0;
                    if (draw_patch) {
                        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
                        bind_vb(draw_vb);
                        cmd->DrawIndexedInstanced(b.count, 1, b.first, draw_vbase, 0);
                        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                        ++stats.displaced_draws;
                    } else {
                        bind_vb(draw_vb);
                        cmd->DrawIndexedInstanced(b.count, 1, b.first, draw_vbase, 0);
                    }
                    if (refraction) refraction_copy_at = draw_count;
                    stats.triangles += b.count / 3;
                }
                if (rt_inst && rt_recs.size() == gm.batches.size()) {
                    bool ok = rt->has_mesh(g);
                    if (!ok) ok = rt->add_mesh(g, gm.vbase, gm.vertex_count, rt_batches);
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
                    if (!ok) ok = rt->add_mesh(g, gm.vbase, gm.vertex_count, rt_batches);
                    if (ok) {
                        for (auto& r : rt_recs) r.tint[3] = std::max(r.tint[3], 2.0f);
                        float rows[3][4];
                        rows_from(o.model_view, rows);
                        rt->add_instance(g, rows, rt_recs.data(), static_cast<uint32_t>(rt_recs.size()), 8u /* translucent */, true);
                    }
                }
            }
            if (rt_frame && !rt_applied) rt_apply(ram, f, prev, vp, v, targets, dsv, jx, jy);
            flush_water(targets, dsv, fog_on);
            flush_water(targets, dsv, fog_on, false, true);
            flush_water(targets, dsv, fog_on, true);
            if (!fx_decals_done) { fx_decals_done = true; fx_decals(f, v, jx, jy, targets, dsv); spfx_stage(gdl::spfx::kStageAfterOpaque, targets, dsv); }
            if (sky && !sky_done) sky_aerial_apply(v, vp, targets, dsv);
            gore_pass();     // no translucent object this frame: still before the polygon list (trails) and particles

            draw_sprites(-1.0f);

            gpu_mark("objects");
            // ---- polygon list (world-space fans, view matrix only)
            for (const Poly& p : f.polys) {
                if (p.count < 3) continue;
                const Tex& t0 = texture(ram, p.tex);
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
                    vertex.uv[0] = q.uv[0] * big / (256.0f * t0.w);
                    vertex.uv[1] = q.uv[1] * big / (256.0f * t0.h);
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
                    for (const ParticleSystem& q : prev->psys) {
                        const auto [it, inserted] = previous_particles.try_emplace(q.psys);
                        if (inserted) it->second.system = &q;
                    }
                }
                for (const ParticleSystem& ps : f.psys) {
                    if (ps.evaluator == 255 || ps.particle_count == 0) continue;
                    const uint32_t tid = record_tid(ram, ps.texture_record, st.model_count);
                    Tex t0 = texture(ram, tid);
                    t0.clamp_s = t0.clamp_t = true;                 // preset 0x8C2410C8: clamp S and T
                    const float big = static_cast<float>(std::max(t0.w, t0.h));
                    const float us = big / (256.0f * t0.w), vs_ = big / (256.0f * t0.h);
                    PreviousParticleSystem* previous = nullptr;
                    const auto previous_it = previous_particles.find(ps.psys);
                    if (previous_it != previous_particles.end()) previous = &previous_it->second;
                    DrawState ds = particle_state(ps.flags, ps.node_flags);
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
                            if (!previous->indexed) {
                                const ParticleSystem& pps = *previous->system;
                                previous->slots.reserve(pps.particle_count);
                                for (uint32_t j = 0; j < pps.particle_count; ++j) {
                                    const Particle& pq = prev->particles[pps.first_particle + j];
                                    if (pq.age != pq.age) continue;
                                    const auto [it, inserted] = previous->slots.try_emplace(pq.slot);
                                    PreviousParticleSlot& slot = it->second;
                                    const PreviousParticleMatch match{pq.age, &pq};
                                    // Running age minima are exactly the entries that can be the first match;
                                    // they decrease in scan order and are therefore binary-searchable.
                                    if (inserted) slot.first = match;
                                    else {
                                        const float last_age = slot.later.empty() ? slot.first.age : slot.later.back().age;
                                        if (pq.age < last_age) slot.later.push_back(match);
                                    }
                                }
                                previous->indexed = true;
                            }
                            if (q.age == q.age) {
                                const auto slot_it = previous->slots.find(q.slot);
                                if (slot_it != previous->slots.end()) {
                                    const PreviousParticleSlot& slot = slot_it->second;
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
                        if (!ok) break;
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
        if (opt.three_d) pfx_draw(f, v, jx, jy, targets, dsv);
        if (opt.three_d) spfx_stage(gdl::spfx::kStageAfterParticles, targets, dsv);
        gpu_mark("gpu_fx");
        // realm-select hub atmosphere: GDL_SCENE_REALM_HUB_FX=0 off, 1 on; default with the realm-atmosphere enhancement
        if (opt.three_d && !opt.exact565 && realm_hub::hub_state(f.state.game_state) &&
            (realm_hub::env_gate() > 0 || (realm_hub::env_gate() < 0 && (opt.enhancements & kRealmAtmosphere))))
            realm_hub_pass(ram, f, v, pv, xs, ys, cx, cy, pxs, pys, pcx, pcy, targets, dsv, hub_sky_early_ ? ~(1u << realm_hub::kSkyAlpha) : ~0u);
        hub_built_ = hub_sky_early_ = hub_ring_seen_ = false;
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
                copy_destination_for_read();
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
                const D3D12_RECT gsc{0, 0, static_cast<LONG>(opt.width), static_cast<LONG>(opt.height)};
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
            const bool hud_shimmer = turbo_cues != 0;   // turbo ready cues over the gauges and faces after the HUD (spfx_core.inl), also in the 2D layer
            spfx.hud.clear();
            // Panel item icons (the 16 x 16 key / potion / gem-key slots, HUD y 44..60 under the health bar) go last and
            // opaque: in play they were seen faded under the panel art (user 2026-11-28), and nothing in the HUD belongs
            // over them.
            std::vector<uint32_t>& blit_order = blit_order_scratch;   // member scratch: capacity kept across frames
            std::vector<uint32_t>& item_icons = item_icons_scratch;
            blit_order.clear();
            item_icons.clear();
            blit_order.reserve(f.blits.size());
            for (uint32_t i = 0; i < f.blits.size(); ++i) {
                const BlitRecord& b = f.blits[i];
                TextureDesc dd;
                const int ytop_hud = 383 - (b.y < 0 ? -b.y : b.y);
                const bool icon = b.cls == kBlitHud && tsrc && tsrc->describe(ram, b.tex, dd) && dd.width == 16 && dd.height == 16 &&
                                  ytop_hud >= 52 && ytop_hud <= 68 && b.x >= 0 && b.x < 512;
                (icon ? item_icons : blit_order).push_back(i);
            }
            const size_t first_icon = blit_order.size();
            blit_order.insert(blit_order.end(), item_icons.begin(), item_icons.end());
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
            bool stage_title_drawn = false, stage_plate_drawn = false, stage_timer_drawn = false, stage_difficulty_drawn = false;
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
            auto draw_stage_hud = [&](const Tex& art, float x0, float x1, float top, float height) {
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
                const float scale = height / 64.0f;
                for (const char* c = text; *c; ++c) {
                    const int ch = static_cast<unsigned char>(*c);
                    if (ch < ' ' || ch > '~') continue;
                    const float adv = shop_advance[ch - 32];
                    if (ch != ' ') {
                        const float x0 = (x * st.screen_w / 512.0f + anchor_centre) * layer_x;
                        const float x1 = ((x + adv * scale) * st.screen_w / 512.0f + anchor_centre) * layer_x;
                        const float ry = st.screen_h / 384.0f, y0 = top * ry, y1 = (top - height) * ry;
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
                        if (opt.exact565) copy_destination();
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
            const bool gameplay_type = st.game_state == 0x400fu && hud_hd_on();
            const bool select_type = st.game_state == 0x400au && hud_hd_on();
            const bool shop_type = st.game_state == 0x4011u && hud_hd_on();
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
            for (size_t oi = 0; oi < blit_order.size(); ++oi) {
                const BlitRecord& b = f.blits[blit_order[oi]];
                if (message_art && objective_row && b.cls == kBlitHud && b.address == title_paper) {
                    message_drawn = draw_stage_hud(*message_art, 44, 468, 328, 106);
                    if (message_drawn) continue;
                }
                if (b.cls == kBlitText) {
                    const int y = std::abs(static_cast<int>(b.y));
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
                    if (stage_plate && !stage_timer_drawn && y >= 275 && y <= 298 &&
                        (b.colour & 0xFFFFFFu) == 0xFF0000u)
                        stage_timer_drawn = draw_stage_hud(*stage_plate, 206, 306, 106, 43);
                }
                const bool item_icon = oi >= first_icon;
                TextureDesc d;
                if (!tsrc || !tsrc->describe(ram, b.tex, d)) { if (stats.blits_no_desc++ < 8) stats.blit_skip_tex[stats.blits_no_desc - 1] = b.tex; continue; }
                const Tex& arcade_tex = texture(ram, b.tex, false); // UI always uses a separate original-only cache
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
                if (arcade_tex.hd_art && b.cls == kBlitHud) {
                    if (const auto* ov = gdl::scene::find_map_overlay_rect(arcade_tex.hud_key)) {
                        xl = ov->x0 * sx; xr = ov->x1 * sx;
                        ytop = (383.0f - ov->y0) * sy; ybot = (383.0f - ov->y1) * sy;
                        sl = 0.0f; sr = 256.0f * fs;
                        tt = 0.0f; tb = 256.0f * ft;
                    }
                }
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
                        for (unsigned stat = 0; stat < 3; ++stat) {
                            if (b.address != ram.u32(0x8015B4D8u + stat * 16 + player * 4)) continue;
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
                const bool help_paper = &b == help && d.width == 64 && d.height == 32;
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
                const float ku = big / (256.0f * t0.w), kv = big / (256.0f * t0.h);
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
                if (opt.exact565) copy_destination();
                bind_vb(1);
                DrawCB cb{};
                cb.flags = F_SCREEN | F_AFFINE | (layer ? F_NOJIT : 0u) | (point_logo ? F_TEX0_POINT : 0u);
                cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                if (!submit(blit_state(fl, shop ? shop->colour : b.colour, item_icon ? uint8_t(0) : b.alpha), cb, &t0, nullptr, false, false)) break;
                cmd->DrawInstanced(6 * slices, 1, first, 0);
                if (point_logo && info) {
                    const float px = (layer_grid ? opt.layer_width : opt.width) / game_w;
                    const float py = (layer_grid ? opt.layer_height : opt.height) / 384.0f;
                    info->logo_rect[0] = xl * px;
                    info->logo_rect[1] = (384.0f - ytop) * py;
                    info->logo_rect[2] = xr * px;
                    info->logo_rect[3] = (384.0f - ybot) * py;
                }
                ++stats.blits;
                if (hud_shimmer) spfx_hud_note(ram, b, w, xl, xr, ybot, ytop, oow, sl * ku, sr * ku, tt * kv, tb * kv);
            }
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
            if (hud_shimmer) spfx_hud_shimmer(ram, f, layer);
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
            cmd->ClearRenderTargetView(mt, zero, 0, nullptr);
            cmd->RSSetViewports(1, &vp);
            set_scissor(true, v);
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
        fx_resolve_stamps();
        pfx_resolve();
        spfx_resolve();
        sky_end_frame();
        check(cmd->Close(), "Close");
        ID3D12CommandList* lists[] = {cmd.get()};
        queue->ExecuteCommandLists(1, lists);
        ++fence_value;
        check(queue->Signal(fence.get(), fence_value), "Signal");
        fx->fence = fence_value;
        fx->submitted = true;
        stats.pipeline_states = static_cast<uint32_t>(psos.size());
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
            g.normals = rt->rr_normals(); g.normals_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            g.diffuse_albedo = albedo.get(); g.diffuse_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
            g.specular_albedo = rt->rr_specular(); g.specular_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            float rows[3][4];
            rows_from(f.view.view_matrix, rows);
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) g.world_to_view[r * 4 + c] = rows[r][c];
            g.world_to_view[15] = 1.0f;
            g.width = opt.width; g.height = opt.height;
            gdl::rt::publish(g);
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
        stats.rt_volume_ms = vol_timings.volume_ms; stats.rt_contact_ms = vol_timings.contact_ms; stats.rt_volume_apply_ms = vol_timings.apply_ms;
        if (opt.sync) { wait_value(fence_value); read_gpu_time(*fx); fx_read_stamps(); pfx_read(); spfx_read(); }
        if (opt.sync) exposure_read();   // [exposure] development log of the meter (scene_exposure.inl)
        stats.cpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpu0).count();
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
#include "scene_delit.inl"
#include "scene_slime_spawner.inl"
#include "scene_slime.inl"
#include "scene_perf.inl"
#include "scene_fluids.inl"
#include "scene_world_sound.inl"
#include "scene_exposure.inl"

    // ---- ray-traced world geometry (RenderOptions::rt_world; docs/raytracing.md section 11)
    std::unordered_map<uint64_t, uint64_t> world_skip;    // objects that cannot join the scene (no mesh, not opaque): not retried before
    // Room left in the static vertex / index buffers for a mesh that only the ray-traced scene needs.
    bool rt_world_room(const Mesh& g) const {
        const size_t nv = g.vertex_count();
        const bool subdivide = opt.geometry_detail != 0 && !opt.snap;
        const uint64_t vb = (subdivide ? nv + g.tris.size() * 6 : nv) * sizeof(Vertex), ib = g.tris.size() * (subdivide ? 96u : 24u);
        return vb_static_used + vb <= kStaticVb * 6 / 10 && ib_static_used + ib <= kStaticIb * 6 / 10;
    }
    // Before the object loop of a frame whose capture carries the culled objects of the node tree: objects with fresh cached
    // records join the acceleration structure now; the others (new, texture slots changed, scrolling textures, a missing
    // texture) are queued in rt_extra_objs and go through the object loop, which builds their records without drawing them.
    void rt_world_prepass(const SceneFrame& f, const ViewState& v) {
        rt_extra_objs.clear();
        world_emitted = world_built = 0;
        rt_drawn_keys.clear();
        rt_drawn_keys.reserve(f.objects.size());
        for (const SceneObject& o : f.objects) rt_drawn_keys.push_back(world_node_key(o));
        std::sort(rt_drawn_keys.begin(), rt_drawn_keys.end());
        const uint32_t room = gdl::rt::RtLighting::kMaxInstances > f.objects.size() + 600 ?
            gdl::rt::RtLighting::kMaxInstances - static_cast<uint32_t>(f.objects.size()) - 600u : 0u;
        const uint32_t cap = std::min(world_cap, room);
        uint32_t builds = 0;
        // Admission (rt_world_policy.h): the sphere around the camera united with the displayed view volume (widescreen side
        // strips), and an object that was part of the structure last frame is judged against a relaxed region (hysteresis), so
        // nothing is added and dropped every frame while the camera crawls along the boundary. Pass 0 takes the resident
        // objects, pass 1 the new ones: when the instance cap bites it cuts new arrivals, never objects that were already
        // there (a cap that cuts by distance rank would swap the same two objects every frame).
        float key_ld[3];
        rtw::key_light_view(f.state.light_vec, v.view_matrix, &v.cam_matrix[3], key_ld);       // casters toward the key light matter beyond the view volume
        const rtw::Region strict = rtw::make_region(v, opt.aspect, world_radius, 1.0f, key_ld), relaxed = rtw::make_region(v, opt.aspect, world_radius, rtw::kRelaxed, key_ld);
        const size_t n_world = f.rt_world->size();
        rt_world_flags.assign(n_world, 0);
        const uint32_t budget = world_deferred > kWorldColdBacklog ? kWorldColdBudget : kWorldBuildBudget;   // the backlog of the previous frame
        world_hyst_kept = world_dropped_cap = world_deferred = 0;
        for (int pass = 0; pass < 2; ++pass) {
            for (size_t k = 0; k < n_world; ++k) {
                const SceneObject& e = (*f.rt_world)[k];
                if (pass == 1 && (rt_world_flags[k] & 1)) continue;
                if (std::binary_search(rt_drawn_keys.begin(), rt_drawn_keys.end(), world_node_key(e))) { rt_world_flags[k] |= 1; continue; }
                const uint64_t key = world_key(e);
                WorldRes* w = nullptr;
                if (const auto it = world_res.find(key); it != world_res.end()) w = &it->second;
                const bool resident = w && w->used + 1 >= rt_frame_no;      // in the structure last frame (drawn or world-only)
                if (resident != (pass == 0)) continue;
                Mat34 mv = mat_concat(v.view_matrix, e.world);
                if (world_mode == 1) {
                    if (!rtw::admit(strict, relaxed, resident, &mv[9], e.radius)) continue;
                    if (resident && !rtw::relevant(strict, &mv[9], e.radius)) ++world_hyst_kept;
                }
                if (world_emitted + rt_extra_objs.size() >= cap) { ++world_dropped_cap; continue; }
                rt_world_flags[k] |= 1;
                const bool usable = w && w->tex_gen == tex_gen && w->sig == world_sig(e) && rt->has_mesh(w->mesh);
                const bool fresh = usable && !(w->incomplete && rt_frame_no - w->built > 15) && !(w->animated && rt_frame_no - w->built > 8);
                if (fresh || (usable && builds >= budget)) {
                    float rows[3][4];
                    rows_from(mv, rows);
                    rt->add_instance(w->mesh, rows, w->recs.data(), static_cast<uint32_t>(w->recs.size()), w->mask, w->cut);
                    if (rt_churn_on) rt_keys.push_back(e.node);
                    w->used = rt_frame_no; ++world_emitted;
                    continue;
                }
                if (builds >= budget) { ++world_deferred; continue; }
                if (const auto sk = world_skip.find(key); sk != world_skip.end() && sk->second > rt_frame_no) continue;
                world_skip[key] = rt_frame_no + 30;            // cleared when the records are built
                rt_extra_objs.push_back(e);
                rt_extra_objs.back().model_view = mv;
                ++builds;
            }
        }
    }
    // Painted sky backdrop: a mesh that surrounds the camera at a distance (the sky ring of the realm-select hub, object type
    // 12 with 18 panorama panels MOUNT_SKYC01, SKY_SKY02, TOWN_SKY04 ...; the sky domes of outdoor levels such as the castle
    // courtyard, desert ruins and battle trenches match too). Its texels are the light of the sky, not a surface:
    // under ray-traced lighting it was relit as a pre-lit wall (washed-out white columns, one per panel) and, as an instance
    // of the acceleration structure, closed the scene off from the sky. Test: every vertex is far from the eye (nearest at
    // least a quarter of the farthest) and the vertices lie all around it (mean direction short). Rooms and terrain fail the
    // first test (their floor is at the player's feet), distant objects the second.
    static bool backdrop_ring(const Mesh& g, const Mat34& mv, float* ratio_out = nullptr, float* mean_out = nullptr, const GpuMesh* bounds = nullptr) {
        const size_t n = g.vertex_count();
        if (n < 8 || n > 4096 || g.pos.size() < n * 3) return false;
        if (bounds && bounds->bounds_of_source) {
            // Exact early-out: when the bounding sphere of the vertices (centre q, radius r after the transform) has r < 0.6 |q|,
            // every vertex direction is within asin(0.6) of the direction to q, so the mean direction has length >= 0.8 > 0.6
            // and the test below cannot pass (nor can a degenerate vertex change the answer: that returns false as well).
            const float c[3] = {0.5f * (bounds->bmin[0] + bounds->bmax[0]), 0.5f * (bounds->bmin[1] + bounds->bmax[1]), 0.5f * (bounds->bmin[2] + bounds->bmax[2])};
            const float h[3] = {0.5f * (bounds->bmax[0] - bounds->bmin[0]), 0.5f * (bounds->bmax[1] - bounds->bmin[1]), 0.5f * (bounds->bmax[2] - bounds->bmin[2])};
            float q[3];
            mat_xform(mv, c, q);
            float fro = 0.0f;
            for (int k = 0; k < 9; ++k) fro += mv[k] * mv[k];
            const float r = std::sqrt(fro) * std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) * 1.001f;
            const float dq = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
            if (r < 0.59f * dq) return false;
        }
        float dmin = 1e30f, dmax = 0.0f, sx = 0.0f, sy = 0.0f, sz = 0.0f;
        for (size_t k = 0; k < n; ++k) {
            float p[3];
            mat_xform(mv, &g.pos[k * 3], p);
            const float d = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            if (!(d > 1e-6f)) return false;
            dmin = std::min(dmin, d); dmax = std::max(dmax, d);
            sx += p[0] / d; sy += p[1] / d; sz += p[2] / d;
        }
        const float ratio = dmin / dmax, mean = std::sqrt(sx * sx + sy * sy + sz * sz) / static_cast<float>(n);
        if (ratio_out) *ratio_out = ratio;
        if (mean_out) *mean_out = mean;
        return ratio > 0.25f && mean < 0.6f;
    }
    // The records of an object that joined the acceleration structure this frame (drawn or world-only) are kept for later frames.
    void rt_world_remember(const SceneObject& o, const Mesh* g, bool cut, bool rt_only) {
        const uint64_t key = world_key(o);
        WorldRes& w = world_res[key];
        const uint32_t sig = world_sig(o);
        const bool refresh = rt_only || w.recs.empty() || w.mesh != g || w.tex_gen != tex_gen || w.sig != sig ||
                             ((w.incomplete || w.animated) && rt_frame_no - w.built > 8) || rt_frame_no - w.built > 30;
        if (refresh) {
            world_bytes -= std::min<uint64_t>(world_bytes, w.recs.size() * sizeof(gdl::rt::GeoRecord));
            w.mesh = g; w.recs = rt_recs; w.mask = cb_class_mask(rt_recs); w.cut = cut;
            w.incomplete = rt_incomplete; w.animated = rt_animated; w.tex_gen = tex_gen; w.sig = sig; w.built = rt_frame_no;
            world_bytes += w.recs.size() * sizeof(gdl::rt::GeoRecord);
        }
        w.used = rt_frame_no;
        if (rt_only) { ++world_emitted; ++world_built; world_skip.erase(key); }
    }
    // Memory bound of the residency: entries unused for a while go (an object that stays in the tree is refreshed every
    // frame it is near), and the table never holds more than kWorldEntries.
    void rt_world_sweep() {
        if ((rt_frame_no & 63u) != 0) return;
        const uint64_t keep = world_mode == 2 ? 3600 : 1200;              // frames
        const size_t max_entries = world_mode == 2 ? 16384 : 6144;
        for (auto it = world_res.begin(); it != world_res.end();) {
            if (rt_frame_no - it->second.used > keep) { world_bytes -= std::min<uint64_t>(world_bytes, it->second.recs.size() * sizeof(gdl::rt::GeoRecord)); it = world_res.erase(it); }
            else ++it;
        }
        if (world_res.size() > max_entries) {
            std::vector<uint64_t> used;
            used.reserve(world_res.size());
            for (const auto& kv : world_res) used.push_back(kv.second.used);
            std::nth_element(used.begin(), used.begin() + static_cast<std::ptrdiff_t>(used.size() - max_entries), used.end());
            const uint64_t cut = used[used.size() - max_entries];
            for (auto it = world_res.begin(); it != world_res.end();) {
                if (it->second.used < cut) { world_bytes -= std::min<uint64_t>(world_bytes, it->second.recs.size() * sizeof(gdl::rt::GeoRecord)); it = world_res.erase(it); }
                else ++it;
            }
        }
        for (auto it = world_skip.begin(); it != world_skip.end();) it = it->second < rt_frame_no ? world_skip.erase(it) : std::next(it);
    }

    // Ray-traced lighting of the opaque picture drawn so far (runtime/gpu/rt). Restores the main-pass bindings.
    void rt_apply(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const D3D12_VIEWPORT& vp, const ViewState& v,
                  const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, float jx, float jy) {
        rt_applied = true;
        gpu_mark("rt_begin");
        if (rt->instances() == 0) { rt->reset_history(); if (rtvol) rtvol->reset_history(); return; }      // nothing opaque in 3D (2D screens)
        const auto host_apply_t0 = std::chrono::steady_clock::now();      // GDL_SCENE_RT_PROFILE: host time up to the recording
        rt_ghosts_added = 0;
        if (world_mode > 0) rt_world_sweep();
        // With the world residency a capture that carries the node tree (f.rt_world) replaces the remembered casters; a
        // capture without it (drawn objects only) keeps them longer and within the radius of the world setting
        const bool tree = world_mode > 0 && f.rt_world;
        const uint64_t ghost_life = world_mode == 0 ? kGhostFrames : world_mode == 1 ? 1800 : 7200;
        for (auto it = rt_ghosts.begin(); it != rt_ghosts.end();) {
            RtGhost& gh = it->second;
            if (rt_frame_no - gh.last_seen > ghost_life) { it = rt_ghosts.erase(it); continue; }
            bool in_range = true;
            if (world_mode == 1) {
                const float dx = gh.world[9] - v.cam_matrix[9], dy = gh.world[10] - v.cam_matrix[10], dz = gh.world[11] - v.cam_matrix[11];
                in_range = std::sqrt(dx * dx + dy * dy + dz * dz) <= world_radius + 30.0f;
            }
            if (!tree && in_range && gh.last_seen != rt_frame_no && gh.still >= 2 && rt->has_mesh(gh.mesh)) {
                float rows[3][4];
                rows_from(mat_concat(v.view_matrix, gh.world), rows);
                rt->add_instance(gh.mesh, rows, gh.recs.data(), static_cast<uint32_t>(gh.recs.size()), gh.mask, gh.cut);
                if (rt_churn_on) rt_keys.push_back(static_cast<uint32_t>(it->first >> 32));
                ++rt_ghosts_added;
            }
            ++it;
        }
        if (rt_churn_on) {
            std::sort(rt_keys.begin(), rt_keys.end());
            rt_churn_tmp.clear();
            std::set_symmetric_difference(rt_keys.begin(), rt_keys.end(), rt_prev_keys.begin(), rt_prev_keys.end(), std::back_inserter(rt_churn_tmp));
            rt_churn = static_cast<uint32_t>(rt_churn_tmp.size());
            rt_prev_keys.swap(rt_keys);
            rt_keys.clear();
        }
        const FrameState& st = f.state;
        gdl::rt::Params p;
        p.level = rt_level; p.gi_level = rt_gi_level;
        p.pt_level = rt_pt_level; p.pt_adaptive = pt_adaptive;
        p.rt_reflections = std::clamp(opt.rt_reflections, 0, 2);
        if (rt_pt_level > 0) p.gi_level = rt_pt_level;
        for (int k = 0; k < 12; ++k) { p.cam_to_world[k] = v.cam_matrix[k]; p.world_to_view[k] = v.view_matrix[k]; }
        if (opt.adaptive_quality && adaptive_scale_ < 0.5f) {
            p.level = std::min(p.level, 1);
            p.gi_level = std::min(p.gi_level, 1);
            p.rt_reflections = std::min(p.rt_reflections, 1);
        } else if (opt.adaptive_quality && adaptive_scale_ < 0.8f) {
            p.level = std::min(p.level, 2);
            p.gi_level = std::min(p.gi_level, 2);
        }
        p.debug_view = opt.rt_debug; p.external_denoiser = rt_ext;
        relight_.fill_rt(p.relight, relight_values, relight::lit_as_play(st.game_state));   // [expofix] lighting mood, specular of the traced lights (scene_relight.h)
        p.shadow_lights = opt.rt_shadow_lights;
        {
            // Bounce / translucent options: the source resolves them into RenderOptions; the offline tools and a
            // direct construction read the environment once (unset = high / 2 / off).
            static const auto env_i = [](const char* name, int dflt) { const char* v = std::getenv(name); return v && *v ? std::atoi(v) : dflt; };
            static const int env_bq = env_i("GDL_SCENE_BOUNCE_QUALITY", 3);
            static const int env_bd = env_i("GDL_SCENE_BOUNCE_DEPTH", 2);
            static const int env_ts = env_i("GDL_SCENE_TRANSLUCENT_SHADOWS", 0);
            p.bounce_quality = opt.bounce_quality >= 0 ? opt.bounce_quality : env_bq;
            p.bounce_depth = opt.bounce_depth >= 0 ? opt.bounce_depth : env_bd;
            p.translucent_shadows = opt.translucent_shadows >= 0 ? opt.translucent_shadows : env_ts;
            const int env_ao = env_i("GDL_SCENE_RT_ENHANCED_AO", -1);
            p.enhanced_ao_shadows = env_ao >= 0 ? (env_ao != 0) : (rt_level >= gdl::rt::kHigh || rt_pt_level > 0);
            const int env_rgbt = env_i("GDL_SCENE_RGB_TRANSLUCENT_SHADOWS", -1);
            p.rgb_translucent_shadows = p.translucent_shadows > 0 && (env_rgbt >= 0 ? (env_rgbt != 0) : (relight_.mood > 0 || rt_level >= gdl::rt::kHigh || rt_pt_level > 0));
        }
        p.atmosphere = 0.0f;       // the per-pixel scatter of the composite is retired: rt_volume.h does the volume
        p.width = opt.width; p.height = opt.height;
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
        p.window[0] = static_cast<uint32_t>(std::floor(wx0 * kx + 0.5f)); p.window[2] = std::min(opt.width, static_cast<uint32_t>(std::floor(wx1 * kx + 0.5f)));
        p.window[1] = static_cast<uint32_t>(std::floor((384.0f - wy1) * ky + 0.5f)); p.window[3] = std::min(opt.height, static_cast<uint32_t>(std::floor((384.0f - wy0) * ky + 0.5f)));
        p.viewp[0] = v.xscale; p.viewp[1] = v.yscale; p.viewp[2] = v.xcenter + wide_dx; p.viewp[3] = v.ycenter;
        if (prev) {
            const ViewState& pv = prev->view;
            p.viewp_prev[0] = pv.xscale; p.viewp_prev[1] = pv.yscale;
            p.viewp_prev[2] = pv.xcenter + wide_dx; p.viewp_prev[3] = pv.ycenter;
            float c2p[3][4];
            rows_from(mat_concat(pv.view_matrix, v.cam_matrix), c2p);
            std::memcpy(p.cur_to_prev, c2p, sizeof c2p);
        } else {
            std::memcpy(p.viewp_prev, p.viewp, sizeof p.viewp);
            const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            std::memcpy(p.cur_to_prev, id, sizeof id);
        }
        p.screen[0] = game_w; p.screen[1] = 384.0f; p.screen[2] = v.near_z > 0 ? v.near_z : 1.0f;
        p.jitter[0] = jx; p.jitter[1] = jy; p.prev_jitter[0] = rt_prev_jit[0]; p.prev_jitter[1] = rt_prev_jit[1];
        for (int k = 0; k < 3; ++k) p.light_vec[k] = st.light_vec[k];
        p.light_intensity = st.light_intensity;
        for (int k = 0; k < 4; ++k) p.shade[k] = st.shade[k];
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) p.view_rot[r * 3 + c] = v.view_matrix[c * 3 + r];
        for (int k = 0; k < 3; ++k) p.cam_y_world[k] = v.cam_matrix[3 + k];
        float clear[4];
        argb_to_rgba(st.clear_colour, clear);
        for (int k = 0; k < 3; ++k) p.clear_rgb[k] = clear[k];
        if (sky_level) sky_environment(p.clear_rgb, sky_realm_of(ram, f));   // sky option: rays that leave the scene see the measured sky
        if (!rt_radii.empty()) {
            std::nth_element(rt_radii.begin(), rt_radii.begin() + rt_radii.size() / 2, rt_radii.end());
            p.scene_scale = rt_radii[rt_radii.size() / 2];
        }
        { gdl::rt::RtLighting::HostTimer ht(rt.get(), "host_lights"); gather_dynamic_lights(ram, f, v, p); spfx_rt_lights(p);
          // [lights] baked light sources, hero light, living flames: the same list, after the frame's own lights
          if (light_sources.any()) light_sources.apply(ram, f, v, geo, tsrc, p, opt.sync, [&](uint32_t tid, const SceneObject* o) -> int {
              if (finish_for(ram, tid).second) return 1;
              // [lightfix] a lamp glow without a luminous name: additive (as gather_dynamic_lights lights it), compact, bright and warm
              if (!o || o->radius > 6.0f) return 0;
              const Mesh* m = geo.get(ram, *o);
              if (!m || gpu_mesh(ram, *m).shade == 1 || gpu_mesh(ram, *m).shade == 3) return 0;      // never a game-lit actor's glow
              const DrawState ds = object_state(*o, *m, o->model_view[11], f.state.shade);
              const bool additive = (ds.blend_src == 1 && ds.blend_dst == 4) || (ds.blend_src == 4 && ds.blend_dst == 1);
              return light_sources_lamp_glow(additive, o->radius, texture(ram, tid).emitter_rgb) ? 2 : 0; }); }
        p.history_valid = prev != nullptr && rt_prev_frame;
        p.srv_depth = kSrvDepth; p.srv_gbuf = kSrvGbuf; p.srv_albedo = kSrvAlbedo;
        p.srv_motion = kSrvPostMv; p.srv_colour = kSrvDst; p.srv_material = kSrvMaterial;
        stats.pt_lights = rt_pt_level > 0 ? p.light_count : 0;
        if (rt_water) {
            water_frame.relight_on = p.relight.on;
            water_frame.relight[0] = p.relight.curve[0]; water_frame.relight[1] = p.relight.curve[1];
            water_frame.relight[2] = p.relight.curve[2]; water_frame.relight[3] = p.relight.pre_scale;
            water_frame.relight_emit = relight_values.rt_emit;
            uint32_t wl = 0;
            for (uint32_t li = 0; li < p.light_count && wl < 16u; ++li) {
                const auto& l = p.lights[li];
                if (l.direction_kind[3] > 0.5f || !(l.color_intensity[3] > 0.0f) || !(l.position_range[3] > 0.0f)) continue;
                std::memcpy(water_frame.light_pos[wl], l.position_range, 16);
                std::memcpy(water_frame.light_col[wl], l.color_intensity, 16);
                ++wl;
            }
            water_frame.light_count = wl;
        }
        if (rt_level >= gdl::rt::kHigh || rt_pt_level > 0 || p.rt_reflections > 0) copy_destination(p.window);
        if (rt_debug_log)
            std::fprintf(stderr, "rt: light %.3f %.3f %.3f I %.1f shade %.1f %.1f %.1f %.1f scale %.2f instances %u blas %u lights %u window %u %u %u %u camY %.2f %.2f %.2f\n",
                         st.light_vec[0], st.light_vec[1], st.light_vec[2], st.light_intensity, st.shade[0], st.shade[1], st.shade[2], st.shade[3],
                         p.scene_scale, rt->instances(), rt->blas_count(), p.light_count, p.window[0], p.window[1], p.window[2], p.window[3],
                         p.cam_y_world[0], p.cam_y_world[1], p.cam_y_world[2]);
        const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER b[5] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr),
                                       transition(motion.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr),
                                       transition(gbuf.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr),
                                       transition(albedo.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr),
                                       transition(material.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr)};
        cmd->ResourceBarrier(5, b);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        if (gdl::rt::RtLighting::profiling())
            rt->host_ms("host_apply", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - host_apply_t0).count());
        rt->execute(cmd.get(), p);
        gpu_mark("rt_lighting");
        rt_traced = true;
        rt_volume_apply(ram, f, prev, v, p);
        gpu_mark("rt_volume");
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(5, b);
        // the main pass again
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        bound_vb = -1;
    }

    // GPU time of the frame recorded in a context; only when that frame has finished
    void read_gpu_time(FrameCtx& c) {
        if (!c.submitted || fence->GetCompletedValue() < c.fence) return;
        uint64_t* ticks = nullptr;
        UINT64 freq = 0;
        D3D12_RANGE rr{0, pass_log ? 8 * (2 + kPassMarks) : 16};
        if (SUCCEEDED(queue->GetTimestampFrequency(&freq)) && freq && SUCCEEDED(c.query_buf->Map(0, &rr, reinterpret_cast<void**>(&ticks)))) {
            last_gpu_ms = static_cast<double>(ticks[1] - ticks[0]) * 1000.0 / static_cast<double>(freq);
            if (pass_log && c.fence != c.timing_fence) pass_profiler_frame(c, ticks, static_cast<double>(freq));
            c.query_buf->Unmap(0, nullptr);
            const bool new_adaptive_sample = c.fence != c.timing_fence;
            if (new_adaptive_sample) c.timing_fence = c.fence;
            if (opt.adaptive_quality && new_adaptive_sample) {
                const double target = opt.adaptive_quality == 1 ? 8.0 : 11.0;
                const float minimum = opt.adaptive_quality == 1 ? 0.35f : 0.5f;
                if (last_gpu_ms > target * 1.08) adaptive_scale_ = std::max(minimum, adaptive_scale_ - 0.07f);
                else if (last_gpu_ms < target * 0.72) adaptive_scale_ = std::min(1.0f, adaptive_scale_ + 0.025f);
            } else if (!opt.adaptive_quality) {
                adaptive_scale_ = 1.0f;
            }
        }
        stats.gpu_ms = last_gpu_ms;
        stats.quality_scale = adaptive_scale_;
    }
    void read_gpu_time() { for (FrameCtx& c : ctx) if (c.fence == std::max(ctx[0].fence, ctx[1].fence)) { read_gpu_time(c); break; } }
    double last_gpu_ms = 0;
    float adaptive_scale_ = 1.0f;

    // ---- smoke on the arcade grid (SmokeMode::kArcadeRatio)
    D3D12_RECT lo_window(const ViewState& v) const {
        const float x0 = std::max(0.0f, v.clip_xmin), x1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float y0 = win_y0(v), y1 = std::min(384.0f, v.clip_ymax);
        D3D12_RECT r;
        r.left = static_cast<LONG>(std::floor(x0 + 0.5f)); r.right = std::min(static_cast<LONG>(lo_w), static_cast<LONG>(std::floor(x1 + 0.5f)));
        r.top = static_cast<LONG>(std::floor(384.0f - y1 + 0.5f)); r.bottom = static_cast<LONG>(std::floor(384.0f - y0 + 0.5f));
        return r;
    }

    // The scene so far, brought to the arcade grid: colour box-filtered and stored as dithered 5-6-5
    // (lo_colour, with a copy in lo_base), depth at the arcade pixel centres (lo_depth). Leaves the
    // arcade targets bound for the particle draws.
    void smoke_lo_begin(const ViewState& v) {
        if (opt.msaa > 1) {
            D3D12_RESOURCE_BARRIER b[2] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(dst_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            cmd->ResourceBarrier(2, b);
            cmd->ResolveSubresource(dst_copy.get(), 0, colour.get(), 0, kColour);
            for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
            cmd->ResourceBarrier(2, b);
        } else {
            copy_destination();
        }
        D3D12_RESOURCE_BARRIER db = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &db);
        const D3D12_VIEWPORT lvp{0, 0, static_cast<float>(lo_w), static_cast<float>(lo_h), 0, 1};
        const D3D12_RECT full{0, 0, static_cast<LONG>(lo_w), static_cast<LONG>(lo_h)};
        cmd->RSSetViewports(1, &lvp);
        cmd->RSSetScissorRects(1, &full);
        const D3D12_CPU_DESCRIPTOR_HANDLE lc = rtv(3), ld = dsv_at(1);
        cmd->OMSetRenderTargets(1, &lc, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvDst);
        set_pipeline_state(pso_down.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        cmd->OMSetRenderTargets(0, nullptr, FALSE, &ld);
        set_graphics_root_descriptor_table(4, kSrvDepth);
        set_pipeline_state(pso_down_depth.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        std::swap(db.Transition.StateBefore, db.Transition.StateAfter);
        cmd->ResourceBarrier(1, &db);
        // keep the starting picture: the ratio is result / start
        D3D12_RESOURCE_BARRIER b[2] = {transition(lo_colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                       transition(lo_base.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
        cmd->ResourceBarrier(2, b);
        cmd->CopyResource(lo_base.get(), lo_colour.get());
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(2, b);
        ++stats.copies;
        // particle draws: the projection maps the game width onto the viewport, one arcade pixel per pixel
        const D3D12_VIEWPORT pvp{0, 0, game_w, 384.0f, 0, 1};
        const D3D12_RECT win = lo_window(v);
        lo_particle_vp = pvp; lo_particle_win = win;
        cmd->RSSetViewports(1, &pvp);
        cmd->RSSetScissorRects(1, &win);
        cmd->OMSetRenderTargets(1, &lc, FALSE, &ld);
        set_graphics_root_descriptor_table(4, kSrvLoCopy);
        gpu_mark("smoke_begin");
    }
    D3D12_VIEWPORT lo_particle_vp{};          // the particle-draw state of the open arcade-grid pass (smoke_lo_copy restores it)
    D3D12_RECT lo_particle_win{};

    // The destination-copy box under one particle (arcade pixels, y down; one pixel of margin). False: nothing on the grid.
    bool smoke_lo_box(float x0, float y0, float x1, float y1, D3D12_BOX& box) const {
        box.left = static_cast<UINT>(std::max(0.0f, std::floor(x0) - 1.0f)); box.top = static_cast<UINT>(std::max(0.0f, std::floor(y0) - 1.0f));
        const float r = std::min(static_cast<float>(lo_w), std::ceil(x1) + 1.0f), bt = std::min(static_cast<float>(lo_h), std::ceil(y1) + 1.0f);
        if (!(r > box.left && bt > box.top) || x1 < 0.0f || y1 < 0.0f) return false;
        box.right = static_cast<UINT>(r); box.bottom = static_cast<UINT>(bt); box.front = 0; box.back = 1;
        return true;
    }
    // Refreshes the destination copy under a set of particles. A texel-for-texel draw per box (PSLoRefresh, scissored),
    // with one pair of transitions for the set: the copy command it replaces cost about 7 us of GPU time per particle (the
    // particle-by-particle chain of a smoke cloud is 40-60 long in the sky levels), the draw a fraction of that. Leaves
    // the particle-draw targets, viewport and scissor bound again; the next submit() rebinds pipeline and tables.
    void smoke_lo_copy(const std::vector<D3D12_BOX>& boxes) {
        D3D12_RESOURCE_BARRIER b[2] = {transition(lo_colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                       transition(lo_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        cmd->ResourceBarrier(2, b);
        const D3D12_CPU_DESCRIPTOR_HANDLE target = rtv(kRtvLoCopy), lc = rtv(3), ld = dsv_at(1);
        const D3D12_VIEWPORT lvp{0, 0, static_cast<float>(lo_w), static_cast<float>(lo_h), 0, 1};
        cmd->OMSetRenderTargets(1, &target, FALSE, nullptr);
        cmd->RSSetViewports(1, &lvp);
        set_pipeline_state(pso_lo_refresh.get());
        set_graphics_root_descriptor_table(2, kSrvLoColour);
        for (const D3D12_BOX& box : boxes) {
            const D3D12_RECT r{static_cast<LONG>(box.left), static_cast<LONG>(box.top), static_cast<LONG>(box.right), static_cast<LONG>(box.bottom)};
            cmd->RSSetScissorRects(1, &r);
            cmd->DrawInstanced(3, 1, 0, 0);
        }
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(2, b);
        cmd->OMSetRenderTargets(1, &lc, FALSE, &ld);
        cmd->RSSetViewports(1, &lo_particle_vp);
        cmd->RSSetScissorRects(1, &lo_particle_win);
        stats.copies += static_cast<uint32_t>(boxes.size());
    }
    // The particles of one multiply system on the arcade grid, exact 5-6-5 path. Each particle reads the destination copy
    // only at its own pixels, all inside its box, and writes only there (no depth writes). So consecutive particles whose
    // boxes overlap none of the others of their batch share one refresh of the copy and one draw, and every pixel gets the
    // value of the particle-by-particle form (sparse sparkles and debris: up to 10 ms of serialised copies per frame
    // before). A batch ends at the first particle whose box meets one of the batch.
    std::vector<D3D12_BOX> lo_boxes;
    std::vector<std::pair<uint32_t, uint32_t>> lo_runs;    // first vertex, vertex count
    std::vector<uint64_t> lo_tiles;                        // 8 x 8 pixel tiles touched by the batch (a quick pre-test)
    bool smoke_lo_draw(const Vertex* vv, uint32_t n, uint32_t first, const DrawState& ds, DrawCB& cb, const Tex& t0) {
        const uint32_t tw = (lo_w + 7) / 8, th = (lo_h + 7) / 8, words = (tw * th + 63) / 64;
        lo_tiles.assign(words, 0);
        lo_boxes.clear(); lo_runs.clear();
        auto flush = [&]() -> bool {
            if (lo_boxes.empty()) return true;
            smoke_lo_copy(lo_boxes);
            if (!submit(ds, cb, &t0, nullptr, false, false)) return false;
            for (const auto& r : lo_runs) cmd->DrawInstanced(r.second, 1, r.first, 0);
            lo_boxes.clear(); lo_runs.clear();
            std::fill(lo_tiles.begin(), lo_tiles.end(), 0);
            return true;
        };
        for (uint32_t k = 0; k < n; k += 3) {
            const Vertex* tv = vv + k;
            const float bx0 = std::min({tv[0].pos[0], tv[1].pos[0], tv[2].pos[0]}), bx1 = std::max({tv[0].pos[0], tv[1].pos[0], tv[2].pos[0]});
            const float by0 = std::min({tv[0].pos[1], tv[1].pos[1], tv[2].pos[1]}), by1 = std::max({tv[0].pos[1], tv[1].pos[1], tv[2].pos[1]});
            D3D12_BOX box;
            if (!smoke_lo_box(bx0, 384.0f - by1, bx1, 384.0f - by0, box)) continue;      // off the grid
            const uint32_t tx0 = box.left / 8, ty0 = box.top / 8;
            const uint32_t tx1 = std::min(tw - 1, (box.right - 1) / 8), ty1 = std::min(th - 1, (box.bottom - 1) / 8);
            bool hit = false;
            for (uint32_t ty = ty0; ty <= ty1 && !hit; ++ty)
                for (uint32_t tx = tx0; tx <= tx1; ++tx) { const uint32_t i = ty * tw + tx; if (lo_tiles[i >> 6] >> (i & 63) & 1u) { hit = true; break; } }
            if (hit)      // a shared tile: exact test against the boxes of the batch
                for (const D3D12_BOX& b : lo_boxes)
                    if (box.left < b.right && b.left < box.right && box.top < b.bottom && b.top < box.bottom) { if (!flush()) return false; break; }
            for (uint32_t ty = ty0; ty <= ty1; ++ty)
                for (uint32_t tx = tx0; tx <= tx1; ++tx) { const uint32_t i = ty * tw + tx; lo_tiles[i >> 6] |= uint64_t(1) << (i & 63); }
            lo_boxes.push_back(box);
            if (!lo_runs.empty() && lo_runs.back().first + lo_runs.back().second == first + k) lo_runs.back().second += 3;
            else lo_runs.emplace_back(first + k, 3u);
        }
        return flush();
    }

    // Ratio = result / start on the arcade grid, its dither-free envelope, and the multiply onto the picture.
    void smoke_lo_end(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, const D3D12_VIEWPORT& vp, const ViewState& v) {
        gpu_mark("smoke_draw");
        const D3D12_VIEWPORT lvp{0, 0, static_cast<float>(lo_w), static_cast<float>(lo_h), 0, 1};
        const D3D12_RECT full{0, 0, static_cast<LONG>(lo_w), static_cast<LONG>(lo_h)};
        cmd->RSSetViewports(1, &lvp);
        cmd->RSSetScissorRects(1, &full);
        D3D12_RESOURCE_BARRIER b[2] = {transition(lo_colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                       transition(lo_ratio.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        cmd->ResourceBarrier(2, b);
        const D3D12_CPU_DESCRIPTOR_HANDLE rr = rtv(4), rs = rtv(5), c = rtv(0);
        cmd->OMSetRenderTargets(1, &rr, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvLoColour);
        set_graphics_root_descriptor_table(3, kSrvLoBase);
        set_pipeline_state(pso_ratio.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        b[0] = transition(lo_smooth.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->ResourceBarrier(2, b);          // ratio readable, smooth writable
        cmd->OMSetRenderTargets(1, &rs, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvLoRatio);
        set_pipeline_state(pso_smooth.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        b[0] = transition(lo_smooth.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        b[1] = transition(lo_colour.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->ResourceBarrier(2, b);
        // onto the picture, inside the 3D window
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvLoRatio);
        set_graphics_root_descriptor_table(3, kSrvLoSmooth);
        set_pipeline_state(pso_apply.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        set_graphics_root_descriptor_table(4, kSrvDst);
        ++stats.smoke_passes;
        gpu_mark("smoke_end");
    }

    // Emissive bloom: the 3D picture (no HUD or text yet) through a bright pass that keeps saturated light only
    // (lava, fire, torches, magic, coloured glows; white stone, snow and UI white stay out), at a quarter of the size,
    // blurred both ways and added to the colour target inside the 3D window.
    void bloom_pass(const ViewState& v, const D3D12_VIEWPORT& full) {
        copy_destination_for_read();                     // single-sample copy of the scene so far (resolve with MSAA)
        const D3D12_VIEWPORT q{0, 0, static_cast<float>(bloom_w), static_cast<float>(bloom_h), 0, 1};
        const D3D12_RECT qr{0, 0, static_cast<LONG>(bloom_w), static_cast<LONG>(bloom_h)};
        cmd->RSSetViewports(1, &q);
        cmd->RSSetScissorRects(1, &qr);
        auto pass = [&](ID3D12Resource* target, unsigned rtv_index, uint32_t source, ID3D12PipelineState* state) {
            D3D12_RESOURCE_BARRIER b = transition(target, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            cmd->ResourceBarrier(1, &b);
            const D3D12_CPU_DESCRIPTOR_HANDLE t = rtv(rtv_index);
            cmd->OMSetRenderTargets(1, &t, FALSE, nullptr);
            set_graphics_root_descriptor_table(2, source);
            set_pipeline_state(state);
            cmd->DrawInstanced(3, 1, 0, 0);
            std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
            cmd->ResourceBarrier(1, &b);
        };
        pass(bloom_a.get(), 9, kSrvDst, pso_bloom_down.get());
        pass(bloom_b.get(), 10, kSrvBloomA, pso_bloom_h.get());
        pass(bloom_a.get(), 9, kSrvBloomB, pso_bloom_v.get());
        cmd->RSSetViewports(1, &full);
        set_scissor(true, v);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvBloomA);
        set_pipeline_state(pso_bloom_add.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        set_graphics_root_descriptor_table(4, kSrvDst);
    }

    void smoke_resolve() {
        if (opt.msaa > 1) {
            D3D12_RESOURCE_BARRIER b[4] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(accum.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(dst_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST),
                                           transition(accum_res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            cmd->ResourceBarrier(4, b);
            cmd->ResolveSubresource(dst_copy.get(), 0, colour.get(), 0, kColour);
            cmd->ResolveSubresource(accum_res.get(), 0, accum.get(), 0, kAccum);
            for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
            cmd->ResourceBarrier(4, b);
        } else {
            copy_destination();
            const D3D12_RESOURCE_BARRIER b = transition(accum.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            cmd->ResourceBarrier(1, &b);
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvAccum);
        set_graphics_root_descriptor_table(4, kSrvDst);
        set_pipeline_state(pso_smoke.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        if (opt.msaa == 1) {
            const D3D12_RESOURCE_BARRIER b = transition(accum.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            cmd->ResourceBarrier(1, &b);
        }
    }

    uint32_t refresh_texture_state(const GuestRam& ram) {
        uint32_t changed = 0;
        if (!tsrc) return 0;
        for(auto* cache:{&tex_cache,&hud_tex_cache,&hud_hd_tex_cache})for (auto& kv : *cache) {
            if (!kv.second.valid || kv.first == kNoTexture) continue;
            TextureDesc d;
            if (!tsrc->describe(ram, kv.first, d)) continue;
            const int16_t slot = ((d.flags & 0x20) && d.uv_slot < 20) ? static_cast<int16_t>(d.uv_slot) : static_cast<int16_t>(-1);
            if (slot != kv.second.uv_slot) { kv.second.uv_slot = slot; ++changed; }
        }
        return changed;
    }

    void flush_caches() {
        if (std::getenv("GDL_SCENE_PREP_SPLIT") && prep_count)
            std::fprintf(stderr, "SCENE PREP SPLIT: %llu textures prepared so far, thread-ms: mips %.1f, storage (heap + placed resource) %.1f, footprints+copy %.1f\n",
                         (unsigned long long)prep_count.load(), prep_ns_mips * 1e-6, prep_ns_storage * 1e-6, prep_ns_copy * 1e-6);
        const auto flush_t0 = std::chrono::steady_clock::now();
        wait();
        spfx_flush();
        adopt_textures.clear();
        texture_finishes.clear();
        texture_glass.clear();
        texture_beacon.clear();
        texture_hit_puff.clear();
        broken_wood_barrels.clear();
        broken_wood_barrels_time = -1.0f;
        fxr.kinds.clear();
        animated_tids.clear();
        arrow_tids.clear();
        // texture ids are model slot << 16 | index and the slots are reused by the next level: what was learnt from the names
        // (water, goo, lava) must go with the textures, or the next level's sea keeps the previous level's "not water" verdict
        audit_names.clear(); audit_name_retry.clear(); fluid_forget_textures(); ws_forget(); ooze_models.clear();
        tex_cache.clear(); hud_tex_cache.clear(); hud_hd_tex_cache.clear(); hud_alias_cache.clear(); lm_cache.clear(); mesh_cache.clear(); mask_card_cache.clear(); glow_obj_cache.clear(); soft_obj_cache.clear(); limb_meshes.clear(); retire(textures); material_leases.clear(); character_maps.clear();
        hd_movie_res = {}; hd_movie_tex = Tex(); hd_movie_name.clear(); hd_movie_frame = -1;   // its descriptor is reused
        if (rtvol) rtvol->reset_history();
        exposure_reset = true;   // [exposure] a level load: the next frame adopts its metered exposure at once
        living_fog_forget();            // living fog: source classes learnt from this level's texture names (scene_volume.inl)
        teleport_fx.clear();
        if (rt) { rt->forget_all(); rt->collect(); rt->reset_history(); rt_ghosts.clear(); world_res.clear(); world_bytes = 0; ++tex_gen; }
        for (FrameCtx& c : ctx) retire(c.pending_uploads);
        geo.clear();
        light_sources.flush();   // [lights]
        next_srv = kSrvFirstTexture; vb_static_used = 0; ib_static_used = 0;
        stats.textures = stats.lightmaps = stats.textures_missing = stats.meshes = 0;
        if (std::getenv("GDL_SCENE_PREP_SPLIT"))
            std::fprintf(stderr, "SCENE FLUSH: flush_caches took %.2f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - flush_t0).count());
    }
};

SceneRenderer::SceneRenderer(const RenderOptions& options, TextureSource* textures, const DeviceBinding& binding)
    : impl_(std::make_unique<Impl>(options, textures, binding)) {}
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
void SceneRenderer::adopt_texture(uint32_t tid, std::shared_ptr<PreparedTexture> texture, uint32_t texture_mode, int16_t uv_slot, uint8_t aspect) {
    impl_->adopt_textures.push_back(Impl::AdoptTex{false, tid, {0, 0}, std::move(texture), uv_slot, aspect, texture_mode});
}
void SceneRenderer::adopt_lightmap(uint32_t model, uint32_t offset_word_address, std::shared_ptr<PreparedTexture> texture) {
    const uint32_t mode = texture ? texture->texture_mode : 0;
    impl_->adopt_textures.push_back(Impl::AdoptTex{true, 0, {model, offset_word_address}, std::move(texture), -1, 0, mode});
}
void SceneRenderer::adopt_mesh(uint32_t lodrec, std::unique_ptr<gdl::scene::Mesh> mesh) { impl_->adopt_mesh(lodrec, std::move(mesh)); }
void SceneRenderer::set_retire_sink(std::function<void(std::shared_ptr<void>)> sink) { impl_->retire_sink = std::move(sink); }
uint32_t SceneRenderer::refresh_texture_state(const GuestRam& ram) { return impl_->refresh_texture_state(ram); }
void SceneRenderer::wait_for_gpu() { impl_->wait(); impl_->read_gpu_time(); }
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
    const Plane left = plane(bound(horizontal, v.xcenter + extra - std::max(0.0f, v.clip_xmin), v.xscale));
    const Plane right = plane(bound(horizontal, std::min(512.0f, v.clip_xmax) + extra - v.xcenter, v.xscale));
    const float bottom_y = full_height && extra > 0.0f ? 0.0f : std::max(0.0f, v.clip_ymin);
    const Plane bottom = plane(bound(v.tan_v, v.ycenter - bottom_y, v.yscale));
    const Plane top = plane(bound(v.tan_v, std::min(384.0f, v.clip_ymax) - v.ycenter, v.yscale));
    const float near_z = v.near_z;
    uint32_t kept = 0, removed = 0;
    size_t w = 0;
    for (size_t i = 0; i < f.objects.size(); ++i) {
        SceneObject& o = f.objects[i];       // edited in place (a removed object is overwritten by the compaction below)
        if (!(o.vis & 0x10)) {
            bool keep = false;
            const uint32_t od = o.objdef;
            if (s.ok(od, 0x8C)) {
                const float maxd = s.f32(od), r = s.f32(od + 4);
                const float x = o.model_view[9], y = o.model_view[10], z = o.model_view[11];
                const float d2 = x * x + y * y + z * z;
                // MBObjectCull 0x800A4794: beyond the draw distance of the object record (+0) it is culled
                if (!(maxd <= 0.0f || d2 < maxd * maxd)) ++g_wide_distance_rejects;
                if (maxd <= 0.0f || d2 < maxd * maxd) {
                    // MBFrustumCullSphere 0x800A47F0
                    keep = z + r > near_z && left.contains(x, z, r) && right.contains(-x, z, r) &&
                           bottom.contains(y, z, r) && top.contains(-y, z, r);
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
