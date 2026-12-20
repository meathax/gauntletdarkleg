// Living fog (GDL_SCENE_LIVING_FOG, docs/NEXTGEN_OPTIONS_fog.md): the froxel volume of rt_volume.hlsl with a density that lives.
// Compiled offline to DXIL (shader model 6.6) by tools/gpu/rt/build_rt_fog.py into rt_fog_dxil.h.
//
// This file adds passes; it changes nothing in rt_volume.hlsl, which it includes for the frame constants (VolFrame, b0) and the
// helpers (projection, authored fog table, ray queries, froxel lookup). Its own constants are FogFrame (b1).
//
//   CSFogNoiseInit   once: a tiling 64^3 noise volume (billows, cells, detail)
//   CSFogScene       the lit picture averaged into a small grid: the ambient light the fog scatters (dark places keep dark fog)
//   CSFogSplat       up-facing surfaces of the depth buffer into a top-down map (lowest height seen per cell)
//   CSFogMap         that map over time, then its lower envelope (opening, closing, blur): the ground level the fog lies on
//   CSFogFlow        top-down flow field: actors and blasts push the ground fog, it flows back; local sources feed it
//   CSFogInject      one jittered sample per froxel: air density (height falloff x drifting noise, sources) and its light
//                    (ambient, key light, local lights; ray-traced visibility, or the depth buffer without a ray-traced scene)
//   CSFogIntegrate   front-to-back integration per column
//   PSFogApply       per pixel: the air from the froxels, and the ground layer marched through the last stretch of the view ray
//                    above the surface (so it hugs the real floor, pools in pits and stairs and thins on raised ground)
// Entries ending in MS read a multisampled depth buffer and picture (frames without ray tracing, MSAA above 1).

#include "rt_volume.hlsl"

#define RSF_SAMPLERS "StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_WRAP, addressV=TEXTURE_ADDRESS_WRAP, addressW=TEXTURE_ADDRESS_WRAP), " \
                     "StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP, addressW=TEXTURE_ADDRESS_CLAMP)"
#define RSF "RootFlags(CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED), CBV(b0), CBV(b1), RootConstants(num32BitConstants=4, b2), " RSF_SAMPLERS
#define RSFR "RootFlags(CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED), CBV(b0), SRV(t0), SRV(t1), SRV(t2), SRV(t3), CBV(b1), " RSF_SAMPLERS

cbuffer FogFrame : register(b1) {
    float4 lf;           // level (1 standard, 2 high), samples per froxel this frame, time step (s), 1 = the maps have no history
    float4 lf_map;       // top-down maps: cell size (units), cells per side N, 1 / N, base height of the encoding (world y)
    float4 lf_org;       // window origin in cells: x, z of this frame, x, z of the previous frame
    float4 lf_floor;     // reference floor (world y), 1 when it is known, ground layer fade: start and end (view depth)
    float4 lf_ground;    // ground layer: extinction per unit, height H (units), opacity cap, wisp contrast
    float4 lf_air;       // air: density scale, scale height (units), noise contrast, source strength
    float4 lf_amb;       // ambient: tint rgb (with gain) of the scattered picture light, how far it loses the picture's colour (0..1)
    float4 lf_tint;      // gain of the lights' scatter over the volume's own, light gain of the ground layer, the key light's limit (x the picture's brightness), floor of the air transmittance
    float4 lf_cap;       // soft limits of the ambient light the fog adds: air, ground; march steps; noise octaves
    float4 lf_scale;     // noise tiles per unit: air, ground top, ground wisps; share of the ground layer left at a grazing view
    float4 lf_off_air;   // air noise offset in tiles (wrapped): x, y, z, -
    float4 lf_off_gnd;   // ground noise offsets in tiles (wrapped): top x, z, wisps x, z
    float4 lf_off_ev;    // evolution phases (wrapped): air, top, wisps, -
    float4 lf_noise;     // ground banks: noise threshold (lower = more of the floor covered), curl of the wisps (tiles); soft limits of the lights' glow: air, ground
    float4 lf_mist;      // ground mist: its colour under white light rgb, how much paler than a lit surround it lies
    float4 lf_wind;      // wind direction in the ground plane (unit: world x, z), level of the key light (lighting mood), how much paler than a dark surround the mist lies
    float4 lf_dbg;       // debug view (20 density, 21 flow, 22 ground level, 23 fog light), ablate bits, smoke_along, realm wind speed (units / s)
    float4 lf_counts;    // actors, blasts, sources, most the mist in a pool of light is raised towards the floor under it (art pass 2)
    float4 lf_scene;     // picture grid: W, H, 1 / W, 1 / H
    float4 lf_art;       // glowing art clear of the ground mist: share cleared (0 = off), brightness from, to, x the surround
    float4 lf_mist2;     // second hue of the ground mist (multiplier rgb, luminance 1) and how far the slow banks swing to it
    float4 lf_glow;      // art pass 2: the lights' glow: core of its inverse-square fall-off and its gain, held back inside this share of the reach, -
    float4 lf_day;       // art pass 3: paleness of the mist over a daylit floor (0 = off), share of the ground layer left before the focus (1 = all), aerial haze in the distance (0 = off), floor of the air's density between its banks
    float4 lf_cloud;     // art pass 3: cloud wisps (sky decks): opacity of the lower sheet (0 = none), their light against the brightest of the picture, view depth of the focus (smoothed), noise threshold (lower = more covered)
    float4 lf_cloud2;    // art pass 3: lower sheet's depth under the heroes' floor, upper sheet's height over it (units), noise tiles per unit, upper sheet's share of the opacity
    float4 lf_cloud3;    // art pass 3: the lower sheet shows where the surface lies beyond this x the focus depth (full at + 0.6), smoke pass: rising phase of the plumes' noise (tiles, wrapped), plume strength (0 = none), sources the smoke loop visits (1 + the last one that smokes)
    float4 lf_swamp;     // fog layer pass: hue of the swamp mist round stagnant water (multiplier rgb, luminance 1), strength (0 = none)
    float4 lf_gothic;    // gothic pass: cool nocturnal shadow tint (rgb, luminance ~1), spectral dark-room floor (w)
    float4 lf_flash[2];  // fog events pass: lightning flash scattered by the air: world position / reach (units), colour rgb / strength (0 = none)
    float4 lf_smoke[16]; // smoke pass: per source the sphere that holds all of its smoke (world centre, radius squared; none: -1e30), host-made (rt_volume.h)
    float4 lf_sty[16];   // fog sources pass: per source the smoke's tint (rgb, luminance 1) and brightness floor (fog_smoke_style of rt_volume.h) ...
    float4 lf_stk[16];   // ... its cap, vertical squash (2 = half as tall), how far it loses the light's colour, brightness
    float4 lf_tsrc[16];  // fog colour pass: per source the hue the ground mist takes round it (rgb, luminance 1) and its strength (0 = none)
    uint4 lf_u0;       // heap indices: height splat (UAV), candidate heights (UAV), scratch A (UAV), scratch B (UAV)
    uint4 lf_u1;         // ground level (UAV), ground level (SRV), flow of this frame (UAV), flow of this frame (SRV)
    uint4 lf_u2;         // flow of the previous frame (SRV), noise (SRV), noise (UAV), lit picture (SRV)
    uint4 lf_u3;         // picture grid (UAV), picture grid (SRV), bright art (UAV, half resolution), bright art (SRV)
    float4 lf_actor[32]; // 16 actors: world position / radius, velocity / strength
    float4 lf_blast[16]; // 8 blasts: world position / radius, strength / age 0..1 / - / -
    float4 lf_src[32];   // 16 sources: world position / radius, ground amount / air amount / plume amount / plume height (smoke pass)
    uint4 lf_bn[256];    // 64 x 64 blue noise, 8 bit per entry
    float4 lf_wbox[8];   // water surfaces (lo.x, lo.z, hi.x, hi.z in world space) so translucent zwrite=0 water acts as a continuous floor
    float4 lf_wtop[2];   // water surface world y (4 per row)
    float4 lf_wn;        // x = active water box count (0..8)
    float4 lf_body;      // mist pass: the mist body: its scale height (x the ground layer's height H), share of the mist left in the lanes between its banks, extra mist sheltered against walls, how far stirred mist is kicked up
    float4 lf_range;     // world units per pixel at z=1, previous near depth and slices per log2 depth, K3/K4 deck backdrop
    uint4 lf_sid[4];     // FogSmokeStyle id per source (0..15), packed 4 per uint4 (rt_volume.h)
};
cbuffer FogPass : register(b2) { uint4 pc; }      // CSFogMap: operation, radius, source (UAV), destination (UAV)

// ---------------------------------------------------------------- small helpers
float fog_bn(int2 p) {
    uint i = (uint)(p.y & 63) * 64u + (uint)(p.x & 63);
    return ((lf_bn[i >> 4][(i >> 2) & 3] >> ((i & 3) * 8)) & 255u) * (1.0 / 256.0) + (0.5 / 256.0);
}
float fog_depth(int2 q, bool ms) {
    if (ms) { Texture2DMS<float> d = ResourceDescriptorHeap[srv0.x]; return d.Load(q, 0); }
    Texture2D<float> d = ResourceDescriptorHeap[srv0.x];
    return d.Load(int3(q, 0));
}
float3 fog_view_pos(int2 px, float d) { return view_pos(float2(px), d); }
float3 fog_dir_to_world(float3 d) { return float3(dot(v2w0.xyz, d), dot(v2w1.xyz, d), dot(v2w2.xyz, d)); }
float3 fog_up() { return normalize(float3(v2w1.x, v2w1.y, v2w1.z)); }        // world +y in view space
int2 fog_mod(int2 v, int n) { return ((v % n) + n) % n; }

// Intersect view segment cw -> sw against level water surfaces (translucent water does not write depth, so without this
// its pixels and alpha-tested gaps in reeds/bridges see the deep submerged bed and punch sharp holes in the ground mist).
bool fog_water_hit(float3 cw, float3 sw, out float3 hit_pw) {
    hit_pw = sw;
    const uint nw = min((uint)(lf_wn.x + 0.5), 8u);
    if (nw == 0u) return false;
    const float dy = sw.y - cw.y;
    if (dy >= -1e-4) return false;
    float best_t = 2.0;
    bool hit = false;
    [loop] for (uint k = 0u; k < nw; ++k) {
        const float wy = lf_wtop[k >> 2][k & 3];
        if (cw.y <= wy || sw.y >= wy) continue;
        const float t = (wy - cw.y) / dy;
        if (t <= 0.0 || t >= best_t) continue;
        const float2 xz = lerp(cw.xz, sw.xz, t);
        const float4 b = lf_wbox[k];
        if (xz.x >= b.x - 1.5 && xz.x <= b.z + 1.5 && xz.y >= b.y - 1.5 && xz.y <= b.w + 1.5) {
            best_t = t;
            hit_pw = float3(xz.x, wy, xz.y);
            hit = true;
        }
    }
    return hit;
}

// Fade the *amount* near the moving map boundary. Blending the height to the players' floor
// instead cuts a moving contour through multi-storey levels and lights up a rim in empty space.
float fog_map_weight(float2 cell) {
    float2 p = cell - lf_org.xy;
    float2 edge = min(p, lf_map.y - p);
    return smoothstep(0.5, 12.0, min(edge.x, edge.y));
}
// The lower ships are within 40 units of K3/K4's decks. The cloud sea (over 130 down)
// already has its own wisps. Do not stamp a second, ground-sized pattern onto it.
float fog_deck_backdrop(float y) {
    return lf_range.w * smoothstep(55.0, 105.0, lf_floor.x - y);
}
// ground level under a world position: x = level (world y), y = confidence 0..1, z = smoothed wall/obstacle proximity 0..1, w = raw wall solidity 0..1
float4 fog_level_full(float2 xz) {
    Texture2D<float4> lv = ResourceDescriptorHeap[lf_u1.y];
    float2 c = xz / lf_map.x;
    float edge_k = fog_map_weight(c);
    float4 s = lv.SampleLevel(s_wrap, c * lf_map.z, 0);
    float w = smoothstep(0.0, 0.6, saturate(s.g)) * edge_k;
    float known = s.g > 1e-3 ? s.r / s.g + lf_map.w : lf_floor.x;
    return float4(known, w, saturate(s.b) * edge_k, saturate(s.a) * edge_k);
}
float2 fog_level(float2 xz) { return fog_level_full(xz).xy; }
// triple-lobe atmospheric phase function: forward-scattered shafts + warm multiple-scattering aura + soft backlit body
float fog_phase(float cos_theta, float g) {
    return 0.56 * henyey(cos_theta, g) + 0.26 * henyey(cos_theta, g * 0.35) + 0.18 * henyey(cos_theta, -0.24);
}
// flow field under a world position: xy = velocity (x, z; units / s), z = fog amount (1 = undisturbed), w = stir
float4 fog_flow(float2 xz) {
    Texture2D<float4> fl = ResourceDescriptorHeap[lf_u1.w];
    float2 c = xz / lf_map.x;
    float2 rel = c - lf_org.xy;
    float edge = min(min(rel.x, rel.y), min(lf_map.y - rel.x, lf_map.y - rel.y));
    float4 s = fl.SampleLevel(s_wrap, c * lf_map.z, 0);
    return lerp(float4(0, 0, 1, 0), s, saturate(edge * 0.25));
}

// ---------------------------------------------------------------- noise volume (once)
float fog_lattice(int3 p, int period, uint seed) {
    p = ((p % period) + period) % period;
    uint h = hash(asuint(p.x) * 1597334677u ^ asuint(p.y) * 3812015801u ^ asuint(p.z) * 2798796415u ^ seed * 0x9E3779B9u);
    return (h & 0xFFFFFF) / 16777216.0;
}
float fog_value_t(float3 p, int period, uint seed) {
    int3 i = (int3)floor(p);
    float3 f = frac(p);
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float a = lerp(lerp(fog_lattice(i, period, seed), fog_lattice(i + int3(1, 0, 0), period, seed), f.x),
                   lerp(fog_lattice(i + int3(0, 1, 0), period, seed), fog_lattice(i + int3(1, 1, 0), period, seed), f.x), f.y);
    float b = lerp(lerp(fog_lattice(i + int3(0, 0, 1), period, seed), fog_lattice(i + int3(1, 0, 1), period, seed), f.x),
                   lerp(fog_lattice(i + int3(0, 1, 1), period, seed), fog_lattice(i + int3(1, 1, 1), period, seed), f.x), f.y);
    return lerp(a, b, f.z);
}
float fog_fbm_t(float3 u, int period, uint seed) {
    return 0.55 * fog_value_t(u * period, period, seed) + 0.30 * fog_value_t(u * (period * 2), period * 2, seed + 1u) +
           0.15 * fog_value_t(u * (period * 4), period * 4, seed + 2u);
}
float fog_cells_t(float3 u, int period, uint seed) {
    float3 p = u * period;
    int3 c = (int3)floor(p);
    float d2 = 9.0;
    for (int z = -1; z <= 1; ++z) for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        int3 q = c + int3(x, y, z);
        float3 o = float3(fog_lattice(q, period, seed), fog_lattice(q, period, seed + 7u), fog_lattice(q, period, seed + 13u));
        float3 d = float3(q) + o - p;
        d2 = min(d2, dot(d, d));
    }
    return saturate(1.0 - sqrt(d2));
}
[RootSignature(RSF)]
[numthreads(4, 4, 4)]
void CSFogNoiseInit(uint3 id : SV_DispatchThreadID) {
    RWTexture3D<float4> nz = ResourceDescriptorHeap[lf_u2.z];
    float3 u = (float3(id) + 0.5) / 64.0;
    float fbm4 = fog_fbm_t(u, 4, 11u);
    float ridge6 = 1.0 - abs(2.0 * fog_value_t(u * 6.0, 6, 17u) - 1.0);
    float billow = saturate(0.86 * fbm4 + 0.14 * ridge6 * ridge6);
    float second = fog_fbm_t(u, 5, 23u);
    float fbm8 = fog_fbm_t(u, 8, 41u);
    float cells = saturate(fog_cells_t(u, 6, 37u) * 0.62 + 0.38 * fbm8);
    float detail = saturate(0.68 * fog_value_t(u * 8.0, 8, 53u) + 0.32 * fog_value_t(u * 16.0, 16, 59u));
    nz[id] = float4(billow, second, cells, detail);
}

// ---------------------------------------------------------------- picture grid: what the fog scatters as ambient light
float3 fog_scene_tap(uint3 id, uint k, bool ms, out float w) {
    const float2 cell = (window.zw - window.xy) * lf_scene.zw;
    const float2 base = window.xy + float2(id.xy) * cell;
    const int2 q = clamp(int2(base + (float2(k % 6u, k / 6u) + 0.5) * cell / 6.0), int2(window.xy), int2(window.zw) - 1);
    float3 c;
    if (ms) { Texture2DMS<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(q, 0).rgb; }
    else { Texture2D<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(int3(q, 0)).rgb; }
    // the sky and far painted backdrop domes behind the level light no fog in front of the floor: a bright sky dome or
    // distant mountain card (which has depth > 0!) in the same cell would lift the mist over a dark arena to chalky grey.
    const float d_tap = fog_depth(q, ms);
    const float z_tap = d_tap > 0.0 ? screen.z / d_tap : 1e9;
    w = (d_tap > 0.0 && z_tap < lf_cloud.z * 2.1) ? 1.0 : 0.03;
    return c;
}
void fog_scene(uint3 id, bool ms) {
    if (id.x >= (uint)lf_scene.x || id.y >= (uint)lf_scene.y) return;
    RWTexture2D<float4> sa = ResourceDescriptorHeap[lf_u3.x];
    const float2 cell = (window.zw - window.xy) * lf_scene.zw;
    const float2 base = window.xy + float2(id.xy) * cell;
    const int2 win_lo = int2(window.xy), win_hi = int2(window.zw) - 1;
    // Hold the cell's brightest third at the ~67th percentile (12th of 36 samples) so a bright pillar, wall torch or
    // sunlit rim never washes adjacent dark stone in chalky grey while keeping the ambient spatially smooth across geometry.
    float t[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint ng = 0;
    uint2 wmask = uint2(0u, 0u);
    float3 sum = 0.0;
    float wsum = 0.0;
    for (uint k = 0; k < 36; ++k) {
        const int2 q = clamp(int2(base + (float2(k % 6u, k / 6u) + 0.5) * cell / 6.0), win_lo, win_hi);
        float3 c;
        if (ms) { Texture2DMS<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(q, 0).rgb; }
        else { Texture2D<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(int3(q, 0)).rgb; }
        const float d_tap = fog_depth(q, ms);
        const float z_tap = d_tap > 0.0 ? screen.z / d_tap : 1e9;
        const bool fg = d_tap > 0.0 && z_tap < lf_cloud.z * 2.1;
        const float w = fg ? 1.0 : 0.03;
        sum += c * w;
        wsum += w;
        if (fg) {
            if (k < 32u) wmask.x |= (1u << k); else wmask.y |= (1u << (k - 32u));
            ++ng;
            float v = lum(c);
            [unroll] for (int i = 0; i < 12; ++i) { const float hi = max(t[i], v); v = min(t[i], v); t[i] = hi; }
        }
    }
    sum /= max(wsum, 1e-3);
    const uint top = clamp((ng + 2u) / 3u, 1u, 12u);
    float cap = 1e9;
    [unroll] for (uint i = 0; i < 12; ++i) if (i + 1u == top && ng > 0u) cap = t[i];
    float3 held = 0.0;
    if (((uint)lf_dbg.y & 32u) != 0u) {
        held = sum;                                                  // diagnostic (GDL_SCENE_FOG_ABLATE 32): the plain mean, as before
    } else {
        for (uint k2 = 0; k2 < 36; ++k2) {
            const int2 q = clamp(int2(base + (float2(k2 % 6u, k2 / 6u) + 0.5) * cell / 6.0), win_lo, win_hi);
            float3 c;
            if (ms) { Texture2DMS<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(q, 0).rgb; }
            else { Texture2D<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(int3(q, 0)).rgb; }
            const bool fg = k2 < 32u ? ((wmask.x & (1u << k2)) != 0u) : ((wmask.y & (1u << (k2 - 32u))) != 0u);
            const float w = fg ? 1.0 : 0.03;
            const float l = lum(c);
            held += c * (w * (l > cap ? cap / l : 1.0));
        }
        held /= max(wsum, 1e-3);
    }
    float4 now = float4(held, lum(sum));
    if (!all(isfinite(now))) now = float4(0.0, 0.0, 0.0, 0.0);      // (a non-finite picture texel must not enter the running mean)
    float4 prev = sa[id.xy];
    if (!all(isfinite(prev))) prev = now;
    sa[id.xy] = lf.w > 0.5 ? now : lerp(prev, now, 0.35);
}
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogScene(uint3 id : SV_DispatchThreadID) { fog_scene(id, false); }
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogSceneMS(uint3 id : SV_DispatchThreadID) { fog_scene(id, true); }
// Bright art (art pass, half resolution, lf_u3.z): the brightest of each 2 x 2 pixels of the lit picture, so the apply pass can
// leave glowing art drawn with the opaque world (a fire ring on the floor, lava, runes, gems) clear of the ground mist that its own
// light makes glow round it. The apply pass cannot read the picture it blends onto.
void fog_bright(uint3 id, bool ms) {
    RWTexture2D<float> br = ResourceDescriptorHeap[lf_u3.z];
    const int2 base = int2(id.xy) * 2, lim = int2(rtsize.xy) - 1;
    if (any(base > lim)) return;
    float m = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const int2 q = min(base + int2(k & 1, k >> 1), lim);
        float3 c;
        if (ms) { Texture2DMS<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(q, 0).rgb; }
        else { Texture2D<float4> col = ResourceDescriptorHeap[lf_u2.w]; c = col.Load(int3(q, 0)).rgb; }
        m = max(m, lum(c));
    }
    br[id.xy] = m;
}
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogBright(uint3 id : SV_DispatchThreadID) { fog_bright(id, false); }
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogBrightMS(uint3 id : SV_DispatchThreadID) { fog_bright(id, true); }
// Brightness of the lit picture at a pixel (hardware bilinear over the half-resolution maxima of the art pass)
float fog_local_bright(float2 pix) {
    Texture2D<float> br = ResourceDescriptorHeap[lf_u3.w];
    const float2 hsz = floor((rtsize.xy + 1.0) * 0.5);
    return br.SampleLevel(s_clamp, (pix * 0.5) / hsz, 0);
}
// How much the art at a pixel glows by itself (0..1): bright, and clearly brighter than the picture round it (a sunlit floor or a
// lava field as a whole is lit, not glowing art; the mist over it stays). Reuses the already-fetched brightness v.
float fog_art_glow_v(float v, float surround) {
    if (lf_art.x <= 0.0) return 0.0;
    return smoothstep(lf_art.y, lf_art.z, v) * smoothstep(0.04, 0.22, v - lf_art.w * surround) * lf_art.x;
}
float fog_art_glow(float2 pix, float surround) {
    return lf_art.x > 0.0 ? fog_art_glow_v(fog_local_bright(pix), surround) : 0.0;
}
// The blurred picture at a position of the 3D window (0..1): rgb = the light the fog scatters (its brightest quarter held,
// fog_scene), a = the luminance of the plain mean (how lit the place looks)
float4 fog_scene_grid(float2 uv) {
    Texture2D<float4> sa = ResourceDescriptorHeap[lf_u3.y];
    const float2 ts = 1.0 / 32.0;                                // the grid uses W x H cells of a 32 x 32 texture
    float2 g = clamp(uv * lf_scene.xy, 0.5, lf_scene.xy - 0.5);
    float4 c = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        float2 o = float2(k & 1 ? 1.15 : -1.15, k & 2 ? 1.15 : -1.15);
        c += sa.SampleLevel(s_clamp, clamp(g + o, 0.5, lf_scene.xy - 0.5) * ts, 0);
    }
    return c * 0.25;
}
float3 fog_scene_colour(float2 uv) { return fog_scene_grid(uv).rgb; }
// Ambient light of the air there: preserves warm/magical scene chromaticity in lit regions while shifting deep shadows toward
// brooding gothic nocturnal tones (lf_gothic.rgb)
float3 fog_ambient_c(float3 c) {
    float l = lum(c);
    float shadow_k = 1.0 - smoothstep(0.02, 0.18, l);
    float3 tone = lerp(lf_amb.rgb, lf_gothic.rgb * lum(lf_amb.rgb), shadow_k * 0.60);
    float desat = lerp(lf_amb.w, lf_amb.w * 0.50, smoothstep(0.02, 0.24, l));
    return (lerp(c, l.xxx, desat) + lf_gothic.rgb * (lf_gothic.w * 0.18 * shadow_k)) * tone;
}
float3 fog_ambient(float2 uv) { return fog_ambient_c(fog_scene_colour(uv)); }
// Ambient light of the ground mist (per unit of opacity), with spatially smooth gothic chiaroscuro:
// - Lit areas keep rich local light colour; unlit shadows lerp cleanly into brooding gothic nocturnal tones (lf_gothic.rgb)
//   without imprinting high-frequency underlying surface texture edges into the vapour.
float3 fog_mist_ambient_c(float3 c, float local_luma) {
    float l = lum(c);
    float lit_ref = max(l, max(local_luma, 0.0) * 0.45);
    float shadow_k = 1.0 - smoothstep(0.015, 0.16, lit_ref);
    float desat = lerp(min(lf_amb.w, 0.68), min(lf_amb.w * 0.42, 0.32), smoothstep(0.02, 0.22, l));
    float3 lit_col = lerp(c, l.xxx, desat);
    float3 base_hue = lerp(lf_mist.rgb, lf_gothic.rgb, shadow_k * 0.80);
    float pale_lit = lf_day.x > 0.0 ? lerp(lf_mist.w, min(lf_mist.w, lf_day.x), smoothstep(0.08, 0.30, l)) : lf_mist.w;
    float pale = lerp(lf_wind.w, pale_lit, smoothstep(0.025, 0.26, l));
    return base_hue * (lit_col * pale + lf_gothic.w * shadow_k);
}
float3 fog_mist_ambient(float2 uv) { return fog_mist_ambient_c(fog_scene_colour(uv), -1.0); }
// art pass 3: the light of a cloud bank (sky decks): sunlit white at the level of the brightest of the picture (the grid's plain
// mean at five places, so it does not follow the local texture), tinted by the mist
float3 fog_cloud_light(float b) {         // b = fog_scene_grid(uv).a, sampled once by the caller
    Texture2D<float4> sa = ResourceDescriptorHeap[lf_u3.y];
    const float2 ts = 1.0 / 32.0;
    const float2 lo = 0.5, hi = lf_scene.xy - 0.5;
    b = max(b, max(sa.SampleLevel(s_clamp, clamp(float2(0.25, 0.3) * lf_scene.xy, lo, hi) * ts, 0).a,
                   sa.SampleLevel(s_clamp, clamp(float2(0.75, 0.3) * lf_scene.xy, lo, hi) * ts, 0).a));
    b = max(b, max(sa.SampleLevel(s_clamp, clamp(float2(0.25, 0.7) * lf_scene.xy, lo, hi) * ts, 0).a,
                   sa.SampleLevel(s_clamp, clamp(float2(0.75, 0.7) * lf_scene.xy, lo, hi) * ts, 0).a));
    return lf_mist.rgb * min(lf_cloud.y * b, 0.92);
}
// soft limit of an added light's brightness at M (keeps its hue)
float3 fog_soft(float3 s, float M) {
    float L = lum(s);
    return s * (L > 1e-4 ? M * (1.0 - exp(-L / M)) / L : 1.0);
}

// ---------------------------------------------------------------- top-down height splat
void fog_splat(uint3 id, bool ms) {
    // every fourth pixel each way, a different one each frame; every pixel when the maps start afresh (a cut, a level load),
    // so the first frame already knows the whole visible floor
    int2 px = int2(window.xy) + int2(id.xy);
    if (lf.w < 0.5) px = int2(window.xy) + int2(id.xy) * 4 + int2((uint)screen.w & 3u, ((uint)screen.w >> 2) & 3u);
    if (px.x >= (int)window.z - 2 || px.y >= (int)window.w - 2) return;
    float d = fog_depth(px, ms);
    const float3 cw = float3(v2w0.w, v2w1.w, v2w2.w);
    float3 pw = d > 0.0 ? view_to_world(fog_view_pos(px, d)) : view_to_world(fog_view_pos(px, screen.z / vol.w));
    float3 wh;
    const bool hit_water = fog_water_hit(cw, pw, wh);
    float up_dot = 1.0;
    if (hit_water) {
        pw = wh;
    } else {
        if (d <= 0.0) return;
        float3 p = fog_view_pos(px, d);
        float dr = fog_depth(px + int2(2, 0), ms), dd = fog_depth(px + int2(0, 2), ms);
        if (dr <= 0.0 || dd <= 0.0) return;
        float3 pr = fog_view_pos(px + int2(2, 0), dr), pd = fog_view_pos(px + int2(0, 2), dd);
        if (abs(pr.z - p.z) > 0.04 * p.z || abs(pd.z - p.z) > 0.04 * p.z) return;
        float3 n = normalize(cross(pd - p, pr - p));
        if (dot(n, p) > 0.0) n = -n;
        up_dot = dot(n, fog_up());
    }
    int2 wc = (int2)floor(pw.xz / lf_map.x);
    int2 rel = wc - int2(lf_org.xy);
    const int N = (int)lf_map.y;
    if (any(rel < 0) || any(rel >= N) || fog_deck_backdrop(pw.y) >= 1.0) return;
    const int2 ct = fog_mod(wc, N);
    if (up_dot >= 0.82) {                                // floors and gentle slopes: minimum floor height
        RWTexture2D<uint> acc = ResourceDescriptorHeap[lf_u0.x];
        uint enc = (uint)clamp((pw.y - lf_map.w) * 32.0 + 1048576.0, 1.0, 2097150.0);
        // Most pixels of a cell see the same floor, and thousands of them queue on the cell's one word: the atomic was 0.2-0.4 ms of a
        // 4K frame. A plain read first: where the cell already holds a height as low, the atomic would change nothing and is left out
        // (the value only ever falls within a frame, so a stale read can only cost the atomic it would have cost anyway).
        if (acc[ct] <= enc) return;
        InterlockedMin(acc[ct], enc);
    } else if (up_dot < 0.72 && up_dot > -0.35) {        // walls, pillars, cliffs, statues and crates: ground-zone obstacles for flow & hugging
        if (lf_floor.y > 0.5 && (pw.y < lf_floor.x - 10.0 || pw.y > lf_floor.x + 18.0)) return;
        RWTexture2D<float4> wall_acc = ResourceDescriptorHeap[lf_u0.w];
        if (wall_acc[ct].x < 0.5) wall_acc[ct] = float4(1.0, 0.0, 0.0, pw.y - lf_map.w);
    }
}
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogSplat(uint3 id : SV_DispatchThreadID) { fog_splat(id, false); }
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogSplatMS(uint3 id : SV_DispatchThreadID) { fog_splat(id, true); }

// ---------------------------------------------------------------- top-down map passes (pc.x: 0 clear, 1 merge, 2..5 min x / min z / max x / max z, 6 result)
// Height textures hold (height - base, valid). The level texture holds (level * confidence, confidence, candidate, candidate valid).
[RootSignature(RSF)]
[numthreads(8, 8, 1)]
void CSFogMap(uint3 id : SV_DispatchThreadID) {
    const int N = (int)lf_map.y;
    if ((int)id.x >= N || (int)id.y >= N) return;
    const int2 t = int2(id.xy);
    const int2 org = int2(lf_org.xy), org_prev = int2(lf_org.zw);
    const int2 wc = org + fog_mod(t - org, N);                 // the world cell this texel holds now
    const bool entered = lf.w > 0.5 || any(wc != org_prev + fog_mod(t - org_prev, N));
    const uint op = pc.x;
    if (op == 0u) {
        RWTexture2D<uint> acc = ResourceDescriptorHeap[lf_u0.x];
        RWTexture2D<float4> wall_acc = ResourceDescriptorHeap[lf_u0.w];
        acc[t] = 0xFFFFFFFFu;
        wall_acc[t] = float4(0, 0, 0, 0);
        return;
    }
    if (op == 1u) {
        RWTexture2D<uint> acc = ResourceDescriptorHeap[lf_u0.x];
        RWTexture2D<float4> cand = ResourceDescriptorHeap[lf_u0.y];
        RWTexture2D<float4> wall_acc = ResourceDescriptorHeap[lf_u0.w];
        RWTexture2D<float4> dst = ResourceDescriptorHeap[pc.w];
        float4 c = entered ? float4(0, 0, 0, 0) : cand[t];
        uint a = acc[t];
        acc[t] = 0xFFFFFFFFu;
        float4 wh = wall_acc[t];
        if (a != 0xFFFFFFFFu) {
            float h = ((float)a - 1048576.0) / 32.0;
            // Ease downward smoothly (no single-frame snap on a stray depth sliver), and only ease upward gently for small
            // differences so a bridge or roof occluding a known lower floor never pulls the ground level up onto it.
            if (c.y > 0.5) {
                if (h < c.x) c.x = lerp(c.x, h, 0.25);
                else if (h - c.x < 3.5) c.x = lerp(c.x, h, 0.008);
            } else {
                c.x = h;
            }
            c.y = 1.0;
        }
        // temporal wall/pillar occupancy in c.z: locks quickly onto vertical surfaces intersecting the ground fog, persists across
        // the 4x4 subsampled splat cycle, and decays smoothly when doors open or obstacles move
        const bool wall_hit = wh.x > 0.5 && (c.y < 0.5 || (wh.w > c.x + 0.35 && wh.w < c.x + 16.0));
        if (entered) c.z = wall_hit ? 1.0 : 0.0;
        else if (wall_hit) c.z = lerp(c.z, 1.0, 0.25);
        else c.z *= (a != 0xFFFFFFFFu) ? 0.92 : 0.97;
        cand[t] = c;
        dst[t] = float4(c.x, c.y, 0, 0);
        return;
    }
    if (op <= 5u) {
        RWTexture2D<float4> src = ResourceDescriptorHeap[pc.z];
        RWTexture2D<float4> dst = ResourceDescriptorHeap[pc.w];
        const bool is_min = op <= 3u;
        const int2 axis = (op & 1u) != 0u ? int2(0, 1) : int2(1, 0);
        const int r = (int)pc.y;
        float m = is_min ? 1e9 : -1e9;
        bool any_valid = false;
        for (int k = -r; k <= r; ++k) {
            int2 w = wc + axis * k;
            if (any(w < org) || any(w >= org + N)) continue;
            float4 v = src[fog_mod(w, N)];
            if (v.y < 0.5) continue;
            m = is_min ? min(m, v.x) : max(m, v.x);
            any_valid = true;
        }
        dst[t] = any_valid ? float4(m, 1, 0, 0) : float4(0, 0, 0, 0);
        return;
    }
    {   // result: blur of the envelope, eased over time; also smooths wall/pillar occupancy and detects steep ledges into b/a
        RWTexture2D<float4> src = ResourceDescriptorHeap[pc.z];
        RWTexture2D<float4> cand = ResourceDescriptorHeap[lf_u0.y];
        RWTexture2D<float4> wall_acc = ResourceDescriptorHeap[lf_u0.w];
        RWTexture2D<float4> level = ResourceDescriptorHeap[lf_u1.x];
        static const float k5[5] = {1.0, 4.0, 6.0, 4.0, 1.0};
        static const float k3[3] = {1.0, 2.0, 1.0};
        float2 sv[25];
        float sum = 0.0, wsum = 0.0;
        for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) {
            const int idx = (y + 2) * 5 + (x + 2);
            int2 w = wc + int2(x, y);
            if (any(w < org) || any(w >= org + N)) { sv[idx] = float2(0.0, 0.0); continue; }
            float2 v = src[fog_mod(w, N)].xy;
            sv[idx] = v;
            if (v.y < 0.5) continue;
            float wt = k5[x + 2] * k5[y + 2];
            sum += v.x * wt; wsum += wt;
        }
        float4 prev = entered ? float4(0, 0, 0, 0) : level[t];
        float lvl = prev.y > 1e-3 ? prev.x / prev.y : 0.0, conf = prev.y;
        if (wsum > 0.0) {
            float target = sum / wsum;
            float k_lvl = 1.0 - exp(-max(lf.z, 0.008) * 3.5);
            lvl = conf > 0.5 ? lerp(lvl, target, k_lvl) : target;
            conf = 1.0;
        }
        // 5x5 Gaussian smooth of wall/pillar occupancy + 2-cell steep step/cliff proximity (gives CSFogFlow wide, smooth outward
        // wall normals so mist naturally curves around pillars, doorways and corners and banks gently up walls)
        float w_occ = 0.0, w_norm = 0.0, ledge = 0.0;
        float c_low = 1e9;
        for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) {
            int2 w = wc + int2(x, y);
            if (any(w < org) || any(w >= org + N)) continue;
            int2 wt_idx = fog_mod(w, N);
            float kw = k5[x + 2] * k5[y + 2];
            float4 cv = cand[wt_idx];
            w_occ += cv.z * kw;
            w_norm += kw;
            if (cv.y > 0.5) c_low = min(c_low, cv.x);
            if ((x != 0 || y != 0) && conf > 0.5) {
                float2 nv = sv[(y + 2) * 5 + (x + 2)];
                const float dist_w = (abs(x) <= 1 && abs(y) <= 1) ? 1.0 : 0.55;
                if (nv.y > 0.5 && nv.x > lvl + 0.85 && nv.x < lvl + 16.0)
                    ledge = max(ledge, saturate((nv.x - lvl - 0.85) * 0.38) * dist_w);
            }
        }
        float4 c = cand[t];
        // Never let morphological closing pull a real lower floor up onto an adjacent balcony, table or cliff plateau;
        // prefer the cell's own valid floor height so adjacent drop-offs never drag a raised platform's floor downward.
        const float c_ref = c.y > 0.5 ? c.x : c_low;
        if (wsum > 0.0 && c_ref < 1e8) {
            float raw_t = sum / wsum;
            float slack = lerp(0.90, 0.08, smoothstep(1.8, 3.0, raw_t - c_ref));
            float target_clamped = min(raw_t, c_ref + slack);
            // ... and the blur may not drag a floor that is part of the envelope (a platform, a ledge, a wide stair) down to a
            // lower floor beside it: the level sagged over the last cells of every platform and the mist cleared along its rim
            const float2 self_env = sv[12];
            if (c.y > 0.5 && self_env.y > 0.5 && self_env.x > c.x - 0.35)
                target_clamped = max(target_clamped, c.x - lerp(0.90, 0.08, smoothstep(1.8, 3.0, c.x - raw_t)));
            float k_lvl = 1.0 - exp(-max(lf.z, 0.008) * 3.5);
            float prev_lvl = prev.y > 1e-3 ? prev.x / prev.y : target_clamped;
            lvl = prev.y > 0.5 ? lerp(prev_lvl, target_clamped, k_lvl) : target_clamped;
        }
        float wall_smooth = w_norm > 0.0 ? w_occ / w_norm : 0.0;
        float wall_prox = saturate(max(wall_smooth, ledge * 0.60));
        // (confidence 1 where the cell saw a floor of its own, 0.6 where its level is only carried over from its neighbours: under a
        // wall, in a shaft, where the camera does not see the ground. fog_level_fit tells them apart: mist far under the level
        // needs a floor that was seen, or it hung as a veil on every wall that drops below the heroes' floor)
        const float conf_w = conf > 0.5 ? (c.y > 0.5 ? 1.0 : 0.6) : conf;
        level[t] = float4(lvl * conf_w, conf_w, wall_prox, c.z);
        wall_acc[t] = float4(0, 0, 0, 0);                        // ready for next frame's CSFogSplat
    }
}

// ---------------------------------------------------------------- flow field (wake of actors and blasts, sources, walls & terrain)
[RootSignature(RSF)]
[numthreads(8, 8, 1)]
void CSFogFlow(uint3 id : SV_DispatchThreadID) {
    const int N = (int)lf_map.y;
    if ((int)id.x >= N || (int)id.y >= N) return;
    const int2 t = int2(id.xy);
    const int2 org = int2(lf_org.xy), org_prev = int2(lf_org.zw);
    const int2 wc = org + fog_mod(t - org, N);
    const bool entered = lf.w > 0.5 || any(wc != org_prev + fog_mod(t - org_prev, N));
    RWTexture2D<float4> cur = ResourceDescriptorHeap[lf_u1.z];
    Texture2D<float4> prev = ResourceDescriptorHeap[lf_u2.x];
    Texture2D<float4> lv_tex = ResourceDescriptorHeap[lf_u1.y];
    const float cell = lf_map.x, dt = lf.z;
    const float2 X = (float2(wc) + 0.5) * cell;
    const float2 uv = (float2(wc) + 0.5) * lf_map.z;
    const float tx = lf_map.z;
    // environment geometry from fog_level: floor height slope/concavity (pits, stairs) and wall/pillar occupancy
    const float4 lv0 = lv_tex.SampleLevel(s_wrap, uv, 0);
    const float4 lvl = lv_tex.SampleLevel(s_wrap, uv + float2(-tx, 0), 0), lvr = lv_tex.SampleLevel(s_wrap, uv + float2(tx, 0), 0);
    const float4 lvd = lv_tex.SampleLevel(s_wrap, uv + float2(0, -tx), 0), lvu = lv_tex.SampleLevel(s_wrap, uv + float2(0, tx), 0);
    // (mist pass: the map takes every steep surface for a wall, a hero or a monster too. Round a body that moves the walls do not
    // count: it blocked its own wake, and the mist never answered anyone)
    const uint na = min((uint)lf_counts.x, 8u);
    float act_near = 0.0;
    for (uint a0 = 0; a0 < na; ++a0) {
        const float4 p0 = lf_actor[a0 * 2];
        const float2 d0 = X - p0.xz;
        const float r0 = max(p0.w, 0.4) * 1.15;
        act_near = max(act_near, exp(-dot(d0, d0) / (r0 * r0)));
    }
    const float wall_here = saturate(lv0.b) * (1.0 - act_near), wall_raw = saturate(lv0.a) * (1.0 - act_near);
    const float2 wall_grad = float2(saturate(lvr.b) - saturate(lvl.b), saturate(lvu.b) - saturate(lvd.b)) / (2.0 * cell);
    const float wall_mag = length(wall_grad);
    const float2 wn = wall_mag > 1e-3 ? -wall_grad / wall_mag : float2(0.0, 0.0);    // outward wall normal (into the room)
    const bool h_ok = lv0.g > 0.4;
    const float H0 = h_ok ? lv0.r / lv0.g : 0.0;
    const float Hl = (h_ok && lvl.g > 0.4 && abs(lvl.r / lvl.g - H0) < 6.0) ? lvl.r / lvl.g : H0;
    const float Hr = (h_ok && lvr.g > 0.4 && abs(lvr.r / lvr.g - H0) < 6.0) ? lvr.r / lvr.g : H0;
    const float Hd = (h_ok && lvd.g > 0.4 && abs(lvd.r / lvd.g - H0) < 6.0) ? lvd.r / lvd.g : H0;
    const float Hu = (h_ok && lvu.g > 0.4 && abs(lvu.r / lvu.g - H0) < 6.0) ? lvu.r / lvu.g : H0;
    const float h_lap = Hl + Hr + Hd + Hu - 4.0 * H0;                                // > 0 in sunken pits/trenches/stairs
    // what the sources & terrain basins feed: the amount the mist rests at (pools gently deeper in sunken pits and trenches)
    // (mist pass: ... and thicker against walls, in corners and along the foot of ledges, where the air stands still; the excess
    // spreads a few units into the room as the amount diffuses, so rooms are mistier along their edges than across their middle)
    // ... and the shape of the level a few units round the cell decides the rest: ground that lies lower than the ground round it
    // (the foot of a stair, a trench, a dip in the terrain) holds more mist and ground that stands over it (a platform, a mound,
    // the head of a stair) less; a place with walls round it (a corridor, an alcove, a corner) holds more than the middle of an
    // open floor. The mist is laid out by the level, not only by a drifting noise
    float rel = 0.0, rel_n = 0.0, enc = 0.0;
    [unroll] for (int k8 = 0; k8 < 8; ++k8) {
        const float a8 = k8 * 0.785398;
        const float4 s8 = lv_tex.SampleLevel(s_wrap, uv + float2(cos(a8), sin(a8)) * ((k8 & 1) ? 6.5 : 4.0) * tx, 0);
        enc += saturate(s8.b * 1.5);
        if (h_ok && s8.g > 0.4) { rel += clamp(s8.r / s8.g - H0, -3.0, 3.0); rel_n += 1.0; }
    }
    enc *= 0.125;
    rel = rel_n > 0.5 ? rel / rel_n : 0.0;
    float target = 0.90 + clamp(h_lap * 0.20, -0.10, 0.50) + clamp(rel * 0.24, -0.26, 0.50) + lf_body.z * (0.8 * wall_here + 1.3 * enc);
    const uint ns = min((uint)lf_counts.z, 16u);
    for (uint s = 0; s < ns; ++s) {
        float4 a = lf_src[s * 2], b = lf_src[s * 2 + 1];
        float2 d = X - a.xz;
        float r2 = max(a.w * a.w, 1e-3);
        target += b.x * exp(-dot(d, d) / r2);
    }
    target = max(target, 0.52);      // clear zones thin softly, never punching empty holes in the mist
    if (entered) { cur[t] = float4(0, 0, target, 0); return; }
    const float w_spd = clamp(lf_dbg.w > 0.0 ? lf_dbg.w : 0.25, 0.10, 0.80);
    const float shelter = 1.0 - 0.80 * wall_here;
    const float2 wind_v = lf_wind.xy * (w_spd * 0.16 * shelter);
    float4 f0 = prev.SampleLevel(s_wrap, uv, 0);
    const float2 uv_back = uv - (f0.xy * 0.45 + wind_v) * dt / cell * tx;
    const float wall_back = lv_tex.SampleLevel(s_wrap, uv_back, 0).a;
    // (the cells a body has just left still read as wall for half a second: what it stirred there marks them as open)
    const float stirred = saturate(f0.w * 5.0);
    float4 f = lerp(prev.SampleLevel(s_wrap, uv_back, 0), f0, saturate(max(wall_back, wall_raw) * 1.8) * (1.0 - stirred));
    float4 fl = prev.SampleLevel(s_wrap, uv + float2(-tx, 0), 0), fr = prev.SampleLevel(s_wrap, uv + float2(tx, 0), 0);
    float4 fd = prev.SampleLevel(s_wrap, uv + float2(0, -tx), 0), fu = prev.SampleLevel(s_wrap, uv + float2(0, tx), 0);
    float2 v = f.xy;
    float rho = f.z, stir = f.w;
    const float2 grad = float2(fr.z - fl.z, fu.z - fd.z) / (2.0 * cell);
    const float4 lap = fl + fr + fd + fu - 4.0 * f0;
    // slow, viscous mist-cloud diffusion (no shallow-water wave bounce, no Karman vortex spin, no wall tangential jets)
    v += lap.xy * min(0.24, 3.2 * dt);
    rho += lap.z * min(0.22, 2.0 * dt);
    v -= grad * (0.28 * cell * dt);
    if (wall_mag > 1e-3) {
        const float v_into = max(-dot(v, wn), 0.0);
        v += wn * (v_into * saturate(wall_here * 1.4));
    }
    const float wall_damp = saturate(wall_here * 0.85 + wall_raw * 1.5) * (1.0 - stirred);
    v *= (1.0 - 0.60 * wall_damp * saturate(dt * 8.0));
    v *= exp(-dt / 2.6);
    rho = lerp(rho, target, 1.0 - exp(-dt / 5.5));
    stir *= exp(-dt / 3.8);
    const float open_cell = 1.0 - saturate(wall_raw * 1.5);
    for (uint a = 0; a < na; ++a) {
        float4 pr = lf_actor[a * 2], vs = lf_actor[a * 2 + 1];
        float2 d = X - pr.xz;
        float r = max(pr.w, 0.4) * 1.15;
        float d2 = dot(d, d) / (r * r);
        if (d2 > 4.5) continue;
        float wall_mid = lv_tex.SampleLevel(s_wrap, (X + pr.xz) * (0.5 / cell * tx), 0).a;
        float occ = lerp(open_cell * (1.0 - saturate(wall_mid * 1.6)), 1.0, exp(-d2 * 0.6));   // (its own body is no wall to it)
        if (occ <= 0.02) continue;
        float w = exp(-d2) * occ;
        float ring = w * d2 * 1.35;
        float speed = min(length(vs.xz), 6.5);
        float2 out_dir = d / max(length(d), 1e-3);
        // Mist yields to whoever wades through it: it is drawn along behind them, pushed aside before them and slips back past
        // their flanks (the three together curl the wisps into the wake), it thins where they run and closes again over a few
        // seconds, and what they kick up stands a little taller behind them. Soft and slow: no bow wave, no hole that follows a hero
        const float side = speed > 0.05 ? abs(out_dir.x * vs.z - out_dir.y * vs.x) / max(length(vs.xz), 1e-3) : 0.0;
        float2 target_v = vs.xz * (0.26 * w - 0.12 * ring * side * side) + out_dir * (speed * 0.10 * ring);
        v += (target_v - v) * saturate(w * vs.w * dt * 7.0);
        float thin_to = max(target * lerp(0.80, 0.55, saturate(speed * 0.25)), 0.42);
        rho = lerp(rho, thin_to, saturate(w * vs.w * dt * (0.80 + speed * 0.45)));
        // (what leaves their path gathers beside it: the mist parts, it does not vanish)
        rho += ring * side * vs.w * dt * speed * 0.10;
        stir += speed * w * vs.w * dt * 0.30;
    }
    const uint nb = min((uint)lf_counts.y, 4u);
    for (uint b = 0; b < nb; ++b) {
        float4 pr = lf_blast[b * 2], sa = lf_blast[b * 2 + 1];
        float2 d = X - pr.xz;
        float dist = length(d);
        float R = max(pr.w, 0.5);
        if (dist > R * 2.2) continue;
        float wall_mid = lv_tex.SampleLevel(s_wrap, (X + pr.xz) * (0.5 / cell * tx), 0).a;
        float occ = open_cell * (1.0 - saturate(wall_mid * 1.6));
        if (occ <= 0.02) continue;
        float front = R * (0.30 + 0.75 * sa.y);
        float ring = exp(-((dist - front) * (dist - front)) / (0.32 * R * R)) * occ;
        float core = exp(-dist * dist / (front * front + 0.25)) * occ;
        float fade = (1.0 - sa.y) * (1.0 - sa.y);
        v += d / max(dist, 1e-3) * (ring * sa.x * fade * R * 1.15 * dt);
        rho = lerp(rho, max(target * 0.52, 0.38), saturate(core * sa.x * fade * dt * 1.5));
        stir += ring * sa.x * fade * dt * 0.22;
    }
    if (!all(isfinite(float4(v, rho, stir)))) { v = float2(0.0, 0.0); rho = target; stir = 0.0; }    // a non-finite cell would spread through the map for ever
    float vl = length(v);
    if (vl > 2.0) v *= 2.0 / vl;
    cur[t] = float4(v, clamp(rho, 0.38, 1.65), min(stir, 0.5));
}

// ---------------------------------------------------------------- air density
// extinction per game unit of the air at a world position (z0..z1 = its slice, for the authored fog's optical depth)
float fog_air_density(float3 pw, float z0, float z1) {
    float sigma = 0.0;
    if (fogc.w > 0.5) {      // the authored fog domain, the share the game has not already applied (rt_volume.hlsl, density_at)
        float f0 = min(fog_f(z0), 0.93), f1 = min(fog_f(z1), 0.93);
        sigma += 0.15 * max(0.0, -log((1.0 - f1) / (1.0 - f0))) / max(z1 - z0, 1e-3);
    }
    sigma += tune.w / ext.x;
    const float4 lv = fog_level_full(pw.xz);
    // Air keeps its large-scale height falloff outside the detailed ground map.
    const float h = pw.y - lerp(lf_floor.x, lv.x, lv.y);
    const float fall = lerp(0.30, 1.0, exp(-max(h, 0.0) / max(lf_air.y, 0.5)));     // thicker low; never empty higher up
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    const float3 q = pw * lf_scale.x - lf_off_air.xyz;
    // calm, seamless 3D atmospheric billows (decoupled from ground wakes so coarse froxels never swirl across walls)
    const float4 n0 = nz.SampleLevel(s_wrap, q + float3(0.0, lf_off_ev.x, 0.0), 0);
    const float3 warp = float3(n0.g - 0.5, (n0.b - 0.5) * 0.5, n0.a - 0.5) * 0.12;
    float n = 0.62 * n0.r +
              0.38 * nz.SampleLevel(s_wrap, (q + warp) * 2.0 + float3(0.37, -lf_off_ev.x, 0.61), 0).b;
    if (lf_cap.w > 2.5) n = n * 0.82 + 0.18 * nz.SampleLevel(s_wrap, (q + warp * 1.3) * 4.0 + float3(0.11, 2.0 * lf_off_ev.x, 0.83), 0).a;
    float shaped = saturate((n - 0.50) * (lf_air.z * 0.82) + 0.5);
    sigma *= lf_air.x * fall * (lf_day.w + (2.0 - lf_day.w) * shaped);      // (art pass 3: the floor between the banks per realm, 0.10; clouds 0)
    // local sources: a dome of haze over each, breathing with the noise
    const uint ns = min((uint)lf_counts.z, 16u);
    for (uint s = 0; s < ns; ++s) {
        float4 a = lf_src[s * 2], b = lf_src[s * 2 + 1];
        if (b.y <= 0.0) continue;
        float3 d = pw - (a.xyz + float3(0.0, a.w * 0.7, 0.0));
        d.y *= 0.7;
        const float r2 = max(a.w * a.w, 1e-3);
        const float d2 = dot(d, d);
        if (d2 > 9.0 * r2) continue;
        sigma += b.y * lf_air.w * exp(-d2 / r2) * (0.35 + 1.3 * shaped) / ext.x;
    }
    return sigma * tune.x;
}

// visibility towards a light from the depth buffer (frames without a ray-traced scene): a short march, thick occluders
float fog_vis_depth(float3 o, float3 d, float reach, float n0, bool ms) {
    // art pass: 8 steps (was 5), so a wall one or two units thick between a froxel and a lamp in the next room is found more
    // often (a light behind a wall glowed into the fog on this side without ray tracing)
    const uint steps = 8;
    const float thick = max(ext.x * 0.08, o.z * 0.05);
    for (uint i = 0; i < steps; ++i) {
        float3 sp = o + d * (reach * (i + n0) / steps);
        if (sp.z <= vol.z) break;
        int2 q = int2(floor(project_to(sp, viewp) + jit.xy));
        if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) break;
        float sd = fog_depth(q, ms);
        if (sd <= 0.0) continue;
        float diff = sp.z - screen.z / sd;
        if (diff > max(sp.z * 0.012, 0.15) && diff < thick) return 0.0;
    }
    return 1.0;
}

// Visibility towards a light through the ray-traced scene, opaque geometry only. The fog's samples sit just above the visible
// surfaces, so rays towards lights that lie in a sheet of cutout geometry (a lava field, a flame card) skim along it: with the
// alpha test of trace_visibility() they cost 20 ms a frame in the Underworld (0.1 ms elsewhere). Cutouts cast no shadow in fog.
float fog_trace_opaque(float3 o, float3 d, float tmax) {
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_NON_OPAQUE> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, 0xFF, r);
    q.Proceed();
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}

// ---------------------------------------------------------------- inject and accumulate
void fog_inject(uint3 id, bool rt, bool ms) {
    const uint W = (uint)grid.x, H = (uint)grid.y, D = (uint)vol.y;
    if (id.x >= W || id.y >= H || id.z >= D) return;
    Texture3D<float4> hist_prev = ResourceDescriptorHeap[u0.x + kVolSrvOff];
    RWTexture3D<float4> hist_cur = ResourceDescriptorHeap[u0.y];
    const float frame = screen.w;
    const float z0 = slice_z(id.z), z1 = slice_z(id.z + 1.0);
    const uint cell = hash(id.x * 73856093u ^ id.y * 19349663u ^ id.z * 83492791u);
    // blue noise across the columns, decorrelated between slices, stepped through a low-discrepancy sequence in time
    const int2 bp = int2(id.xy) + int2(id.z * 7u, id.z * 13u);
    const float3 j0 = float3(fog_bn(bp), fog_bn(bp + int2(17, 41)), fog_bn(bp + int2(37, 11)));
    const uint samples = max((uint)lf.y, 1u);
    float4 now = 0.0;
    for (uint si = 0; si < samples; ++si) {
        float3 j = frac(j0 + (frame + si * 7.0) * float3(0.8191725, 0.6710436, 0.5497004));
        float2 uv = (float2(id.xy) + j.xy) * grid.zw;
        float2 pix = lerp(window.xy, window.zw, uv);
        float z = z0 * pow(z1 / z0, j.z);
        // never behind the visible surface: light is taken where the fog can be seen, and nothing leaks from behind a wall
        float ds = fog_depth(clamp(int2(pix + jit.xy), int2(window.xy), int2(window.zw) - 1), ms);
        if (ds > 0.0) z = min(z, screen.z / ds * 0.985);
        float3 p = pos_at(pix, z);
        float3 pw = view_to_world(p);
        float3 ray = normalize(p);
        float sigma = fog_air_density(pw, z0, z1);

        // art pass: one light ray per sample, its light picked by a weighted reservoir as the candidates go by (each with
        // probability = its share of the summed brightness, as the old two-pass pick over 25-entry arrays, which spilled to scratch
        // memory and made the froxel pass ALU-bound)
        uint seed = hash(cell ^ (((uint)frame + si * 977u) * 2654435761u));
        float wsum = 0.0, pick_w = 0.0, pick_reach = 0.0;
        float3 pick_c = 0.0, pick_dir = 0.0;
        bool pick_key = false;
        {   // the key light at the level the lighting mood leaves the authored fog colour (the game's key light lights the
            // characters at full strength under every mood; the world, and so the fog in it, is darker), and never brighter in
            // the fog than the world round it shows it to be: the world is lit by baked light, not by this light, and a moonlit
            // veil over a dark arena floor would lift the dark to grey. Shafts stay where the picture is lit.
            float3 c = key.rgb * (fog_phase(dot(ray, light_dir.xyz), min(tune.z + 0.10, 0.78)) * lf_wind.z);
            const float bound = lf_tint.z * lum(fog_scene_colour(uv)) / max(tune.y * lf_tint.x * lum(look.rgb), 1e-3);
            c *= min(1.0, bound / max(lum(c), 1e-5));
            const float w = lum(c);
            if (w > 1e-6) { wsum = w; pick_w = w; pick_c = c; pick_dir = light_dir.xyz; pick_reach = key.w; pick_key = true; }
        }
        const uint nl = min((uint)misc.x, 24u);
        const float def_range = max(up_dir.w, 1.0) * 12.0;
        const float max_r = ext.x * 0.35, max_r_in = ext.x * 0.28;
        const float k2 = lf_glow.x * lf_glow.x;
        const float glow_lo = lf_glow.z * 0.2;
        for (uint i = 0; i < nl; ++i) {
            float4 pr = light_data[i * 3];
            float4 dk = light_data[i * 3 + 1];
            float4 ci = light_data[i * 3 + 2];
            if (dk.w > 0.5 || ci.w <= 0.0) continue;
            float3 delta = pr.xyz - p;
            const float base_r = pr.w > 0.0 ? pr.w : def_range;
            float range = min(base_r * lerp(0.8, 1.3, saturate(ci.w * 0.5)), max_r);
            const float dist2 = dot(delta, delta);
            if (dist2 <= 1e-6 || dist2 >= range * range) continue;
            const float inv_d = rsqrt(dist2);
            const float dist = dist2 * inv_d;
            const float3 l = delta * inv_d;
            const float x = dist / range;
            const float x2 = x * x;
            const float omx2 = 1.0 - x2;
            float fall = (omx2 * omx2) * (k2 / (x2 + k2)) * smoothstep(glow_lo, lf_glow.z, x) * lf_glow.y;
            float3 c = ci.rgb * (ci.w * fall * fog_phase(dot(ray, l), tune.z) * lf_wind.z);
            if (dk.x > 0.0) c *= dk.x;
            float peak = max(ci.r, max(ci.g, ci.b)), low = min(ci.r, min(ci.g, ci.b));
            c *= lerp(0.25, 1.0, saturate((1.0 - low / max(peak, 1e-3)) * 25.0));
            float reach = max(dist - min(range * 0.25, dist * 0.6), 1e-3);
            if (dist > min(base_r * 0.8, max_r_in)) reach = -reach;
            const float w = lum(c);
            if (w <= 1e-6) continue;
            wsum += w;
            if (rnd(seed) * wsum <= w) { pick_w = w; pick_c = c; pick_dir = l; pick_reach = reach; pick_key = false; }
        }
        float3 scatter = 0.0;
        if (wsum > 1e-5 && sigma > 0.0 && pick_w > 1e-6) {
            float3 d = pick_dir;
            if (pick_key) {
                float3 t, b; basis(d, t, b);
                float a = 2.0 * PI * rnd(seed), rr = sqrt(rnd(seed)) * light_dir.w;
                d = normalize(d + (t * cos(a) + b * sin(a)) * rr);
            }
            float vis;
            if (rt && pick_reach > 0.0) vis = fog_trace_opaque(p, d, pick_reach);
            else vis = fog_vis_depth(p, d, min(abs(pick_reach), ext.x * 0.5), rnd(seed), ms);
            scatter = pick_c * (wsum / pick_w) * vis;
        }
        // RT / depth-marched volumetric sun & moon god rays (god_rays = standard | high)
        float3 god_add = 0.0;
        if (gr_dir.w > 0.5) {
            float3 gd = gr_dir.xyz;
            float3 gt, gb; basis(gd, gt, gb);
            float ga = 2.0 * PI * rnd(seed), gr = sqrt(rnd(seed)) * (gr_dir.w > 1.5 ? 0.025 : 0.04);
            gd = normalize(gd + (gt * cos(ga) + gb * sin(ga)) * gr);
            float gvis = rt ? fog_trace_opaque(p, gd, max(key.w, ext.x * 1.4))
                            : fog_vis_depth(p, gd, min(max(key.w, ext.x * 0.8), ext.x * 0.9), rnd(seed), ms);
            if (gvis > 0.01) {
                // Keep shafts strongest in upper/mid air so pillars, arches & canopies carve crisp beams without lifting dark floors
                const float alt = lf_floor.y > 0.5 ? smoothstep(-0.8, 3.0, pw.y - lf_floor.x) : 1.0;
                const float depth_fade = smoothstep(vol.z * 1.2, vol.z * 3.5, z) * (1.0 - smoothstep(ext.x * 1.6, vol.w, z));
                const float phase = lerp(fog_phase(dot(ray, gr_dir.xyz), gr_col.w), 0.55, 0.26);
                const float mote = 0.62 + 0.68 * vnoise(pw * (6.5 / max(ext.x, 12.0)) + float3(bank.w * 0.03, -bank.w * 0.015, bank.w * 0.025));
                const float shaft_sigma = max(sigma * 0.85, 0.24 / max(ext.x, 12.0));
                god_add = gr_col.rgb * (gvis * phase * alt * depth_fade * mote * shaft_sigma);
            }
        }
        // only the lights here: the ambient light (the picture round the froxel) is added per pixel in the apply pass, so the
        // lights' glow and the ambient veil take separate limits (a torch may glow in the haze, the haze may not lift the dark)
        now += float4(scatter * look.rgb * (tune.y * lf_tint.x) * sigma + god_add, sigma * look.w);
    }
    now /= samples;
    float4 outv = now;
    if (((uint)misc.y & 1u) != 0u) {
        // Reproject the centre of the logarithmic cell. Following its random lighting
        // sample diffused bright shafts into adjacent columns even with a static camera.
        const float2 mid = lerp(window.xy, window.zw, (float2(id.xy) + 0.5) * grid.zw);
        float3 p = pos_at(mid, sqrt(z0 * z1));
        float3 pp = float3(dot(c2p0.xyz, p) + c2p0.w, dot(c2p1.xyz, p) + c2p1.w, dot(c2p2.xyz, p) + c2p2.w);
        if (pp.z > lf_range.y) {
            float2 pxp = project_to(pp, viewp_prev);
            float2 uvp = (pxp - window.xy) / (window.zw - window.xy);
            float kp = lf_range.z * log2(pp.z / lf_range.y);
            float3 g = float3(uvp * grid.xy - 0.5, kp - 0.5);
            if (all(g > -0.5) && g.x < grid.x - 0.5 && g.y < grid.y - 0.5 && g.z < vol.y - 0.5) {
                const float3 sc = clamp(g, 0.0, float3((float)(W - 1u), (float)(H - 1u), (float)(D - 1u))) + 0.5;
                float4 h = hist_prev.SampleLevel(s_clamp, sc * kVolInvMax, 0);
                if (!all(isfinite(h))) h = now;       // a non-finite history texel would be blended into every later frame
                // colour-aware responsiveness: fast spell lights (e.g. blue/green magic over orange torchlight) react cleanly without ghosting
                float dl = length(now.rgb - h.rgb) / (lum(now.rgb) + lum(h.rgb) + 0.01);
                float alpha = clamp(0.035 + 0.45 * saturate(dl * 1.4 - 0.45), 0.035, 0.55);
                outv = lerp(h, now, alpha);
            }
        }
    }
    hist_cur[id] = outv;
}
[RootSignature(RSFR)] [numthreads(4, 4, 4)] void CSFogInject(uint3 id : SV_DispatchThreadID) { fog_inject(id, true, false); }
[RootSignature(RSF)] [numthreads(4, 4, 4)] void CSFogInjectSS(uint3 id : SV_DispatchThreadID) { fog_inject(id, false, false); }
[RootSignature(RSF)] [numthreads(4, 4, 4)] void CSFogInjectSSMS(uint3 id : SV_DispatchThreadID) { fog_inject(id, false, true); }

// ---------------------------------------------------------------- integrate (as CSVolIntegrate, any depth buffer)
void fog_integrate(uint3 id, bool ms) {
    const uint W = (uint)grid.x, H = (uint)grid.y, D = (uint)vol.y;
    if (id.x >= W || id.y >= H) return;
    Texture3D<float4> hist_cur = ResourceDescriptorHeap[u0.y + kVolSrvOff];
    RWTexture3D<float4> integ = ResourceDescriptorHeap[u0.z];
    RWTexture2D<float> coldepth = ResourceDescriptorHeap[u0.w];
    float2 uvc = (float2(id.xy) + 0.5) * grid.zw;
    float2 pix = lerp(window.xy, window.zw, uvc);
    float rl = length(pos_at(pix, 1.0));
    float3 acc = 0.0;
    float T = 1.0;
    const float z_ratio = pow(vol.w / vol.z, 1.0 / vol.y);
    float z0 = vol.z;
    for (uint k = 0; k < D; ++k) {
        float4 h = hist_cur.Load(int4(id.xy, k, 0));
        const float z1 = (k + 1u == D) ? vol.w : z0 * z_ratio;
        float len = (z1 - z0) * rl;
        z0 = z1;
        float sigma = max(h.a, 0.0);
        float Tk = exp(-sigma * len);
        float3 s = max(h.rgb, 0.0) * (sigma > 1e-6 ? (1.0 - Tk) / sigma : len);
        acc += T * s;
        T *= Tk;
        integ[uint3(id.xy, k)] = float4(acc, T);
    }
    float cell_w = (window.z - window.x) * grid.z, cell_h = (window.w - window.y) * grid.w;
    float nearest = 1e9;
    [unroll] for (int s = 0; s < 5; ++s) {
        float2 o = s == 4 ? float2(0, 0) : float2(s & 1 ? 0.5 : -0.5, s & 2 ? 0.5 : -0.5);
        int2 q = clamp(int2(pix + o * float2(cell_w, cell_h)), int2(window.xy), int2(window.zw) - 1);
        float d = fog_depth(q, ms);
        nearest = min(nearest, d > 0.0 ? screen.z / d : 1e9);
    }
    coldepth[id.xy] = min(nearest, 1e6);
}
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogIntegrate(uint3 id : SV_DispatchThreadID) { fog_integrate(id, false); }
[RootSignature(RSF)] [numthreads(8, 8, 1)] void CSFogIntegrateMS(uint3 id : SV_DispatchThreadID) { fog_integrate(id, true); }

// ---------------------------------------------------------------- apply
// light the fog near a pixel's surface receives (per unit of density): the froxels around its depth
float3 fog_light_lookup(float2 pix, float zq) {
    Texture3D<float4> hist = ResourceDescriptorHeap[u0.y + kVolSrvOff];
    Texture2D<float> coldepth = ResourceDescriptorHeap[u0.w + kVolSrvOff];
    const int W = (int)grid.x, H = (int)grid.y, D = (int)vol.y;
    zq = clamp(zq, vol.z, vol.w);
    float t = vol.y * log2(zq / vol.z) / log2(vol.w / vol.z);
    const float tz = (clamp(t - 0.5, 0.0, (float)(D - 1)) + 0.5) * kVolInvMax.z;
    float2 g = (pix - window.xy) / (window.zw - window.xy) * grid.xy - 0.5;
    int2 b = (int2)floor(g);
    float2 f = g - b;
    float4 acc = 0.0;
    const float inv_zq = 1.0 / max(zq, 1e-3);
    [unroll] for (int c = 0; c < 4; ++c) {
        int2 o = int2(c & 1, c >> 1);
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        int2 q = clamp(b + o, int2(0, 0), int2(W - 1, H - 1));
        float r = saturate(max(coldepth.Load(int3(q, 0)), 1e-3) * inv_zq);
        r *= r; r *= r; r *= r;
        w *= max(r, 0.02);
        acc += hist.SampleLevel(s_clamp, float3((float2(q) + 0.5) * kVolInvMax.xy, tz), 0) * w;
    }
    return max(acc.rgb, 0.0) / max(acc.a, 1e-7) * look.w;
}

// The four froxel columns round a pixel and their weights (bilinear x the depth test against the column's nearest surface):
// the same for the air (volume_lookup, rt_volume.hlsl) and for the light near the surface (fog_light_lookup), so the apply
// pass works them out once
struct FogCols { int2 q[4]; float w[4]; float2 uv_hw; bool hw_ok; };
FogCols fog_columns(float2 pix, float zq) {
    Texture2D<float> coldepth = ResourceDescriptorHeap[u0.w + kVolSrvOff];
    const int W = (int)grid.x, H = (int)grid.y;
    zq = clamp(zq, vol.z, vol.w);
    float2 g = (pix - window.xy) / (window.zw - window.xy) * grid.xy - 0.5;
    int2 b = (int2)floor(g);
    float2 f = g - b;
    const float inv_zq = 1.0 / max(zq, 1e-3);
    FogCols c;
    c.uv_hw = (g + 0.5) * kVolInvMax.xy;
    bool hw_ok = b.x >= 0 && b.y >= 0 && b.x + 1 < W && b.y + 1 < H;
    [unroll] for (int k = 0; k < 4; ++k) {
        int2 o = int2(k & 1, k >> 1);
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        int2 q = clamp(b + o, int2(0, 0), int2(W - 1, H - 1));
        float cd = coldepth.Load(int3(q, 0));
        hw_ok = hw_ok && (cd >= zq);
        float r = saturate(max(cd, 1e-3) * inv_zq);
        r *= r; r *= r; r *= r;
        c.q[k] = q; c.w[k] = w * max(r, 0.02);
    }
    c.hw_ok = hw_ok;
    return c;
}
// volume_lookup (rt_volume.hlsl) over those columns (t = precomputed slice coordinate in 0..D)
float4 fog_volume_lookup(FogCols cols, float t) {
    Texture3D<float4> integ = ResourceDescriptorHeap[u0.z + kVolSrvOff];
    const int D = (int)vol.y;
    int m0 = min((int)floor(t), D - 1);
    const float tz = min(t - 0.5, (float)D - 0.5) * kVolInvMax.z;
    if (cols.hw_ok && m0 > 0) {
        return integ.SampleLevel(s_clamp, float3(cols.uv_hw, tz), 0);
    }
    float fz = t - m0;
    float4 acc = 0.0;
    float wsum = 0.0;
    [unroll] for (int c = 0; c < 4; ++c) {
        float4 v = m0 == 0 ? lerp(float4(0, 0, 0, 1), integ.Load(int4(cols.q[c], 0, 0)), fz)
                           : integ.SampleLevel(s_clamp, float3((float2(cols.q[c]) + 0.5) * kVolInvMax.xy, tz), 0);
        acc += v * cols.w[c];
        wsum += cols.w[c];
    }
    return acc / max(wsum, 1e-4);
}
// fog_light_lookup over those columns (t = precomputed slice coordinate in 0..D)
float3 fog_light_lookup_c(FogCols cols, float t) {
    Texture3D<float4> hist = ResourceDescriptorHeap[u0.y + kVolSrvOff];
    const int D = (int)vol.y;
    const float tz = (clamp(t - 0.5, 0.0, (float)(D - 1)) + 0.5) * kVolInvMax.z;
    float4 acc = 0.0;
    if (cols.hw_ok) {
        acc = hist.SampleLevel(s_clamp, float3(cols.uv_hw, tz), 0);
    } else {
        [unroll] for (int c = 0; c < 4; ++c) {
            acc += hist.SampleLevel(s_clamp, float3((float2(cols.q[c]) + 0.5) * kVolInvMax.xy, tz), 0) * cols.w[c];
        }
    }
    return max(acc.rgb, 0.0) / max(acc.a, 1e-7) * look.w;
}

// ---------------------------------------------------------------- the mist body (mist pass, 2026-12-07)
// The ground mist is a volume, not a slab with a top. Its density falls off with the height h over the ground level under each
// point: exp(-h / hs) over the level, exp(h / hp) under it (pits, trenches and stairwells the ground level bridges stay filled;
// deep under the level it thins out, so nothing clings to a cliff face). The optical depth of that profile along the view ray
// from a surface towards the eye has a closed form, so a wall, a pillar, a crate or a hero standing in the mist is veiled by
// exactly the mist in front of it: most at the foot, less and less upwards, with no line where the mist meets it and no cut-out
// round it. The samples of the march are laid so each stands for the same share of that depth (the profile is the sampling
// density): a handful of them shape it with noise, the flow field and the ground level under each sample.
float fog_body_mass(float h, float hs, float hp) { return h >= 0.0 ? hs * exp(-h / hs) : hs + hp * (1.0 - exp(h / hp)); }   // the profile's integral from h upwards
float fog_body_height(float m, float hs, float hp) {                                                                      // ... and its inverse
    return m <= hs ? -hs * log(max(m / hs, 1e-5)) : hp * log(max(1.0 - (m - hs) / hp, 1e-5));
}
float fog_body_lrho(float h, float inv_hs, float inv_hp) { return h >= 0.0 ? -h * inv_hs : h * inv_hp; }                    // log of the profile

// The ground level under a point in the air (xz, world height y), for places where the map holds a step: a wall, a ledge, a
// platform, a stair. The plain lookup (fog_level_full) is bilinear over cells of 1 - 1.5 units, so across a step it ramps from
// one floor to the other, and the mist followed the ramp: it cleared in a cell-shaped band along the foot of every wall and
// along the rim of every platform. A point in the air can only stand over a floor that lies under it, and it stands over the
// nearest one: each of the four cells counts by its bilinear weight, not at all when its floor lies over the point, and less
// the further its floor lies under it. Over even ground all four agree and this is the plain bilinear level.
// x = level, y = confidence, z = wall proximity, w = share of that level that comes from floors the camera saw (not carried over)
// cover (spill pass, 2026-12-08): the share of the ground round the point that carries that level. Past the rim of a ledge the
// level is still the upper floor's as long as one of the four cells holds it, then it switched to the lower floor's at the
// cell's border: the mist of the upper floor stood out over the drop one cell wide and ended there as if cut, in the shape of
// the map's cells (stair steps along a slanted rim, blocks and strips of mist hanging in front of the wall under it). cover
// is 1 over the floor and at the foot of a wall (a floor over the point is solid ground, not a drop) and falls to 0 across
// the cell past a rim, bilinear and so without a step; fog_body lets the mist sink and thin into wisps by it. A cell the map
// knows nothing of counts as a drop too: under a rim the wall took the upper floor's level wherever the cell before it was
// never seen and the lower floor's where it was, so the pool profile hung down the wall in cell-wide tabs.
float4 fog_level_fit(float2 xz, float y, out float cover) {
    Texture2D<float4> lv = ResourceDescriptorHeap[lf_u1.y];
    const int N = (int)lf_map.y;
    const float2 c = xz / lf_map.x;
    const float edge_k = fog_map_weight(c);
    const float2 g = c - 0.5;
    const int2 b = (int2)floor(g);
    const float2 f = g - b;
    float wl = 0.0, sl = 0.0, wb = 0.0, sb = 0.0, wall = 0.0, seen = 0.0;
    float4 cl = 0.0, cwt = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const int2 o = int2(k & 1, k >> 1);
        const float bw = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        const float4 s = lv.Load(int3(fog_mod(b + o, N), 0));
        wall += saturate(s.b) * bw;
        if (s.g < 1e-3) continue;
        seen += bw * saturate((s.g - 0.6) * 2.5);
        const float l = s.r / s.g + lf_map.w;
        const float up = y - l;                                        // how far the point lies over this cell's floor
        const float fit = bw * s.g * smoothstep(-0.9, -0.3, up) * exp(-max(up, 0.0) * 0.8);
        wb += bw * s.g; sb += bw * s.g * l;
        wl += fit; sl += fit * l;
        cl[k] = l; cwt[k] = bw;
    }
    const float known = wl > 1e-12 ? sl / wl : (wb > 1e-5 ? sb / wb : lf_floor.x);
    // (a cell supports the level when its floor lies near it, or over the point; a floor far under the level is the drop)
    const float4 sup = max(1.0 - smoothstep(0.5, 1.7, known - cl), 1.0 - smoothstep(0.0, 0.3, y - cl));
    cover = saturate(dot(cwt, sup));
    const float w = smoothstep(0.0, 0.6, saturate(wb)) * edge_k;
    return float4(known, w, wall * edge_k, seen);
}
// A broad eddy bends the banks and carries their second hue. Rotate the secondary
// billows so their ridges do not line up in rows across large, open floors.
// x = lane to full bank, yz = curl in noise tiles, w = hue mix
float4 fog_body_bank(float2 xz, float2 flow_v) {
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    const float2 qh = xz * (lf_scale.y * 0.45) - lf_off_gnd.xy * 0.6;
    const float4 eddy = nz.SampleLevel(s_wrap, float3(qh.x, lf_off_ev.y + 0.37, qh.y), 0);
    const float2 bend = (eddy.ra - 0.5) * float2(0.30, 0.17);
    const float2 qt = (xz - flow_v * 0.45) * lf_scale.y - lf_off_gnd.xy + bend;
    const float4 nb = nz.SampleLevel(s_wrap, float3(qt.x, lf_off_ev.y, qt.y), 0);
    const float2 curl = (nb.ga - 0.5) * lf_noise.y;
    const float2 q2 = mul(float2x2(1.40, -1.05, 1.05, 1.40), qt + curl);
    const float n_macro = 0.60 * nb.r + 0.28 * nz.SampleLevel(s_wrap, float3(q2.x + 0.41, -lf_off_ev.y + 0.19, q2.y + 0.73), 0).b + 0.12 * eddy.g;
    return float4(smoothstep(lf_noise.x - 0.17, lf_noise.x + 0.25, n_macro), curl + 0.36 * bend.yx, smoothstep(0.30, 0.70, eddy.g));
}
// Noise coordinate of the wisps at a world position: stretched along the wind, sheared with height (the top of the mist leans
// downwind), dragged by the flow field and curled by the slow banks. World anchored: no seam where the ground level steps.
float3 fog_wisp_coord(float3 Q, float2 flow_v, float2 curl) {
    const float2 along = lf_wind.xy, across = float2(-lf_wind.y, lf_wind.x);
    const float2 xz = Q.xz - flow_v * 0.70;
    const float2 sw = float2(dot(xz, along) * 0.62 - Q.y * 0.18, dot(xz, across) * 1.15);
    float3 qw = float3(sw.x, Q.y * 1.35, sw.y) * lf_scale.z - float3(lf_off_gnd.z, lf_off_ev.z, lf_off_gnd.w);
    qw.xz += curl;
    return qw;
}
// The billows of the mist at a wisp coordinate, 0..1. The finer octave drifts half as fast again as the body it rides on (one
// more whole turn of the wrapped drift phase, so it stays seamless): wisps slide over the banks instead of moving as one sheet.
float fog_body_noise(float3 qw, float3 detail) {
    // The precomputed cells average about 0.47. Unresolved octaves converge
    // to the coarser shape, then the mean, instead of crawling across the horizon.
    if (detail.x <= 0.0) return 0.47;
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    const float4 n0 = nz.SampleLevel(s_wrap, qw, 0);
    const float2 cw = (n0.ga - 0.5) * 0.18;
    float w = n0.b;
    if (detail.y > 0.0) w = lerp(w, nz.SampleLevel(s_wrap, qw * 2.0 + float3(0.31 + cw.x - lf_off_gnd.z, 0.57 - qw.y * 0.06, 0.13 + cw.y - lf_off_gnd.w), 0).b, detail.y * 0.38);
    if (detail.z > 0.0) w = lerp(w, nz.SampleLevel(s_wrap, qw * 4.0 + float3(0.71 - cw.y - lf_off_gnd.z, 0.19, 0.43 + cw.x), 0).a, detail.z * 0.16);
    return lerp(0.47, w, detail.x);
}
struct FogBody {
    float3 P;            // where the stretch starts: the surface, or a point of the view ray under the mist
    float3 d;            // unit direction towards the eye
    float inv_s;         // 1 / its slope against the ground (clamped: a grazing view does not pile the whole layer up, lesson 65625)
    float L0;            // the ground level the profile is laid on
    float hs, hp;        // scale heights of the mist over and under the level (units)
    float conf0, wall0;  // confidence and wall proximity where the level is not looked up per sample
    float pool;          // 1: the surface lies at its level or in a pit under it; 0: far under it (a shaft, a cliff): only mist over a floor that was seen counts
    bool vary;           // look the level up under every sample (walls, ledges, stairs, rims; open floor needs none)
    float n;             // samples, with a fractional last interval
    float reach;         // distance from P to the eye
    float jit;           // blue noise 0..1
    float3 qw0, dqw;     // wisp coordinate at P and its change per unit towards the eye
    float contrast;      // of the billows, 0..1
    float3 detail;       // footprint filter for the three octaves
    float stir;          // 0..0.5: mist kicked up by what moved through it
};
// x = optical depth per unit of ground density, y = distance from P to the
// scattering centroid, z = mean billow density there, for directional relief.
float3 fog_body(FogBody b) {
    const float inv_hs = 1.0 / b.hs, inv_hp = 1.0 / b.hp;
    const float h0 = b.P.y - b.L0;
    const float m0 = fog_body_mass(h0, b.hs, b.hp);
    const float end_mass = fog_body_mass(h0 + b.reach / b.inv_s, b.hs, b.hp);
    const float span = m0 - max(b.hs * 0.055, end_mass);            // stop at the eye or 2.9 scale heights, whichever comes first
    if (span <= b.hs * 0.004) return 0.0;
    float acc = 0.0, tsum = 0.0, wsum = 0.0;
    float4 lvs = float4(b.L0, b.conf0, b.wall0, 1.0);
    float cov = 1.0;
    for (uint i = 0; i < (uint)ceil(b.n); ++i) {
        const float width = saturate(b.n - i);
        const float h = fog_body_height(m0 - span * ((i + width * b.jit) / b.n), b.hs, b.hp);
        const float t = (h - h0) * b.inv_s;
        float ht = h, cf = b.conf0, wall = b.wall0;
        if (b.vary) {
            // (the level under every other sample: two samples lie about as far apart as the map's cells are wide)
            if ((i & 1u) == 0u) { const float3 p = b.P + b.d * t; lvs = fog_level_fit(p.xz, p.y, cov); }
            ht = h - (lvs.x - b.L0);
            cf = lvs.y * lerp(lvs.w, 1.0, b.pool); wall = lvs.z;
        }
        const float w = fog_body_noise(b.qw0 + b.dqw * t, b.detail);
        // Past a rim the mist has no floor under it (cover < 1): it rolls over the edge, sinks (the level drops away under it)
        // and thins out, sooner where its billows are thin, so it leaves the rim as wisps and not along a line
        // (under the level only a place with ground all round it is a pit that holds mist; a wall under a rim holds none)
        const float sp = 1.0 - cov;
        const float under = saturate(-ht * 3.0);
        ht += sp * sp * b.hs * 2.2;
        const float spill = lerp(smoothstep(0.0, 1.0, saturate(cov + cov * sp * (w - 0.5) * 3.0)), smoothstep(0.7, 1.0, cov), under);
        const float up = saturate(max(ht, 0.0) * inv_hs * 0.5);          // 0 at the ground .. 1 two scale heights up
        // even and calm at the ground, torn into wisps towards its top: the mist stands higher where its billows are thick
        // (their local scale height k x hs) and what moved through it kicks it up
        const float dens = lerp(1.0, 0.38 + 1.26 * smoothstep(0.24, 0.71, w), b.contrast * lerp(0.50, 0.95, up));
        const float k = 0.56 + 0.96 * w + lf_body.w * b.stir;
        const float lr = fog_body_lrho(ht, inv_hs, inv_hp) - fog_body_lrho(h, inv_hs, inv_hp) - max(ht, 0.0) * inv_hs * (1.0 / k - 1.0);
        // (sheltered against a wall and in a corner the mist lies a little thicker: lf_body.z)
        const float g = width * min(exp(lr), 6.0) * cf * dens * spill * (1.0 + lf_body.z * wall * (1.0 - up));
        acc += g; tsum += g * t; wsum += g * w;
    }
    return float3(span * b.inv_s * acc / b.n, float2(tsum, wsum) / max(acc, 1e-5));
}

[RootSignature(RSF)]
float4 VSFogApply(uint vid : SV_VertexID) : SV_Position { return float4(vid == 1 ? 3.0 : -1.0, vid == 2 ? -3.0 : 1.0, 0.0, 1.0); }

// ---------------------------------------------------------------- smoke pass (agent smoke, 2026-12-03)
// Smoke over fires and lava and the puffs explosions leave, composited per pixel in the apply pass (the froxel air is held under
// FogLook::air_max everywhere, so smoke inside it could not show). Each fire / lava source with a plume amount (lf_src[].z > 0)
// is a column from the source up lf_src[].w units, widening as it rises and leaning with the shared wind; a negative amount is
// a puff (FogSmoke: a ball that rises, swells, drifts and fades). The view ray from the eye to the surface is tested against
// each axis: the smoke's optical depth is the gaussian profile at the closest approach times its width, torn into wisps by a
// noise that rises with the smoke. Smoke behind the surface is not seen (the ray ends at the surface).
// returns opacity (a) and colour (rgb) of the smoke on this pixel; amb = the light it scatters (the picture round it)
// Turbo / Combo / Breath / Power-Up FogSmokeStyle ids (must match gdl::rt::FogSmokeStyle in rt_volume.h)
static const uint kSmokeTurboFlame  = 32u;
static const uint kSmokeTurboFrost  = 33u;
static const uint kSmokeTurboArcane = 34u;
static const uint kSmokeTurboVenom  = 35u;
static const uint kSmokeTurboComic  = 36u;
static const uint kSmokeTurboRing   = 37u;
static const uint kSmokeTurboAura   = 38u;

float4 fog_smoke(float3 cw, float3 sw, float3 amb) {
    // (the host counts the sources that smoke, lf_cloud3.w, and gives each a sphere that holds all of its smoke, lf_smoke: a
    // pixel whose view line passes outside it cannot reach x2 <= 6 below, so the source is skipped for it at once)
    const uint ns = min(min((uint)lf_counts.z, (uint)lf_cloud3.w), 16u);
    if (lf_cloud3.z <= 0.0 || ns == 0u) return 0.0;
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    const float3 rd = sw - cw;
    const float rl2 = max(dot(rd, rd), 1e-4);
    const float inv_rl = rsqrt(rl2);
    const float rl = rl2 * inv_rl;
    const float3 rdn = rd * inv_rl;
    float keep = 1.0;
    float3 csum = 0.0;
    float asum = 0.0;
    const float la = lum(amb);
    for (uint s = 0; s < ns; ++s) {
        const float4 sph = lf_smoke[s];
        const float3 oc = sph.xyz - cw;
        const float proj = dot(oc, rdn);
        if (proj < 0.0) { if (dot(oc, oc) > sph.w) continue; }
        else if (proj > rl) { const float3 ds = sph.xyz - sw; if (dot(ds, ds) > sph.w) continue; }
        else { const float3 sx = cross(oc, rdn); if (dot(sx, sx) > sph.w) continue; }
        const float4 a = lf_src[s * 2], b = lf_src[s * 2 + 1];
        if (b.z == 0.0) continue;
        const bool puff = b.z < 0.0;
        // axis: a column from the source (plume) or a short upright segment through the puff's centre
        const float H = puff ? a.w * 0.5 : max(b.w, 1.0);
        const float3 p0 = puff ? a.xyz + float3(0.0, a.w * 0.45, 0.0) : a.xyz;
        const float3 ax = (puff || lf_stk[s].y < 0.0) ? float3(0.0, H, 0.0) : float3(lf_wind.x * H * 0.8, H, lf_wind.y * H * 0.8);   // (rings stand upright)
        // closest points between the view segment (cw + rd u, u in 0..1) and the axis (p0 + ax t, t in 0..1)
        const float3 r = cw - p0;
        const float aa = dot(ax, ax), bb = dot(ax, rd), ee = dot(r, rd), ff = dot(r, ax);
        const float den = aa * rl2 - bb * bb;
        float u = den > 1e-6 ? saturate((bb * ff - ee * aa) / den) : 0.0;
        const float t = saturate((bb * u + ff) / max(aa, 1e-6));
        u = saturate((bb * t - ee) / rl2);
        const float3 pa = p0 + ax * t, pr = cw + rd * u;
        const float3 dd = pr - pa;
        const float4 sk = lf_stk[s];
        const float4 st = lf_sty[s];
        const uint sid = lf_sid[s >> 2][s & 3];
        const bool is_turbo_flame  = sid == kSmokeTurboFlame;
        const bool is_turbo_frost  = sid == kSmokeTurboFrost;
        const bool is_turbo_arcane = sid == kSmokeTurboArcane;
        const bool is_turbo_venom  = sid == kSmokeTurboVenom;
        const bool is_turbo_comic  = sid == kSmokeTurboComic;
        const bool is_turbo_ring   = sid == kSmokeTurboRing;
        const bool is_turbo_aura   = sid == kSmokeTurboAura;
        const bool turbo_style     = sid >= kSmokeTurboFlame && sid <= kSmokeTurboAura;
        const bool dark_death = !turbo_style && st.w == 0.0 && sk.w < 0.12;
        const bool magic_cloud = !turbo_style && puff && st.w >= 0.080;
        const bool magic_shield = !turbo_style && !puff && sk.y < 0.0 && st.w >= 0.104;
        // fog events pass: a negative squash marks a hollow ring (a warp pad's swirl, a hero's landing ring): as wide over its height
        // as at its foot, clear in the middle (what it rings stays readable) and turning slowly about its axis
        const bool ring = sk.y < 0.0;
        const float w = puff ? a.w
                             : a.w * (ring ? (is_turbo_aura ? (0.80 + 0.18 * t) : magic_shield ? (0.85 + 0.18 * t) : (0.75 + 0.25 * t))
                                           : (0.22 + 0.55 * t));
        const float x2 = (dot(dd.xz, dd.xz) + dd.y * dd.y * sk.y * sk.y) / max(w * w, 1e-3);   // (fog sources pass: low clouds squashed)
        if (x2 > 6.0) continue;
        // occlude smoke & puffs that sit behind a closer wall, pillar or object so they never bleed onto the front of geometry
        const float behind = dot(pa - cw, rdn) - rl;
        const float depth_occ = 1.0 - smoothstep(0.35, max(1.6, w * 0.65), behind);
        if (depth_occ <= 1e-3) continue;
        // All turbo/magic profiles multiply by smoothstep(5.6, 1.4, x2) so clouds/rings/collars vanish seamlessly before x2 > 6.0
        const float outer_fade = smoothstep(5.6, 1.4, x2);
        float prof;
        if (turbo_style) {
            if (is_turbo_aura) {
                const float h_env = puff ? 1.0 : smoothstep(0.0, 0.14, t) * pow(1.0 - t, 1.20);
                prof = h_env * outer_fade * (0.03 + 2.25 * x2) * exp(-abs(x2 - 1.26) * 0.68);
            } else if (is_turbo_ring) {
                const float h_env = puff ? 1.0 : smoothstep(0.0, 0.12, t) * (1.0 - t);
                prof = h_env * outer_fade * (0.05 + 2.05 * x2) * exp(-abs(x2 - 1.42) * 0.52);
            } else {
                const float h_env = puff ? 1.0 : smoothstep(0.0, 0.14, t) * (1.0 - t) * (1.0 - t);
                prof = h_env * outer_fade;
            }
        } else {
            prof = dark_death
                ? (puff ? smoothstep(5.8, 1.8, x2) : smoothstep(0.0, 0.32, t) * pow(1.0 - t, 1.55) * smoothstep(5.8, 1.6, x2) * (ring ? 0.12 + 1.45 * x2 : 1.0))
                : magic_shield
                    ? (smoothstep(0.0, 0.16, t) * pow(1.0 - t, 1.25) * smoothstep(5.6, 1.8, x2) * (0.04 + 2.1 * x2) * exp(-abs(x2 - 1.30) * 0.58))
                    : magic_cloud
                        ? (outer_fade * (ring ? (0.08 + 1.85 * x2) * exp(-abs(x2 - 1.35) * 0.45) : 1.0))
                        : ((puff ? 1.0 : smoothstep(0.0, 0.14, t) * (1.0 - t) * (1.0 - t)) * (ring ? 0.15 + 2.2 * x2 : 1.0));
        }
        if (prof <= 0.0) continue;
        float2 dq = dd.xz;
        if (ring) {   // integer multiples of 2*PI per wrap of lf_off_ev.x: seamless
            float sn, cs;
            const float spin_k = is_turbo_aura ? 314.159265 : is_turbo_ring ? 75.398224
                               : dark_death ? 150.796 : (magic_shield ? 125.664 : (magic_cloud ? 75.398 : 50.265));
            const float twist_k = is_turbo_aura ? 3.1 : is_turbo_ring ? 1.4
                                : dark_death ? 2.4 : (magic_shield ? 2.6 : 1.3);
            sincos(spin_k * lf_off_ev.x + twist_k * t, sn, cs);
            dq = float2(cs * dd.x - sn * dd.z, sn * dd.x + cs * dd.z);
        }
        const float3 qp = float3(pa.x / 7.0, pa.y * (0.6 / 7.0) - lf_cloud3.y, pa.z / 7.0) + float3(dq.x, dd.y * 0.6, dq.y) / 7.0;
        // Two-octave 3D noise billows (bespoke coordinate stretch, curl warp & sculpture per turbo style; still strictly 2 taps)
        float3 qp_s = qp;
        float warp_k = (magic_cloud || magic_shield) ? 0.32 : 0.22;
        float freq2 = 2.0;
        if (turbo_style) {
            if (is_turbo_flame) {
                qp_s = qp * float3(1.05, 0.85, 1.05) + float3(0.0, -lf_cloud3.y * 0.90, 0.0);
                warp_k = 0.38; freq2 = 2.15;
            } else if (is_turbo_frost) {
                qp_s = qp * float3(1.35, 1.55, 0.78) + float3(lf_cloud3.y * 0.80, 0.0, -lf_cloud3.y * 0.50);
                warp_k = 0.24; freq2 = 2.65;
            } else if (is_turbo_arcane) {
                qp_s = qp * float3(0.92, 0.62, 0.92) + float3(0.0, -lf_cloud3.y * 1.25, 0.0);
                warp_k = 0.34; freq2 = 2.35;
            } else if (is_turbo_venom) {
                qp_s = qp * float3(1.18, 1.45, 1.18) + float3(0.0, -lf_cloud3.y * 0.35, 0.0);
                warp_k = 0.30; freq2 = 2.05;
            } else if (is_turbo_comic) {
                qp_s = qp * float3(0.88, 0.95, 0.88) + float3(0.0, -lf_cloud3.y * 0.55, 0.0);
                warp_k = 0.18; freq2 = 1.75;
            } else if (is_turbo_ring) {
                qp_s = qp * float3(1.25, 1.65, 1.25);
                warp_k = 0.34; freq2 = 2.25;
            } else { // is_turbo_aura
                qp_s = qp * float3(1.15, 0.80, 1.15) + float3(0.0, -lf_cloud3.y * 1.40, 0.0);
                warp_k = 0.30; freq2 = 2.30;
            }
        }
        const float4 n0 = nz.SampleLevel(s_wrap, qp_s + float3(0.31, 0.0, 0.57), 0);
        const float3 q_warp = float3(n0.g - 0.5, -lf_cloud3.y * (is_turbo_flame ? 0.70 : 0.50), n0.a - 0.5) * warp_k;
        const float4 n1 = nz.SampleLevel(s_wrap, qp_s * freq2 + q_warp, 0);
        const float wn2 = n1.a;
        float wn = 0.68 * n0.b + 0.32 * wn2;
        float wisp;
        if (turbo_style) {
            if (is_turbo_flame) {
                wn = 0.56 * n0.r + 0.24 * n0.b + 0.20 * n1.a;
                wisp = 0.34 + 1.68 * saturate((wn - 0.22) * 2.85);
            } else if (is_turbo_frost) {
                const float facet = 1.0 - abs(n0.b * 2.0 - 1.0);
                wn = 0.48 * n0.b + 0.32 * n1.a + 0.20 * facet;
                wisp = 0.28 + 1.60 * saturate((wn - 0.25) * 2.90);
            } else if (is_turbo_arcane) {
                const float filament = pow(1.0 - abs(n0.g * 2.0 - 1.0), 2.0);
                wn = 0.50 * n0.r + 0.30 * filament + 0.20 * n1.a;
                wisp = 0.30 + 1.64 * saturate((wn - 0.22) * 2.75);
            } else if (is_turbo_venom) {
                const float bubbles = smoothstep(0.28, 0.82, n0.b);
                wn = 0.60 * bubbles + 0.24 * n0.r + 0.16 * n1.b;
                wisp = 0.38 + 1.64 * saturate((wn - 0.20) * 2.70);
            } else if (is_turbo_comic) {
                const float puff_n = 0.64 * n0.b + 0.36 * n1.b;
                wn = puff_n;
                wisp = 0.36 + 1.56 * smoothstep(0.26, 0.56, puff_n);
            } else if (is_turbo_ring) {
                wn = 0.56 * n0.b + 0.24 * n0.r + 0.20 * n1.a;
                wisp = 0.36 + 1.62 * saturate((wn - 0.22) * 2.85);
            } else { // is_turbo_aura
                const float ribbon = pow(1.0 - abs(n0.g * 2.0 - 1.0), 1.8);
                wn = 0.52 * n0.b + 0.28 * ribbon + 0.20 * n1.a;
                wisp = 0.32 + 1.58 * saturate((wn - 0.24) * 2.85);
            }
        } else {
            wisp = dark_death
                ? (puff ? 0.34 + 1.65 * saturate((wn - 0.25) * 2.9) : 0.24 + 1.95 * saturate((wn - 0.28) * 3.1))
                : (magic_cloud || magic_shield)
                    ? (0.36 + 1.55 * saturate((wn - 0.24) * 2.75))
                    : (puff ? 0.42 + 1.25 * saturate((wn - 0.28) * 2.4) : 0.18 + 1.55 * saturate((wn - 0.36) * 2.7));
        }
        // optical depth: density x the chord through the profile (sqrt(pi) w), at most a thin veil (fire 0.28, puffs 0.15: they drift over the fight)
        // fog sources pass: seen along its axis (the gameplay camera looks down a rising column) the chord through it is longer
        // than its width: 1 / sin of the angle between the view ray and the axis, at most 2.5 (a plume, not a puff)
        const float ca = (puff || ring) ? 0.0 : dot(rdn, ax) * rsqrt(max(aa, 1e-6));
        const float along = min(rsqrt(max(1.0 - ca * ca, 0.16)), lf_dbg.z);                // (lf_dbg.z: 2.5; 1 = off, GDL_SCENE_FOG_SOURCES=0)
        const float tau = abs(b.z) * lf_cloud3.z * 2.0 * exp(-x2) * prof * wisp * w * 1.77 * along * depth_occ;
        const float al = min(1.0 - exp(-tau), sk.x);
        keep *= 1.0 - al;
        // soot (style 0): a little darker and greyer than the light round it, so it shows pale over dark stone and dark over a lit
        // floor; the fog sources pass gives each source its own look (black smoke, green poison, cold blue, water mist, dust)
        float3 col_s = max(lerp(amb, la.xxx, sk.z) * sk.w, st.w) * st.rgb;
        // Death deep pitch-black smoke: obsidian core with a whisper of cold ghostly twilight sheen on the thin outer wisps
        if (dark_death) {
            const float rim_ghost = (1.0 - exp(-x2 * 1.15)) * saturate((wn2 - 0.46) * 2.6);
            col_s += float3(0.42, 0.48, 0.82) * (rim_ghost * (0.025 + 0.055 * la));
        }
        // Turbo / Combo / Breath / Power-Up bespoke volumetric shading (balanced dark-gothic contrast + sculpted billows)
        if (turbo_style) {
            const float heat_life = saturate(abs(b.z) * 0.56);
            const float edge_soft = smoothstep(5.4, 1.2, x2);
            const float rim_crest = (1.0 - exp(-x2 * 1.08)) * saturate((wn - 0.34) * 2.6) * edge_soft;
            const float fold = lerp(0.76, 1.14, saturate(0.5 + (n0.r - n1.b) * 1.35));
            if (is_turbo_flame) {
                // Churning forged volcanic pyroclastic billows with incandescent molten-vein hot cores
                col_s *= lerp(0.70, 1.12, n0.r);
                const float core = exp(-x2 * 0.88) * edge_soft;
                const float molten_vein = pow(1.0 - abs(n1.a * 2.0 - 1.0), 3.4) * edge_soft;
                const float cracks = saturate((wn - 0.26) * 2.5);
                const float3 hot = lerp(st.rgb, float3(1.38, 1.00, 0.34), saturate(0.32 + 0.55 * molten_vein));
                col_s += hot * (st.w * 3.1 * heat_life * (core * (0.42 + 1.05 * cracks) + molten_vein * 1.05));
                col_s += st.rgb * (st.w * 1.15 * heat_life * rim_crest);
            } else if (is_turbo_frost) {
                // Brisk faceted cathedral-frost ice-crystal wind ribbons with sparkling cold highlights
                col_s *= fold;
                const float core = exp(-x2 * 0.92) * edge_soft;
                const float ribbon = pow(1.0 - abs(n0.g * 2.0 - 1.0), 2.6) * edge_soft;
                const float glint = pow(saturate(n1.a * 1.16 - 0.14), 5.0) * edge_soft;
                col_s += lerp(st.rgb, float3(0.92, 1.14, 1.34), 0.42) * (st.w * 2.8 * heat_life * (core * (0.38 + 0.72 * ribbon) + glint * 2.0));
                col_s += st.rgb * (st.w * 1.08 * heat_life * rim_crest);
            } else if (is_turbo_arcane) {
                // Silky upward-curling luminous gilded/twilight filaments with stardust shimmer
                col_s *= fold;
                const float core = exp(-x2 * 0.86) * edge_soft;
                const float silk = pow(1.0 - abs(n1.g * 2.0 - 1.0), 2.8) * edge_soft;
                const float stardust = pow(saturate(n1.a * n0.b * 1.65), 4.2) * edge_soft;
                col_s += lerp(st.rgb, float3(1.20, 1.14, 1.24), 0.30) * (st.w * 2.85 * heat_life * (core * (0.42 + 0.88 * wn) + silk * 0.80 + stardust * 2.2));
                col_s += st.rgb * (st.w * 1.12 * heat_life * rim_crest);
            } else if (is_turbo_venom) {
                // Heavy rolling low-clinging alchemical toxic bubbles with glowing lime veins
                col_s *= lerp(0.74, 1.10, smoothstep(0.28, 0.82, n0.b));
                const float core = exp(-x2 * 0.90) * edge_soft;
                const float veins = pow(1.0 - abs(n1.b * 2.0 - 1.0), 3.0) * edge_soft;
                col_s += lerp(st.rgb, float3(0.64, 1.36, 0.22), 0.48) * (st.w * 2.95 * heat_life * (core * 0.48 + veins * 1.25 + rim_crest * 0.44));
            } else if (is_turbo_comic) {
                // Crisp dark-carnival stylized cel-puffed cartoon billows: bright playful tint, NEVER gritty black soot
                col_s = max(col_s, st.rgb * (st.w * 1.65));
                const float core = exp(-x2 * 0.86) * edge_soft;
                const float cel_hi = smoothstep(0.46, 0.68, wn) * edge_soft;
                col_s *= lerp(0.88, 1.12, cel_hi);
                col_s += lerp(st.rgb, float3(1.22, 1.20, 1.14), 0.40) * (st.w * 2.35 * heat_life * (core * 0.50 + cel_hi * 0.88 + rim_crest * 0.50));
            } else if (is_turbo_ring) {
                // Dramatic ground-skimming toroidal shockwave dust/energy ring
                col_s *= fold;
                const float ring_crest = exp(-abs(x2 - 1.42) * 0.95) * edge_soft;
                const float streak = saturate((n1.a - 0.34) * 2.8) * edge_soft;
                col_s += lerp(st.rgb, float3(1.24, 1.20, 1.14), 0.26) * (st.w * 2.85 * heat_life * ring_crest * (0.48 + 1.05 * streak));
                col_s += st.rgb * (st.w * 1.05 * heat_life * rim_crest);
            } else { // is_turbo_aura
                // Fast-orbiting hollow collar clinging cleanly around the hero without obscuring their silhouette
                const float collar_band = exp(-abs(x2 - 1.26) * 1.18) * edge_soft * (0.42 + 1.32 * saturate((wn - 0.28) * 2.5));
                const float spark = pow(saturate(n1.a * 1.15 - 0.12), 4.0) * collar_band;
                const float env = puff ? heat_life : (1.0 - 0.42 * t);
                col_s += lerp(st.rgb, float3(1.20, 1.20, 1.20), 0.22) * (st.w * 2.50 * env * (collar_band + spark * 1.25));
            }
        } else if (magic_cloud) {
            const float heat_life = saturate(abs(b.z) * 0.52);
            const float edge_soft = smoothstep(5.4, 1.2, x2);
            const float core = (ring ? saturate(x2 * 0.55) * exp(-abs(x2 - 1.35) * 0.85) : exp(-x2 * 0.95)) * edge_soft;
            const float rim_crest = (1.0 - exp(-x2 * 1.05)) * saturate((wn - 0.36) * 2.5) * edge_soft;
            const bool is_elec = st.b > st.r * 1.45 && st.b > st.g * 1.15;
            const bool is_acid = st.g > st.r * 1.30 && st.g > st.b * 1.30;
            const bool is_light = st.r > 0.92 && st.g > 0.85 && st.b < 0.72;
            if (is_elec) {
                // High-voltage thunderhead: sharp flickering cyan-white lightning filaments coursing through the storm cloud
                const float arc_ridge = pow(1.0 - abs(wn2 * 2.0 - 1.0), 5.0);
                const float pulse = 0.55 + 0.45 * sin(lf_off_ev.x * 188.495 + pa.x * 0.7 + pa.z * 0.5);
                col_s += float3(0.65, 0.90, 1.35) * (st.w * 3.4 * heat_life * (core * 0.48 + arc_ridge * 1.75 * pulse * edge_soft));
                col_s += st.rgb * (st.w * 1.35 * heat_life * rim_crest);
            } else if (is_light) {
                // Celestial solar nebula: radiant white-gold core + shimmering backlit cathedral corona wisps
                col_s += float3(1.22, 1.04, 0.56) * (st.w * 3.2 * heat_life * (core * (0.55 + 0.85 * wn) + rim_crest * 0.70));
            } else if (is_acid) {
                // Virulent alchemical miasma: bioluminescent chartreuse veins bubbling inside toxic emerald smoke
                const float veins = saturate((wn2 - 0.42) * 3.0) * edge_soft;
                col_s += float3(0.68, 1.35, 0.24) * (st.w * 3.1 * heat_life * (core * 0.55 + veins * 1.25 + rim_crest * 0.48));
            } else {
                // Pyroclastic firestorm: incandescent white-gold magma fissures peeking through rolling volcanic soot
                const float cracks = saturate((wn - 0.28) * 2.6);
                col_s += lerp(st.rgb, float3(1.38, 1.02, 0.40), cracks * 0.58) * (st.w * 3.2 * heat_life * core * (0.45 + 1.25 * cracks));
                col_s += float3(1.18, 0.42, 0.12) * (st.w * 1.2 * heat_life * rim_crest);
            }
        } else if (magic_shield) {
            // Swirling Turbo+Magic elemental shield collar: luminous swirling energy crest along the hollow vortex rim
            const float rim_band = exp(-abs(x2 - 1.30) * 1.05) * smoothstep(5.4, 1.6, x2) * (0.45 + 1.35 * saturate((wn - 0.30) * 2.4));
            col_s += lerp(st.rgb, float3(1.20, 1.20, 1.20), 0.22) * (st.w * 2.6 * rim_band * (1.0 - 0.45 * t));
        } else if (puff && st.w >= 0.055) {
            const float heat_life = saturate(abs(b.z) * 0.52);
            const float core = ring ? saturate(x2 * 0.55) * exp(-abs(x2 - 1.2) * 0.9) : exp(-x2 * 1.15);
            const float cracks = saturate((wn - 0.28) * 2.2);
            col_s += st.rgb * (st.w * 2.8 * heat_life * core * (0.40 + 1.15 * cracks));
        }
        // warm ember under-glow near the base of rising fire/lava plumes, and spectral necro-teal glow at crypt generators
        if (!puff && !ring && !dark_death && st.w == 0.0 && t < 0.44) {
            const float under = (1.0 - t / 0.44) * (1.0 - t / 0.44) * exp(-x2 * 0.78);
            const bool crypt_smoke = sk.w < 0.60 && sk.z >= 0.62;
            const float3 ucol = crypt_smoke ? float3(0.30, 0.92, 0.88) : float3(1.28, 0.56, 0.18);
            col_s += ucol * (under * ((crypt_smoke ? 0.045 : 0.075) + 0.22 * la));
        }
        csum += col_s * al;
        asum += al;
    }
    const float op = 1.0 - keep;
    return float4(asum > 0.0 ? csum / asum : 0.0, op);
}

CompOut fog_apply(float4 pos, bool ms) {
    CompOut o;
    int2 px = int2(pos.xy);
    o.add = float4(0, 0, 0, 0); o.mul = float4(1, 1, 1, 1);
    if (any(px < int2(window.xy)) || any(px >= int2(window.zw))) return o;
    const float d = fog_depth(px, ms);
    const uint dbg = (uint)lf_dbg.x;
    float zq = d > 0.0 ? screen.z / max(d, 1e-7) : vol.w;
    const float2 pix = float2(px) + 0.5 - jit.xy;
    const float2 wuv = (pix - window.xy) / (window.zw - window.xy);
    // Clip the whole viewing segment once. A translucent lake might have its bed
    // hundreds of units away, or nothing behind it. Both paths must see the same air.
    const float3 cw_e = float3(v2w0.w, v2w1.w, v2w2.w);
    const float3 fwd = float3(v2w0.z, v2w1.z, v2w2.z);
    float3 sw_e = view_to_world(pos_at(pix, zq));
    float3 wh;
    const bool water = fog_water_hit(cw_e, sw_e, wh);
    if (water) {
        sw_e = wh;
        zq = max(dot(sw_e - cw_e, fwd), 1e-4);
    }
    const float backdrop = fog_deck_backdrop(sw_e.y);
    // ---- the air between the eye and the surface: the lights' glow (froxels) and the ambient light (the picture round it),
    // each under its own soft limit
    const FogCols cols = fog_columns(pix, zq);
    const float slice_t = vol.y * log2(clamp(zq, vol.z, vol.w) / vol.z) / log2(vol.w / vol.z);
    float4 v = fog_volume_lookup(cols, slice_t);
    float T = max(v.a, lf_tint.w);
    float lraw_cache = -1.0;                                              // lazy single fetch of fog_local_bright(px + 0.5)
    // the glow's limit falls where the picture round it is already lit: over a lantern-lit courtyard or a glowing exit pad the
    // haze would otherwise wash the art out; in the dark it keeps its full limit
    const float4 sg_grid = fog_scene_grid(wuv);
    const float surround = sg_grid.a;
    // Keep a healthy dark-room glow floor (0.145) so torches, braziers, lava fissures and spells cast rich warm/magical volumetric
    // halos in dark gothic dungeons, while still tapering glow over already-bright courtyards and exit pads.
    const float glow_rel = lf_glow.w * max(surround, 0.145);
    const float glow_room = min(1.0 / (1.0 + 2.2 * surround), glow_rel / max(lf_noise.z, 1e-4));
    // diagnostic (GDL_SCENE_FOG_ABLATE, tools only): 1 no air ambient, 2 no ground ambient, 4 no air lights, 8 no ground lights,
    // 16 no light-pool raise of the mist
    const uint abl = (uint)lf_dbg.y;
    // actor clarity: heroes, monsters and pick-ups (the game-lit class of the G-buffer) are what the player reads the fight by.
    // The air's veil and the mist body in front of them thin, so they keep their colour and contrast and stand out of the fog
    // round them; the mist still pools at their feet, so they stand in it, not on it (ablate bit 64: off)
    float actor = 0.0;
    if (d > 0.0 && !water && srv0.y != 0u && (abl & 64u) == 0u) {
        Texture2D<float4> gbt = ResourceDescriptorHeap[srv0.y];
        actor = (uint)floor(gbt.Load(int3(px, 0)).z * 0.25 + 1e-3) == 2u ? 1.0 : 0.0;
    }
    // art pass 3: depth for daylight. Against the view depth of the scene's focus (smoothed median object depth): before it (the
    // floor at the heroes' feet) the air's light and the ground layer thin, beyond it the haze grows (lf_day.z: 0 = no grading)
    const float far_k = smoothstep(0.85, 1.6, zq / lf_cloud.z);
    float3 air_amb = fog_ambient_c(sg_grid.rgb);
    if (lf_day.x > 0.0) {
        // ... and over a daylit place the air's light is held back with the mist's (by the square root of the same share), so the
        // air between the eye and the sand does not lay the milky lift the mist no longer does
        const float hold = sqrt(saturate(lf_day.x / max(lf_mist.w, 1e-3)));
        air_amb *= lerp(1.0, hold, smoothstep(0.16, 0.40, lum(sg_grid.rgb)));
    }
    // On open sky / abyss pixels (d <= 0, already rendered by SkyPass), hold back foreground ambient veil so stormy night skies stay deep,
    // while keeping real ray-traced volumetric god-rays and light shafts (v.rgb) in full.
    const float distant = max(backdrop, smoothstep(lf_floor.z, lf_floor.w, zq));
    const float sky_hold = lerp(1.0, 0.22, distant);
    const float haze_w = lerp(1.0 - lf_day.z, 1.0, far_k) * sky_hold * lerp(1.0, 0.40, actor);
    T = 1.0 - (1.0 - T) * haze_w;      // the air near is clearer, not only less lit: its veil thins with its light
    float3 s = fog_soft(v.rgb, lf_noise.z * glow_room) * ((abl & 4u) ? 0.0 : lerp(1.0, 0.60, actor)) +
               fog_soft(air_amb * ((1.0 - v.a) / look.w) * haze_w, lf_cap.x) * ((abl & 1u) ? 0.0 : 1.0);
    // ---- the ground layer over the surface
    float opacity = 0.0;
    float3 sg = 0.0;
    float3 pw = sw_e;
    float zq_g = zq;
    const bool open_ray = d <= 0.0 && !water;
    bool has_g = !open_ray;
    if (!has_g && lf_floor.y > 0.5 && lf_ground.x > 0.0) {
        // Open sky or an abyss behind a deck's or a cliff's edge: the view ray still passes through the mist that lies on the edge
        // before it. A stand-in surface under the heroes' floor ends the ray there (far under its level: only mist over floor
        // the camera saw counts), so the mist on a deck stands over its rim instead of ending on it as if cut with a knife
        const float3 dn = normalize(sw_e - cw_e);
        const float drop = cw_e.y - (lf_floor.x - lf_ground.y * 2.2);
        if (dn.y < -0.08 && drop > 0.0) {
            pw = cw_e + dn * (drop / -dn.y);
            zq_g = dot(pw - cw_e, fwd);
            has_g = zq_g > 0.0;
        }
    }
    float elev = 1.0;                                                     // sine of the view's elevation over the floor
    if (has_g && lf_ground.x > 0.0) {
        const float3 cw = cw_e;
        const float ray_len = max(length(cw - pw), 1e-4);
        const float3 dir = (cw - pw) / ray_len;                       // towards the eye
        elev = dir.y;
        const float fade = (1.0 - smoothstep(lf_floor.z, lf_floor.w, zq_g)) * (1.0 - fog_deck_backdrop(pw.y));
        if (fade > 0.0) {
        const float hs_n = lf_body.x * lf_ground.y;                    // scale height of the mist over level ground
        const float inv_s = 1.0 / max(dir.y, 0.55);
        // The ground level this pixel's mist lies on: the plain lookup over even ground; where the map holds a step (the pixel is
        // a wall, a prop, a rim, or stands off its level) the level of the floor under it
        float4 lv = fog_level_full(pw.xz);
        bool vary = lv.z > 0.02 || abs(pw.y - lv.x) > 0.25 || lv.y < 0.97;
        float cov_s = 1.0;
        if (vary) lv = fog_level_fit(pw.xz, pw.y + 0.1, cov_s);
        const float h0 = pw.y - lv.x;
        const float wall_prox = lv.z;
        // (the mist ends 2.9 scale heights over its level: walls above that, roofs and tall props leave here)
        if (lv.y > 0.0 && h0 < hs_n * 3.5) {
            // Start near the lip even when the ray ends far below it. Ease out of the
            // full pit profile instead of jumping up by 1.35 H at one depth. Use the
            // actual slope for this intersection, the limited slope only for thickness.
            const float pool = 1.0 - smoothstep(lf_ground.y * 0.90, lf_ground.y * 1.95, -h0);
            const float lift = max(-lf_ground.y * 0.6 - h0, 0.0) * (1.0 - pool);
            const float start = min(lift / max(dir.y, 0.08), ray_len);
            const float3 P = pw + dir * start;
            // The mist in front of the surface is the mist of the floor before it: its flow and its banks are read where its
            // weight lies on the view ray, not under the surface (a wall has no floor of its own)
            const float3 pc = P + dir * min(hs_n * 0.7 * inv_s, ray_len - start);
            const float4 fl = fog_flow(pc.xz);
            const float4 bk = fog_body_bank(pc.xz, fl.xy);
            if (!vary) {
                const float4 lv1 = fog_level_full(pc.xz + dir.xz * (hs_n * 0.6 * inv_s));
                vary = lv1.z > 0.02 || abs(lv1.x - lv.x) > 0.15 || lv1.y < 0.97;
            }
            // the shares of the layer that do not depend on the march (clear zones of the flow field, low camera pitch, daylight
            // depth): keep per-pixel elevation flat above 25 deg so panning across the map never fades the same floor in and out;
            // low boss cameras thin uniformly by camera pitch instead.
            const float cam_elev = saturate(-v2w1.z);
            const float cam_thin = lerp(lf_scale.w, 1.0, smoothstep(0.22, 0.55, cam_elev));
            const float pix_thin = lerp(max(lf_scale.w, 0.60), 1.0, smoothstep(0.12, 0.42, dir.y));
            const float thin_flow = smoothstep(0.12, 0.72, fl.z), thin_low = min(cam_thin, pix_thin);
            const float thin_day = lerp(max(lf_day.y, 0.55), 1.0, smoothstep(0.45, 1.35, zq_g / lf_cloud.z));
            if (lf_ground.z * 1.18 * thin_flow * thin_low * thin_day > 1e-4) {
            FogBody b;
            b.P = P; b.reach = ray_len - start; b.d = dir; b.inv_s = inv_s; b.L0 = lv.x;
            // the banks stand a little higher than the lanes between them, and the mist sinks where it was pushed aside
            // (... and stands deeper where the level holds more of it: banked up in corners and hollows)
            b.hs = hs_n * lerp(0.80, 1.20, bk.x) * lerp(0.86, 1.0, saturate(fl.z)) * (1.0 + 0.30 * saturate(fl.z - 1.0));
            b.hp = lf_ground.y * 0.9;
            b.conf0 = lv.y; b.wall0 = wall_prox; b.vary = vary;
            // Shallow trenches, steps and marshes under the level pool deeper; a surface far under it is a shaft, a cliff or a lower
            // room seen past a ledge: the level over it is not its floor, and no slab of mist may cling to its walls
            b.pool = pool;
            // Filter in world units per ground pixel. This follows zoom, pitch and
            // resolution without differentiating depth across silhouettes. No focus-plane LOD cut.
            const float footprint = lf_range.x * zq_g / max(dir.y, 0.28);
            b.detail = 1.0 - smoothstep(float3(0.42, 0.18, 0.075), float3(1.45, 0.66, 0.28), footprint);
            if (lf_cap.w < 2.5) b.detail.z = 0.0;
            b.n = 2.0 + (lf_cap.z - 2.0) * b.detail.x * sqrt(saturate(fog_body_mass(h0, b.hs, b.hp) / b.hs));
            b.jit = 0.5 + (fog_bn(px) - 0.5) * (0.12 + 0.32 * b.detail.y);
            b.qw0 = fog_wisp_coord(b.P, fl.xy, bk.yz);
            const float2 along = lf_wind.xy, across = float2(-lf_wind.y, lf_wind.x);
            b.dqw = float3(dot(dir.xz, along) * 0.62 - dir.y * 0.18, dir.y * 1.35, dot(dir.xz, across) * 1.15) * lf_scale.z;
            b.contrast = saturate(lf_ground.w);
            b.stir = fl.w;
            const float3 body = fog_body(b);
            // lf_ground.x is the extinction the realm's look asks of a slab H deep; the body's own depth over level ground is its
            // scale height, so seen straight down the mist is as deep whatever its height. Between its banks it thins to the
            // share lf_body.y instead of clearing: one body of mist with denser and lighter places, not patches on a bare floor
            const float sunken = saturate(-h0 / max(lf_ground.y * 1.35, 1.0));
            const float tau = body.x * (lf_ground.x * 0.195 / lf_body.x) * lerp(lf_body.y, 1.0, bk.x) * clamp(fl.z, 0.38, 1.65) * fade;
            const float cap = lf_ground.z * (1.0 + 0.06 * saturate(fl.z - 1.0)) * (1.0 + 0.10 * sunken);
            opacity = cap * (1.0 - exp(-tau / max(cap, 1e-3)));
            // actor clarity: full mist round the feet, a thin share of it over the body
            opacity *= lerp(1.0, lerp(0.28, 0.90, 1.0 - smoothstep(0.20, 1.0, h0 / max(hs_n, 1e-3))), actor);
            opacity *= thin_flow;
            opacity *= thin_low;
            opacity *= thin_day;
            if (opacity > 1e-4) {
                // single fetch of the half-res bright art map, reused for glowing art clear, light-pool raise, and smoke clear
                lraw_cache = fog_local_bright(float2(px) + 0.5);
                // glowing art under the layer (a fire ring, runes, a gem) shines through it: its light lights the mist round it
                opacity *= 1.0 - fog_art_glow_v(lraw_cache, surround);
            }
            if (opacity > 1e-4) {
                // Sculpted Beer-Powder volumetric self-shadowing + moonlit/torchlit silver-lining rim + deep belly & wall contact relief
                // (dep0: how deep in the mist the surface lies: 1 at the ground, 0 where the mist ends)
                const float dep0 = saturate(fog_body_mass(max(h0, 0.0), b.hs, b.hp) / b.hs);
                const float3 lw = fog_dir_to_world(light_dir.xyz);
                const float3 centre = b.P + dir * body.y;
                const float3 pl = centre + lw * (lf_ground.y * 0.65);
                const float sun_w = fog_body_noise(fog_wisp_coord(pl, fl.xy, bk.yz), float3(b.detail.xy, 0.0));
                const float self = exp(fog_body_lrho(pl.y - lv.x, 1.0 / b.hs, 1.0 / b.hp)) *
                                   lerp(1.0, 0.38 + 1.26 * smoothstep(0.24, 0.71, sun_w), b.contrast * 0.72);
                const float self_d = saturate(self * clamp(fl.z, 0.38, 1.65));
                const float beer = exp(-self_d * 0.78);
                const float powder = 1.0 - 0.32 * exp(-max(dep0, 0.0) * 3.2);
                const float phase_rim = pow(saturate(dot(-dir, lw) * 0.5 + 0.5), 2.8);
                // A thinning column towards the light catches it on the exposed face.
                // Compare with the integrated billows so relief follows curls and wakes
                // even on flat floors, without a screen-space edge filter or another march.
                const float relief = clamp((body.z - sun_w) * 3.2, -1.0, 1.0) * b.contrast;
                const float crest_relief = 1.0 + 0.14 * (1.0 - smoothstep(0.05, 0.70, dep0)) - 0.10 * wall_prox * smoothstep(0.15, 0.85, dep0)
                                         + relief * lerp(0.32, 0.53, phase_rim);
                float shade = (0.68 + 0.46 * beer * powder + 0.24 * saturate(1.0 - self * 1.10) * phase_rim) * crest_relief;
                float3 hue = lerp(1.0, lf_mist2.rgb, lf_mist2.w * bk.w);
                const float lraw = lraw_cache;
                float3 mist_amb = fog_mist_ambient_c(sg_grid.rgb, lraw);
                // Soft light caught in the lifted folds. The brightest part travels
                // with the rolling edge and with disturbed air, leaving the lanes
                // between banks transparent. Keep the realm tint and the ambient cap.
                const float fold = smoothstep(0.38, 0.65, body.z + 0.10 * relief);
                const float rim = fold * smoothstep(0.08, 0.75, bk.x + b.stir) * (1.0 - 0.65 * self_d);
                const float bounce = min(0.16, 0.42 * sqrt(max(0.0, lum(sg_grid.rgb) + lf_gothic.w)));
                mist_amb += lerp(lf_gothic.rgb, lf_mist.rgb, 0.60) * (bounce * rim * (1.0 + b.stir) * (1.0 - actor));
                const float3 mist_base = mist_amb;
                bool mist_raised = false;
                {
                    const float lb = lraw * 0.88, la = lum(mist_amb);
                    if (lb > la && (abl & 16u) == 0u) { mist_amb *= clamp(lb / max(la, 1e-4), 1.0, max(lf_counts.w, 1.0)); mist_raised = true; }
                    opacity *= 1.0 - 0.5 * smoothstep(0.72, 0.95, lraw);
                }
                // fog layer pass: round stagnant water (swamp sources: plume height < 0) the mist turns a murky green, strongest over
                // the pool and fading over a few units past it, the slow banks swinging it between green and the realm's own hue
                // (fog colour pass: every tinted source, lf_tsrc: lava ember-orange, crypts ghostly teal, water blue, fires amber ...;
                // overlapping tints blend by weight, the strongest decides how far the realm's hue gives way)
                if (lf_swamp.w > 0.0) {
                    float3 tacc = 0.0;
                    float twsum = 0.0, twmax = 0.0;
                    const uint nsw = min(min((uint)lf_counts.z, (uint)lf_swamp.w), 16u);   // (host: up to the last tinted source)
                    for (uint s = 0; s < nsw; ++s) {
                        const float4 tc = lf_tsrc[s];
                        if (tc.w <= 0.0) continue;
                        const float4 sa = lf_src[s * 2];
                        const float2 dd = centre.xz - sa.xz;
                        const float reach = sa.w * 1.35 + 7.5, d2 = dot(dd, dd);
                        if (d2 >= reach * reach) continue;                              // outside its reach: no sqrt, no smoothstep
                        const float w = tc.w * (1.0 - smoothstep(sa.w * 0.35, reach, sqrt(d2)));
                        tacc += tc.rgb * w; twsum += w; twmax = max(twmax, w);
                    }
                    if (twsum > 1e-4) hue = lerp(hue, tacc / twsum, twmax);
                }
                // vertical depth stratification: deeper, richer colour in the dense belly (pits, marshes, stairwells), airier at the crest
                hue = lerp(1.0, hue, 0.80 + 0.28 * smoothstep(0.15, 0.90, dep0));
                // the layer scatters the lights the froxels found near the surface (shadowed) and the ambient light of the picture
                // round it, each under its own soft limit: it glows round a torch, a lava flow or a spell and stays dim away from them
                const float mist_z = clamp(dot(centre - cw, fwd), vol.z, vol.w);
                const float mist_t = vol.y * log2(mist_z / vol.z) / log2(vol.w / vol.z);
                const float3 lights_g = fog_soft(fog_light_lookup_c(cols, mist_t) * (lf_tint.y * opacity * shade), lf_noise.w * glow_room) * ((abl & 8u) ? 0.0 : 1.0);
                const float3 base_g = fog_soft(mist_base * (opacity * shade) * hue, lf_cap.y) * ((abl & 2u) ? 0.0 : 1.0);
                const float3 amb_g = mist_raised ? fog_soft(mist_amb * (opacity * shade) * hue, lf_cap.y) * ((abl & 2u) ? 0.0 : 1.0) : base_g;
                // art pass 2: the mist's raise in a pool of light and the lights' glow in the layer are the same light (the floor
                // under the mist shows the pool the lamp makes): the layer takes the larger of the two, not their sum, which laid a
                // white-hot pool on the planks by battle-h3's low lantern
                sg = base_g + max(lights_g, max(amb_g - base_g, 0.0));
            } else {
                opacity = 0.0;
            }
            }
        }
        }
    }
    float3 m_surf = 1.0 - opacity;
    float3 g_surf = sg;
    if (lf_cloud.x > 0.0 && lf_floor.y > 0.5) {
        // art pass 3: cloud wisps of the sky decks: two sheets world-anchored to the heroes' floor that drift with the wind, at
        // full strength only in front of the far backdrop (the painted sky round the decks: the surface lies beyond lf_cloud3.x x
        // the focus depth). Over a deck, an island or a lower ship the lower sheet is gone and the upper one (over the heroes' heads)
        // keeps only its thin share (lf_cloud2.w), so the wisps cross the decks without hiding anyone. Each sheet is where the
        // view ray crosses its height before the surface: surface, ground layer, lower sheet, upper sheet, air.
        const float3 cw = cw_e, sw = sw_e;
        float3 W = 0.0;
        bool have_W = false;
        // (debug view 25: the painted sky of K3 / K4 lies at 2.5-3 x the focus depth, K1's island and K4's lower ship at 1.0-1.5;
        // a height test cannot tell them apart, K1's floor reference lies 20 units over its island)
        // A pull-back can put a playable ship beyond the depth threshold. On K3/K4
        // use the drop below the deck, and reveal the world beneath on high flyovers.
        const float void_k = lf_range.w > 0.5 ? (open_ray ? 1.0 : backdrop) : smoothstep(lf_cloud3.x, lf_cloud3.x + 0.6, zq / lf_cloud.z);
        const float sheet = lf_cloud.x * (1.0 - lf_range.w * 0.70 * smoothstep(27.0, 75.0, cw.y - lf_floor.x));
        Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
        [unroll] for (int k = 0; k < 2; ++k) {
            const float hy = lf_floor.x + (k == 0 ? -lf_cloud2.x : lf_cloud2.y);
            const float a_max = k == 0 ? sheet * void_k : (lf_cloud2.y > 0.0 ? sheet * lerp(lf_cloud2.w, 1.0, void_k) : 0.0);
            const float dy = sw.y - cw.y;
            const float tc = abs(dy) > 1e-4 ? (hy - cw.y) / dy : 0.0;
            if (a_max <= 0.0 || !(tc > 0.0 && tc < 1.0)) continue;
            // Feather the crossing on hulls and tall scenery. At grazing angles the
            // sheet projects many texels per pixel: dissolve detail into the sky.
            const float crossing = smoothstep(0.0, 1.4, min(abs(hy - cw.y), abs(hy - sw.y)));
            const float texels = (zq * tc) * lf_range.x * lf_cloud2.z * 64.0 * max(zq / abs(dy), 1.0);
            const float visible = crossing * (1.0 - smoothstep(4.0, 12.0, texels));
            if (visible <= 0.0) continue;
            const float2 xz = lerp(cw.xz, sw.xz, tc);
            // wisps: billows stretched along the wind, curled by a finer octave, drifting with the ground banks' offsets
            const float2 along = lf_wind.xy, across = float2(-lf_wind.y, lf_wind.x);
            float2 q = float2(dot(xz, along) * 0.55, dot(xz, across)) * lf_cloud2.z - float2(k == 0 ? lf_off_air.w : lf_off_ev.w, 0.0);
            const float4 n0 = nz.SampleLevel(s_wrap, float3(q.x, lf_off_ev.y + 0.29 * k, q.y), 0);
            q += (n0.ga - 0.5) * 0.35;
            const float fine = nz.SampleLevel(s_wrap, float3(q.x * 2.7, lf_off_ev.z + 0.61, q.y * 2.7), 0).b;
            const float n = lerp(n0.r, fine, 0.32 * (1.0 - smoothstep(1.0, 4.0, texels)));
            const float a = a_max * visible * smoothstep(lf_cloud.w, lf_cloud.w + 0.22, n);
            if (a <= 1e-5) continue;
            if (!have_W) { W = fog_cloud_light(surround); have_W = true; }
            // directional sunlit top / soft shadowed underside relief along the key light
            const float3 clw = fog_dir_to_world(light_dir.xyz);
            const float2 sun_step = float2(dot(clw.xz, along) * 0.55, dot(clw.xz, across)) * (lf_cloud2.z * 3.5);
            const float n_sun = nz.SampleLevel(s_wrap, float3(q.x + sun_step.x, lf_off_ev.y + 0.29 * k, q.y + sun_step.y), 0).r;
            const float cloud_shade = lerp(0.84, 1.12, saturate(0.5 + (n - n_sun) * 3.2));
            m_surf *= 1.0 - a;
            g_surf = g_surf * (1.0 - a) + (W * cloud_shade) * a;
        }
    }
    {   // smoke pass: smoke over fires and lava, puffs after explosions (fog_smoke), in front of the ground layer and the clouds
        const float3 cw = cw_e, sw = sw_e;
        float4 sm = fog_smoke(cw, sw, sg_grid.rgb);
        // fog sources pass: glowing art (a generator's glowing bones, a spell's card, a flame) keeps clear of the smoke over it,
        // as of the ground mist: a dark plume rising from a generator dimmed the generator itself
        if (sm.a > 0.0) {
            if (lraw_cache < 0.0) lraw_cache = fog_local_bright(float2(px) + 0.5);
            sm.a *= 1.0 - fog_art_glow_v(lraw_cache, surround);
        }
        m_surf *= 1.0 - sm.a;
        g_surf = g_surf * (1.0 - sm.a) + sm.rgb * sm.a;
    }
    const float3 mul = T * m_surf;
    float3 add = g_surf * T + s;
    if (lf_flash[1].w > 0.0) {
        // fog events pass: a lightning flash lights the air and the mist for a moment: the light scattered on this pixel's view line
        // grows with the fog on it (the air's share 1 - T, the ground layer's opacity) and falls off with the line's distance from
        // the flash; a hard limit keeps a close bolt from whiting out the picture
        const float3 rd = sw_e - cw_e;
        const float u = saturate(dot(lf_flash[0].xyz - cw_e, rd) / max(dot(rd, rd), 1e-4));
        const float3 q = cw_e + rd * u - lf_flash[0].xyz;
        const float k = lf_flash[1].w / (1.0 + dot(q, q) / (lf_flash[0].w * lf_flash[0].w));
        add += lf_flash[1].rgb * min(k * (0.04 + 2.8 * (1.0 - T) + 1.25 * opacity), 0.22 * lf_flash[1].w);
    }
    add += (fog_bn(px + int2(23, 7)) - 0.5) / 255.0 * saturate(lum(add) * 40.0);      // dither against banding (fixed pattern)
    if (dbg == 20u) { o.mul = 0; o.add = float4(opacity / max(lf_ground.z, 1e-3), (1.0 - v.a) * 4.0, opacity > 0.0 ? 0.15 : 0.0, 1); return o; }
    if (dbg == 21u) {
        float4 fl = fog_flow(pw.xz);
        o.mul = 0; o.add = float4(0.5 + fl.x * 0.25, 0.5 + fl.y * 0.25 + fl.w, d > 0.0 ? fl.z * 0.4 : 0.0, 1); return o;
    }
    if (dbg == 22u) {
        float2 lv = fog_level(pw.xz);
        float rel = (pw.y - lv.x) / max(lf_ground.y, 1e-3);
        o.mul = 0; o.add = d > 0.0 ? float4(saturate(rel * 0.25), saturate(1.0 - abs(rel) * 0.5) * lv.y, saturate(-rel * 0.25), 1) : float4(0, 0, 0, 1); return o;
    }
    if (dbg == 25u) {   // art pass 3: red = how far under the heroes' floor the surface lies (/ 20 units), green = its depth against the focus (/ 3), blue = no depth (sky)
        const float3 sw = d > 0.0 ? view_to_world(fog_view_pos(px, d)) : view_to_world(fog_view_pos(px, screen.z / vol.w));
        o.mul = 0; o.add = float4(saturate((lf_floor.x - sw.y) / 20.0), saturate(zq / lf_cloud.z / 3.0), d > 0.0 ? 0.0 : 1.0, 1); return o;
    }
    if (dbg == 26u) {   // mist pass: the raw ground-level map: red = its confidence (1 a floor the camera saw, 0.6 a level carried over from the cells round it), green = surface over (>0.5) / under (<0.5) the cell's own level (/ 16 units), blue = wall proximity
        Texture2D<float4> lvt = ResourceDescriptorHeap[lf_u1.y];
        const float4 sr = lvt.SampleLevel(s_wrap, pw.xz / lf_map.x * lf_map.z, 0);
        const float kn = sr.g > 1e-3 ? sr.r / sr.g + lf_map.w : pw.y;
        o.mul = 0; o.add = d > 0.0 ? float4(saturate(sr.g), saturate((pw.y - kn) / 16.0 + 0.5), saturate(sr.b), 1) : float4(0, 0, 0, 1); return o;
    }
    if (dbg == 24u) { o.mul = 0; o.add = float4(saturate(elev), saturate(elev) * 0.5, opacity / max(lf_ground.z, 1e-3), 1); return o; }
    if (dbg == 23u) { o.mul = 0; o.add = float4(fog_light_lookup(pix, zq) + fog_mist_ambient(wuv), 1); return o; }
    o.mul = float4(mul, 1);
    o.add = float4(max(add, 0.0), 0);
    return o;
}
[RootSignature(RSF)] CompOut PSFogApply(float4 pos : SV_Position) { return fog_apply(pos, false); }
[RootSignature(RSF)] CompOut PSFogApplyMS(float4 pos : SV_Position) { return fog_apply(pos, true); }
