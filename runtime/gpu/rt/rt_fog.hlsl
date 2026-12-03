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
    float4 lf_dbg;       // debug view (20 density, 21 flow, 22 ground level, 23 fog light), -, -, -
    float4 lf_counts;    // actors, blasts, sources, most the mist in a pool of light is raised towards the floor under it (art pass 2)
    float4 lf_scene;     // picture grid: W, H, 1 / W, 1 / H
    float4 lf_art;       // glowing art clear of the ground mist: share cleared (0 = off), brightness from, to, x the surround
    float4 lf_mist2;     // second hue of the ground mist (multiplier rgb, luminance 1) and how far the slow banks swing to it
    float4 lf_glow;      // art pass 2: the lights' glow: core of its inverse-square fall-off and its gain, held back inside this share of the reach, -
    float4 lf_day;       // art pass 3: paleness of the mist over a daylit floor (0 = off), share of the ground layer left before the focus (1 = all), aerial haze in the distance (0 = off), floor of the air's density between its banks
    float4 lf_cloud;     // art pass 3: cloud wisps (sky decks): opacity of the lower sheet (0 = none), their light against the brightest of the picture, view depth of the focus (smoothed), noise threshold (lower = more covered)
    float4 lf_cloud2;    // art pass 3: lower sheet's depth under the heroes' floor, upper sheet's height over it (units), noise tiles per unit, upper sheet's share of the opacity
    float4 lf_cloud3;    // art pass 3: the lower sheet shows where the surface lies beyond this x the focus depth (full at + 0.6), smoke pass: rising phase of the plumes' noise (tiles, wrapped), plume strength (0 = none), sources the smoke loop visits (1 + the last one that smokes)
    float4 lf_smoke[16]; // smoke pass: per source the sphere that holds all of its smoke (world centre, radius squared; none: -1e30), host-made (rt_volume.h)
    uint4 lf_u0;       // heap indices: height splat (UAV), candidate heights (UAV), scratch A (UAV), scratch B (UAV)
    uint4 lf_u1;         // ground level (UAV), ground level (SRV), flow of this frame (UAV), flow of this frame (SRV)
    uint4 lf_u2;         // flow of the previous frame (SRV), noise (SRV), noise (UAV), lit picture (SRV)
    uint4 lf_u3;         // picture grid (UAV), picture grid (SRV), bright art (UAV, half resolution), -
    float4 lf_actor[32]; // 16 actors: world position / radius, velocity / strength
    float4 lf_blast[16]; // 8 blasts: world position / radius, strength / age 0..1 / - / -
    float4 lf_src[32];   // 16 sources: world position / radius, ground amount / air amount / plume amount / plume height (smoke pass)
    uint4 lf_bn[256];    // 64 x 64 blue noise, 8 bit per entry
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

// ground level under a world position: x = level (world y), y = confidence 0..1
float2 fog_level(float2 xz) {
    Texture2D<float4> lv = ResourceDescriptorHeap[lf_u1.y];
    float2 c = xz / lf_map.x;
    float2 rel = c - lf_org.xy;
    float edge = min(min(rel.x, rel.y), min(lf_map.y - rel.x, lf_map.y - rel.y));
    float4 s = lv.SampleLevel(s_wrap, c * lf_map.z, 0);
    float w = smoothstep(0.0, 0.6, saturate(s.g)) * saturate(edge * 0.25);
    float known = s.g > 1e-3 ? s.r / s.g + lf_map.w : lf_floor.x;
    return float2(lerp(lf_floor.x, known, w), max(w, lf_floor.y));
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
    float billow = fog_fbm_t(u, 4, 11u);
    float second = fog_fbm_t(u, 5, 23u);
    float cells = saturate(fog_cells_t(u, 6, 37u) * 0.75 + 0.35 * fog_fbm_t(u, 8, 41u));
    float detail = 0.65 * fog_value_t(u * 8.0, 8, 53u) + 0.35 * fog_value_t(u * 16.0, 16, 59u);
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
    // the sky and the backdrop behind the level light no fog in front of the floor: a bright night sky or a lightning
    // flash in the same cell would lift the mist over a dark arena to grey. Geometry counts in full, the sky a little.
    w = fog_depth(q, ms) > 0.0 ? 1.0 : 0.04;
    return c;
}
void fog_scene(uint3 id, bool ms) {
    if (id.x >= (uint)lf_scene.x || id.y >= (uint)lf_scene.y) return;
    RWTexture2D<float4> sa = ResourceDescriptorHeap[lf_u3.x];
    // art pass 2: the light the fog scatters is the cell's brightness with its brightest quarter held at the 75th percentile
    // (a winsorised mean). The plain mean of linear light is ruled by small bright things (a lava seam, a torch flame, a
    // lightning-lit wall): mist over the dark rock round them took their light and lifted the dark levels (mount-b5, battle-h3);
    // those things light the fog through the froxel lights, near them. The plain mean's luminance stays in alpha for the rules
    // that ask how lit a place looks (the glow's limit, glowing art).
    float t[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};                   // the nine brightest geometry samples, brightest first
    uint ng = 0;
    float3 sum = 0.0;
    float wsum = 0.0;
    for (uint k = 0; k < 36; ++k) {
        float w;
        const float3 c = fog_scene_tap(id, k, ms, w);
        sum += c * w;
        wsum += w;
        if (w >= 1.0) {
            ++ng;
            float v = lum(c);
            [unroll] for (int i = 0; i < 9; ++i) { const float hi = max(t[i], v); v = min(t[i], v); t[i] = hi; }
        }
    }
    sum /= max(wsum, 1e-3);
    const uint top = clamp((ng + 3u) / 4u, 1u, 9u);
    float cap = 1e9;
    [unroll] for (uint i = 0; i < 9; ++i) if (i + 1u == top && ng > 0u) cap = t[i];
    float3 held = 0.0;
    for (uint k2 = 0; k2 < 36; ++k2) {
        float w;
        const float3 c = fog_scene_tap(id, k2, ms, w);
        const float l = lum(c);
        held += c * (w * (l > cap ? cap / l : 1.0));
    }
    held /= max(wsum, 1e-3);
    if (((uint)lf_dbg.y & 32u) != 0u) held = sum;                // diagnostic (GDL_SCENE_FOG_ABLATE 32): the plain mean, as before
    const float4 now = float4(held, lum(sum));
    const float4 prev = sa[id.xy];
    sa[id.xy] = lf.w > 0.5 ? now : lerp(prev, now, 0.25);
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
// Brightness of the lit picture at a pixel (bilinear over the half-resolution maxima of the art pass)
float fog_local_bright(float2 pix) {
    RWTexture2D<float> br = ResourceDescriptorHeap[lf_u3.z];
    const float2 g = pix * 0.5 - 0.5;
    const int2 b = (int2)floor(g), lim = int2((rtsize.xy + 1.0) * 0.5) - 1;
    const float2 f = g - b;
    return lerp(lerp(br[clamp(b, 0, lim)], br[clamp(b + int2(1, 0), 0, lim)], f.x),
                lerp(br[clamp(b + int2(0, 1), 0, lim)], br[clamp(b + int2(1, 1), 0, lim)], f.x), f.y);
}
// How much the art at a pixel glows by itself (0..1): bright, and clearly brighter than the picture round it (a sunlit floor or a
// lava field as a whole is lit, not glowing art; the mist over it stays). Bilinear over the half-resolution maxima.
float fog_art_glow(float2 pix, float surround) {
    if (lf_art.x <= 0.0) return 0.0;
    RWTexture2D<float> br = ResourceDescriptorHeap[lf_u3.z];
    const float2 g = pix * 0.5 - 0.5;
    const int2 b = (int2)floor(g), lim = int2((rtsize.xy + 1.0) * 0.5) - 1;
    const float2 f = g - b;
    const float v = lerp(lerp(br[clamp(b, 0, lim)], br[clamp(b + int2(1, 0), 0, lim)], f.x),
                         lerp(br[clamp(b + int2(0, 1), 0, lim)], br[clamp(b + int2(1, 1), 0, lim)], f.x), f.y);
    return smoothstep(lf_art.y, lf_art.z, v) * smoothstep(0.04, 0.22, v - lf_art.w * surround) * lf_art.x;
}
// The blurred picture at a position of the 3D window (0..1): rgb = the light the fog scatters (its brightest quarter held,
// fog_scene), a = the luminance of the plain mean (how lit the place looks)
float4 fog_scene_grid(float2 uv) {
    Texture2D<float4> sa = ResourceDescriptorHeap[lf_u3.y];
    const float2 ts = 1.0 / 32.0;                                // the grid uses W x H cells of a 32 x 32 texture
    float2 g = clamp(uv * lf_scene.xy, 0.5, lf_scene.xy - 0.5);
    float4 c = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        float2 o = float2(k & 1 ? 0.7 : -0.7, k & 2 ? 0.7 : -0.7);
        c += sa.SampleLevel(s_clamp, clamp(g + o, 0.5, lf_scene.xy - 0.5) * ts, 0);
    }
    return c * 0.25;
}
float3 fog_scene_colour(float2 uv) { return fog_scene_grid(uv).rgb; }
// Ambient light of the air there: the blurred picture taken as light (mostly its brightness: fog is pale, it does not take
// the colour of the floor under it), tinted
float3 fog_ambient_c(float3 c) { return lerp(c, lum(c), lf_amb.w) * lf_amb.rgb; }      // c = fog_scene_colour(uv), sampled once by the caller
float3 fog_ambient(float2 uv) { return fog_ambient_c(fog_scene_colour(uv)); }
// The ambient light of the ground mist (per unit of opacity). Mist reads by lying paler than the floor round it: in daylight
// and lit halls by the realm's share (lf_mist.w, about 1.8 x), in the dark only a little (lf_wind.w, about 1.25 x), so a dark
// floor stays dark under the mist and the mist shows where light reaches it (the lights' share, fog_light_lookup).
float3 fog_mist_ambient_c(float3 c) {     // c = fog_scene_colour(uv), sampled once by the caller
    float l = lum(c);
    float pale = lerp(lf_wind.w, lf_mist.w, smoothstep(0.03, 0.35, l));
    // art pass 3: over a daylit floor (the picture round it bright: the moody mood of the menu's Medium) the mist lies only a little
    // paler than the floor, so its banks read as soft light drifting over the sand or the grass, not a milky sheet (+17 luma)
    if (lf_day.x > 0.0) pale = lerp(pale, min(pale, lf_day.x), smoothstep(0.16, 0.40, l));
    return lf_mist.rgb * lerp(c, l, lf_amb.w) * pale;
}
float3 fog_mist_ambient(float2 uv) { return fog_mist_ambient_c(fog_scene_colour(uv)); }
// art pass 3: the light of a cloud bank (sky decks): sunlit white at the level of the brightest of the picture (the grid's plain
// mean at five places, so it does not follow the local texture), tinted by the mist
float3 fog_cloud_light(float b) {         // b = fog_scene_grid(uv).a, sampled once by the caller
    b = max(b, max(fog_scene_grid(float2(0.25, 0.3)).a, fog_scene_grid(float2(0.75, 0.3)).a));
    b = max(b, max(fog_scene_grid(float2(0.25, 0.7)).a, fog_scene_grid(float2(0.75, 0.7)).a));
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
    if (d <= 0.0) return;
    float3 p = fog_view_pos(px, d);
    float dr = fog_depth(px + int2(2, 0), ms), dd = fog_depth(px + int2(0, 2), ms);
    if (dr <= 0.0 || dd <= 0.0) return;
    float3 pr = fog_view_pos(px + int2(2, 0), dr), pd = fog_view_pos(px + int2(0, 2), dd);
    if (abs(pr.z - p.z) > 0.04 * p.z || abs(pd.z - p.z) > 0.04 * p.z) return;
    float3 n = normalize(cross(pd - p, pr - p));
    if (dot(n, p) > 0.0) n = -n;
    if (dot(n, fog_up()) < 0.82) return;                 // floors and gentle slopes only
    float3 pw = view_to_world(p);
    int2 wc = (int2)floor(pw.xz / lf_map.x);
    int2 rel = wc - int2(lf_org.xy);
    const int N = (int)lf_map.y;
    if (any(rel < 0) || any(rel >= N)) return;
    RWTexture2D<uint> acc = ResourceDescriptorHeap[lf_u0.x];
    uint enc = (uint)clamp((pw.y - lf_map.w) * 32.0 + 1048576.0, 1.0, 2097150.0);
    // Most pixels of a cell see the same floor, and thousands of them queue on the cell's one word: the atomic was 0.2-0.4 ms of a
    // 4K frame. A plain read first: where the cell already holds a height as low, the atomic would change nothing and is left out
    // (the value only ever falls within a frame, so a stale read can only cost the atomic it would have cost anyway).
    const int2 ct = fog_mod(wc, N);
    if (acc[ct] <= enc) return;
    InterlockedMin(acc[ct], enc);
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
        acc[t] = 0xFFFFFFFFu;
        return;
    }
    if (op == 1u) {
        RWTexture2D<uint> acc = ResourceDescriptorHeap[lf_u0.x];
        RWTexture2D<float4> cand = ResourceDescriptorHeap[lf_u0.y];
        RWTexture2D<float4> dst = ResourceDescriptorHeap[pc.w];
        float4 c = entered ? float4(0, 0, 0, 0) : cand[t];
        uint a = acc[t];
        acc[t] = 0xFFFFFFFFu;
        if (a != 0xFFFFFFFFu) {
            float h = ((float)a - 1048576.0) / 32.0;
            // a lower floor is believed at once, a higher one slowly (something standing on the floor is not the floor, and each
            // frame sees other pixels of the cell)
            c.x = c.y > 0.5 ? (h < c.x ? h : lerp(c.x, h, 0.03)) : h;
            c.y = 1.0;
        }
        cand[t] = c;
        dst[t] = c;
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
    {   // result: blur of the envelope, eased over time
        RWTexture2D<float4> src = ResourceDescriptorHeap[pc.z];
        RWTexture2D<float4> cand = ResourceDescriptorHeap[lf_u0.y];
        RWTexture2D<float4> level = ResourceDescriptorHeap[lf_u1.x];
        static const float k5[5] = {1.0, 4.0, 6.0, 4.0, 1.0};
        float sum = 0.0, wsum = 0.0;
        for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) {
            int2 w = wc + int2(x, y);
            if (any(w < org) || any(w >= org + N)) continue;
            float4 v = src[fog_mod(w, N)];
            if (v.y < 0.5) continue;
            float wt = k5[x + 2] * k5[y + 2];
            sum += v.x * wt; wsum += wt;
        }
        float4 prev = entered ? float4(0, 0, 0, 0) : level[t];
        float lvl = prev.y > 1e-3 ? prev.x / prev.y : 0.0, conf = prev.y;
        if (wsum > 0.0) {
            float target = sum / wsum;
            lvl = conf > 0.5 ? lerp(lvl, target, 0.2) : target;
            conf = 1.0;
        }
        float4 c = cand[t];
        level[t] = float4(lvl * conf, conf, c.x, c.y);
    }
}

// ---------------------------------------------------------------- flow field (wake of actors and blasts, sources)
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
    const float cell = lf_map.x, dt = lf.z;
    const float2 X = (float2(wc) + 0.5) * cell;
    // what the sources feed: the amount the fog rests at
    float target = 1.0;
    const uint ns = min((uint)lf_counts.z, 16u);
    for (uint s = 0; s < ns; ++s) {
        float4 a = lf_src[s * 2], b = lf_src[s * 2 + 1];
        float2 d = X - a.xz;
        target += b.x * exp(-dot(d, d) / max(a.w * a.w, 1e-3));
    }
    target = max(target, 0.12);      // smoke pass: clear zones round characters and pickups (negative ground amounts) thin, never empty
    if (entered) { cur[t] = float4(0, 0, target, 0); return; }
    const float2 uv = (float2(wc) + 0.5) * lf_map.z;
    const float tx = lf_map.z;
    float4 f0 = prev.SampleLevel(s_wrap, uv, 0);
    float4 f = prev.SampleLevel(s_wrap, uv - f0.xy * dt / cell * tx, 0);          // carried along its own velocity
    float4 fl = prev.SampleLevel(s_wrap, uv + float2(-tx, 0), 0), fr = prev.SampleLevel(s_wrap, uv + float2(tx, 0), 0);
    float4 fd = prev.SampleLevel(s_wrap, uv + float2(0, -tx), 0), fu = prev.SampleLevel(s_wrap, uv + float2(0, tx), 0);
    float2 v = f.xy;
    float rho = f.z, stir = f.w;
    const float div = ((fr.x - fl.x) + (fu.y - fd.y)) / (2.0 * cell);
    const float2 grad = float2(fr.z - fl.z, fu.z - fd.z) / (2.0 * cell);
    const float4 lap = fl + fr + fd + fu - 4.0 * f0;
    v += lap.xy * min(0.20, 2.5 * dt);                           // viscosity
    rho += lap.z * min(0.20, 1.2 * dt);
    rho *= clamp(1.0 - dt * div, 0.6, 1.4);                      // pushed fog piles up, thinned fog spreads
    v -= grad * (5.0 * cell * dt);                               // and flows back from thick to thin
    v *= exp(-dt / 0.9);
    rho = lerp(rho, target, 1.0 - exp(-dt / 2.6));
    stir *= exp(-dt / 1.6);
    const uint na = min((uint)lf_counts.x, 16u);
    for (uint a = 0; a < na; ++a) {
        float4 pr = lf_actor[a * 2], vs = lf_actor[a * 2 + 1];
        float2 d = X - pr.xz;
        float r = max(pr.w, 0.3) * 1.6;                                          // the parting reaches past the body
        float d2 = dot(d, d) / (r * r);
        if (d2 > 9.0) continue;
        float w = exp(-d2);
        float ring = w * d2 * 2.2;                                               // strongest at the edge of the body
        float speed = length(vs.xz);
        float2 out_dir = d / max(length(d), 1e-3);
        // towards the flow round a moving body: dragged along inside it, pushed aside at its edge
        float2 target = vs.xz * (0.85 * w) + out_dir * (speed * 0.6 * ring);
        v += (target - v) * saturate(max(w, ring) * vs.w * dt * 9.0);
        rho -= rho * saturate(w * vs.w * dt * (0.25 + speed * 0.75));           // the fog parts
        stir += speed * w * vs.w * dt;
    }
    const uint nb = min((uint)lf_counts.y, 8u);
    for (uint b = 0; b < nb; ++b) {
        float4 pr = lf_blast[b * 2], sa = lf_blast[b * 2 + 1];
        float2 d = X - pr.xz;
        float dist = length(d);
        float R = max(pr.w, 0.5);
        float front = R * (0.35 + 0.9 * sa.y);
        float ring = exp(-((dist - front) * (dist - front)) / (0.2 * R * R));
        float core = exp(-dist * dist / (front * front + 0.05));
        float fade = (1.0 - sa.y);
        v += d / max(dist, 1e-3) * (ring * sa.x * fade * R * 14.0 * dt);
        rho -= rho * saturate(core * sa.x * fade * dt * 6.0);
        stir += ring * sa.x * fade * dt * 6.0;
    }
    float vl = length(v);
    if (vl > 40.0) v *= 40.0 / vl;
    cur[t] = float4(v, clamp(rho, 0.0, 2.5), min(stir, 4.0));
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
    const float2 lv = fog_level(pw.xz);
    const float h = pw.y - lv.x;
    const float fall = lerp(0.30, 1.0, exp(-max(h, 0.0) / max(lf_air.y, 0.5)));     // thicker low; never empty higher up
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    const float3 q = pw * lf_scale.x - lf_off_air.xyz;
    float n = 0.60 * nz.SampleLevel(s_wrap, q + float3(0.0, lf_off_ev.x, 0.0), 0).r +
              0.40 * nz.SampleLevel(s_wrap, q * 2.0 + float3(0.37, -2.0 * lf_off_ev.x, 0.61), 0).g;
    if (lf_cap.w > 2.5) n = n * 0.8 + 0.2 * nz.SampleLevel(s_wrap, q * 4.0 + float3(0.11, 3.0 * lf_off_ev.x, 0.83), 0).a;
    const float shaped = saturate((n - 0.5) * lf_air.z + 0.5);
    sigma *= lf_air.x * fall * (lf_day.w + (2.0 - lf_day.w) * shaped);      // (art pass 3: the floor between the banks per realm, 0.10; clouds 0)
    // local sources: a dome of haze over each, breathing with the noise
    const uint ns = min((uint)lf_counts.z, 16u);
    for (uint s = 0; s < ns; ++s) {
        float4 a = lf_src[s * 2], b = lf_src[s * 2 + 1];
        if (b.y <= 0.0) continue;
        float3 d = pw - (a.xyz + float3(0.0, a.w * 0.7, 0.0));
        d.y *= 0.7;
        sigma += b.y * lf_air.w * exp(-dot(d, d) / max(a.w * a.w, 1e-3)) * (0.35 + 1.3 * shaped) / ext.x;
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
    RWTexture3D<float4> hist_prev = ResourceDescriptorHeap[u0.x];
    RWTexture3D<float4> hist_cur = ResourceDescriptorHeap[u0.y];
    const float frame = screen.w;
    const float z0 = slice_z(id.z), z1 = slice_z(id.z + 1.0);
    const uint cell = hash(id.x * 73856093u ^ id.y * 19349663u ^ id.z * 83492791u);
    // blue noise across the columns, decorrelated between slices, stepped through a low-discrepancy sequence in time
    const int2 bp = int2(id.xy) + int2(id.z * 7u, id.z * 13u);
    const float3 j0 = float3(fog_bn(bp), fog_bn(bp + int2(17, 41)), fog_bn(bp + int2(37, 11)));
    const uint samples = max((uint)lf.y, 1u);
    float4 now = 0.0;
    float3 p_mid = 0.0;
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
        if (si == 0) p_mid = p;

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
            float3 c = key.rgb * (henyey(dot(ray, light_dir.xyz), tune.z) * lf_wind.z);
            const float bound = lf_tint.z * lum(fog_scene_colour(uv)) / max(tune.y * lf_tint.x * lum(look.rgb), 1e-3);
            c *= min(1.0, bound / max(lum(c), 1e-5));
            const float w = lum(c);
            if (w > 1e-6) { wsum = w; pick_w = w; pick_c = c; pick_dir = light_dir.xyz; pick_reach = key.w; pick_key = true; }
        }
        const uint nl = min((uint)misc.x, 24u);
        for (uint i = 0; i < nl; ++i) {
            float4 pr = light_data[i * 3];
            float4 dk = light_data[i * 3 + 1];
            float4 ci = light_data[i * 3 + 2];
            if (dk.w > 0.5 || ci.w <= 0.0) continue;
            float3 delta = pr.xyz - p;
            float dist = length(delta);
            // the glow in the fog reaches past the range the light lights surfaces with, the further the stronger the light: a
            // spell's light sits under its own flames and sparks (drawn over the fog), and a halo no wider than them is never seen
            float range = min((pr.w > 0.0 ? pr.w : max(up_dir.w, 1.0) * 12.0) * lerp(0.8, 1.3, saturate(ci.w * 0.5)), ext.x * 0.35);
            if (dist <= 1e-3 || dist >= range) continue;
            float3 l = delta / dist;
            // art pass 2: the glow falls off as a light in real haze does, about as the inverse square past a small core
            // (k = lf_glow.x of the reach), windowed to zero at the reach, so the fog catches light near its sources and the
            // dark between them stays dark (the old (1 - d / reach)^2 was flat: a lava seam's or a lantern's glow reached a
            // third of the screen and lifted mount-b5 by 12 and battle-h3 by 8 luma levels). Inside lf_glow.z of the reach the
            // glow is held back: there the emitter's own art (a torch card with its painted halo, a lantern, a spell's flames,
            // drawn over the fog) already glows, and the fog's glow stacked on it turned flames into balls.
            const float x = dist / range;
            const float k2 = lf_glow.x * lf_glow.x;
            float fall = (1.0 - x * x) * (1.0 - x * x) * (k2 / (x * x + k2)) * smoothstep(lf_glow.z * 0.2, lf_glow.z, x) * lf_glow.y;
            // art pass: the lights' in-scatter follows the lighting mood as the key light does (lf_wind.z, 1 under arcade): under the
            // dark mood the world is dimmer, and full-strength glow brightened dark levels (lava caves, night battlefield)
            float3 c = ci.rgb * ci.w * fall * henyey(dot(ray, l), tune.z) * lf_wind.z;
            // art pass 2: a light that sits on a glow card (a torch or lantern flame with its painted halo, drawn over the fog)
            // carries its own scale in dk.x (FogLook::glow_card, scene_volume.inl): the card and the exposure's bloom already
            // make its halo, and the fog's glow on top turned the flames into balls
            if (dk.x > 0.0) c *= dk.x;
            // the game's own lights are pure white records that stay with the heroes and the room: in this fog they would hang a
            // white ball round every hero. Every tinted light (flames, lava, spells, blasts, the hero lights) counts in full.
            float peak = max(ci.r, max(ci.g, ci.b)), low = min(ci.r, min(ci.g, ci.b));
            c *= lerp(0.25, 1.0, saturate((1.0 - low / max(peak, 1e-3)) * 25.0));
            float reach = max(dist - min(range * 0.25, dist * 0.6), 1e-3);
            // the outer glow (past 0.8 of the surface range, faint after the fall-off) is occluded by the depth buffer even with
            // ray tracing (negative reach): rays from there skim long lava sheets and floors and tripled the froxel pass in the
            // Underworld; the depth buffer still stops it at every wall the camera sees
            if (dist > min((pr.w > 0.0 ? pr.w : max(up_dir.w, 1.0) * 12.0) * 0.8, ext.x * 0.28)) reach = -reach;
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
        // only the lights here: the ambient light (the picture round the froxel) is added per pixel in the apply pass, so the
        // lights' glow and the ambient veil take separate limits (a torch may glow in the haze, the haze may not lift the dark)
        now += float4(scatter * look.rgb * (tune.y * lf_tint.x) * sigma, sigma * look.w);
    }
    now /= samples;
    float4 outv = now;
    if (((uint)misc.y & 1u) != 0u) {
        float3 p = p_mid;
        float3 pp = float3(dot(c2p0.xyz, p) + c2p0.w, dot(c2p1.xyz, p) + c2p1.w, dot(c2p2.xyz, p) + c2p2.w);
        if (pp.z > vol.z) {
            float2 pxp = project_to(pp, viewp_prev);
            float2 uvp = (pxp - window.xy) / (window.zw - window.xy);
            float kp = vol.y * log(pp.z / vol.z) / log(vol.w / vol.z);
            float3 g = float3(uvp * grid.xy - 0.5, kp - 0.5);
            if (all(g > -0.5) && g.x < grid.x - 0.5 && g.y < grid.y - 0.5 && g.z < vol.y - 0.5) {
                int3 b = (int3)floor(g);
                float3 f = g - b;
                float4 h = 0.0;
                [unroll] for (int c = 0; c < 8; ++c) {
                    int3 o = int3(c & 1, (c >> 1) & 1, (c >> 2) & 1);
                    float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y) * (o.z ? f.z : 1.0 - f.z);
                    int3 q = clamp(b + o, int3(0, 0, 0), int3((int)W - 1, (int)H - 1, (int)D - 1));
                    h += hist_prev[uint3(q)] * w;
                }
                float dl = abs(lum(now.rgb) - lum(h.rgb)) / (lum(now.rgb) + lum(h.rgb) + 0.01);
                float alpha = clamp(0.035 + 0.4 * saturate(dl * 1.5 - 0.5), 0.035, 0.44);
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
    RWTexture3D<float4> hist_cur = ResourceDescriptorHeap[u0.y];
    RWTexture3D<float4> integ = ResourceDescriptorHeap[u0.z];
    RWTexture2D<float> coldepth = ResourceDescriptorHeap[u0.w];
    float2 uvc = (float2(id.xy) + 0.5) * grid.zw;
    float2 pix = lerp(window.xy, window.zw, uvc);
    float rl = length(pos_at(pix, 1.0));
    float3 acc = 0.0;
    float T = 1.0;
    for (uint k = 0; k < D; ++k) {
        float4 h = hist_cur[uint3(id.xy, k)];
        float len = (slice_z(k + 1.0) - slice_z(k)) * rl;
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
    RWTexture3D<float4> hist = ResourceDescriptorHeap[u0.y];
    RWTexture2D<float> coldepth = ResourceDescriptorHeap[u0.w];
    const int W = (int)grid.x, H = (int)grid.y, D = (int)vol.y;
    zq = clamp(zq, vol.z, vol.w);
    float t = vol.y * log2(zq / vol.z) / log2(vol.w / vol.z) - 0.5;
    int m0 = (int)floor(t);
    float fz = t - m0;
    float2 g = (pix - window.xy) / (window.zw - window.xy) * grid.xy - 0.5;
    int2 b = (int2)floor(g);
    float2 f = g - b;
    float4 acc = 0.0;
    const float inv_zq = 1.0 / max(zq, 1e-3);
    [unroll] for (int c = 0; c < 4; ++c) {
        int2 o = int2(c & 1, c >> 1);
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        int2 q = clamp(b + o, int2(0, 0), int2(W - 1, H - 1));
        float r = saturate(max(coldepth[q], 1e-3) * inv_zq);
        r *= r; r *= r; r *= r;
        w *= max(r, 0.02);
        float4 v0 = hist[uint3(q, clamp(m0, 0, D - 1))];
        float4 v1 = hist[uint3(q, clamp(m0 + 1, 0, D - 1))];
        acc += lerp(v0, v1, fz) * w;
    }
    return max(acc.rgb, 0.0) / max(acc.a, 1e-7) * look.w;
}

// The four froxel columns round a pixel and their weights (bilinear x the depth test against the column's nearest surface):
// the same for the air (volume_lookup, rt_volume.hlsl) and for the light near the surface (fog_light_lookup), so the apply
// pass works them out once
struct FogCols { int2 q[4]; float w[4]; };
FogCols fog_columns(float2 pix, float zq) {
    RWTexture2D<float> coldepth = ResourceDescriptorHeap[u0.w];
    const int W = (int)grid.x, H = (int)grid.y;
    zq = clamp(zq, vol.z, vol.w);
    float2 g = (pix - window.xy) / (window.zw - window.xy) * grid.xy - 0.5;
    int2 b = (int2)floor(g);
    float2 f = g - b;
    const float inv_zq = 1.0 / max(zq, 1e-3);
    FogCols c;
    [unroll] for (int k = 0; k < 4; ++k) {
        int2 o = int2(k & 1, k >> 1);
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        int2 q = clamp(b + o, int2(0, 0), int2(W - 1, H - 1));
        float r = saturate(max(coldepth[q], 1e-3) * inv_zq);
        r *= r; r *= r; r *= r;
        c.q[k] = q; c.w[k] = w * max(r, 0.02);
    }
    return c;
}
// volume_lookup (rt_volume.hlsl) over those columns
float4 fog_volume_lookup(FogCols cols, float zq) {
    RWTexture3D<float4> integ = ResourceDescriptorHeap[u0.z];
    const int D = (int)vol.y;
    zq = clamp(zq, vol.z, vol.w);
    float t = vol.y * log2(zq / vol.z) / log2(vol.w / vol.z);
    int m0 = min((int)floor(t), D - 1);
    float fz = t - m0;
    float4 acc = 0.0;
    float wsum = 0.0;
    [unroll] for (int c = 0; c < 4; ++c) {
        float4 v0 = m0 == 0 ? float4(0, 0, 0, 1) : integ[uint3(cols.q[c], m0 - 1)];
        float4 v1 = integ[uint3(cols.q[c], m0)];
        acc += lerp(v0, v1, fz) * cols.w[c];
        wsum += cols.w[c];
    }
    return acc / max(wsum, 1e-4);
}
// fog_light_lookup over those columns
float3 fog_light_lookup_c(FogCols cols, float zq) {
    RWTexture3D<float4> hist = ResourceDescriptorHeap[u0.y];
    const int D = (int)vol.y;
    zq = clamp(zq, vol.z, vol.w);
    float t = vol.y * log2(zq / vol.z) / log2(vol.w / vol.z) - 0.5;
    int m0 = (int)floor(t);
    float fz = t - m0;
    float4 acc = 0.0;
    [unroll] for (int c = 0; c < 4; ++c) {
        float4 v0 = hist[uint3(cols.q[c], clamp(m0, 0, D - 1))];
        float4 v1 = hist[uint3(cols.q[c], clamp(m0 + 1, 0, D - 1))];
        acc += lerp(v0, v1, fz) * cols.w[c];
    }
    return max(acc.rgb, 0.0) / max(acc.a, 1e-7) * look.w;
}

// The ground layer at a place: the height of its top (world y), the flow there, the confidence of the ground level and the
// curl of its wisps. The top rolls: slow banks that drift with the wind and are pushed by the wake. Between the banks it
// sinks below the ground level, so level floor shows through there while pits and stairs below that level stay filled.
float fog_ground_top(float2 xz, out float4 fl, out float conf, out float2 curl) {
    const float2 lv = fog_level(xz);
    conf = lv.y;
    fl = fog_flow(xz);
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    float2 qt = (xz - fl.xy * 0.35) * lf_scale.y - lf_off_gnd.xy;
    float4 nb = nz.SampleLevel(s_wrap, float3(qt.x, lf_off_ev.y, qt.y), 0);
    curl = (nb.ga - 0.5) * lf_noise.y;
    float bank = smoothstep(lf_noise.x - 0.10, lf_noise.x + 0.14, nb.r);
    return lv.x + lf_ground.y * (-0.35 + 1.75 * bank) * lerp(0.45, 1.0, saturate(fl.z));
}
// Density of the layer at a world position below that top, relative to a full bank: the profile (denser deeper) times the
// wisps (curled by the slow noise, stretched along the wind, dragged by the wake)
float fog_ground_wisps(float3 Q, float top, float4 fl, float2 curl) {
    float dep = (top - Q.y) / lf_ground.y;
    if (dep <= 0.0) return 0.0;
    float prof = 1.0 - exp(-1.7 * dep);
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    float2 along = lf_wind.xy, across = float2(-lf_wind.y, lf_wind.x);
    float2 xz = Q.xz - fl.xy * 0.5;
    float2 sw = float2(dot(xz, along) * 0.62, dot(xz, across) * 1.25);
    float3 qw = float3(sw.x, Q.y * 1.5, sw.y) * lf_scale.z - float3(lf_off_gnd.z, lf_off_ev.z, lf_off_gnd.w);
    qw.xz += curl;
    float w = 0.62 * nz.SampleLevel(s_wrap, qw, 0).b;
    w += 0.38 * nz.SampleLevel(s_wrap, qw * 2.0 + float3(0.31, 0.57, 0.13), 0).a;
    if (lf_cap.w > 2.5) w = w * 0.82 + 0.18 * nz.SampleLevel(s_wrap, qw * 4.0 + float3(0.71, 0.19, 0.43), 0).g;
    float contrast = saturate(lf_ground.w + 0.12 * fl.w);
    return prof * lerp(1.0, smoothstep(0.40, 0.66, w) * 1.9, contrast);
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
float4 fog_smoke(float3 cw, float3 sw, float3 amb) {
    // (the host counts the sources that smoke, lf_cloud3.w, and gives each a sphere that holds all of its smoke, lf_smoke: a
    // pixel whose view line passes outside it cannot reach x2 <= 6 below, so the source is skipped for it at once)
    const uint ns = min(min((uint)lf_counts.z, (uint)lf_cloud3.w), 16u);
    if (lf_cloud3.z <= 0.0 || ns == 0u) return 0.0;
    Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
    const float3 rd = sw - cw;
    const float rl2 = max(dot(rd, rd), 1e-4);
    const float3 rdn = rd * rsqrt(rl2);
    float keep = 1.0;
    for (uint s = 0; s < ns; ++s) {
        const float4 sph = lf_smoke[s];
        const float3 sx = cross(sph.xyz - cw, rdn);
        if (dot(sx, sx) > sph.w) continue;
        const float4 a = lf_src[s * 2], b = lf_src[s * 2 + 1];
        if (b.z == 0.0) continue;
        const bool puff = b.z < 0.0;
        // axis: a column from the source (plume) or a short upright segment through the puff's centre
        const float H = puff ? a.w * 0.5 : max(b.w, 1.0);
        const float3 p0 = puff ? a.xyz + float3(0.0, a.w * 0.45, 0.0) : a.xyz;
        const float3 ax = puff ? float3(0.0, H, 0.0) : float3(lf_wind.x * H * 0.8, H, lf_wind.y * H * 0.8);
        // closest points between the view segment (cw + rd u, u in 0..1) and the axis (p0 + ax t, t in 0..1)
        const float3 r = cw - p0;
        const float aa = dot(ax, ax), bb = dot(ax, rd), ee = dot(r, rd), ff = dot(r, ax);
        const float den = aa * rl2 - bb * bb;
        float u = den > 1e-6 ? saturate((bb * ff - ee * aa) / den) : 0.0;
        const float t = saturate((bb * u + ff) / max(aa, 1e-6));
        u = saturate((bb * t - ee) / rl2);
        const float3 pa = p0 + ax * t, pr = cw + rd * u;
        const float3 dd = pr - pa;
        const float w = puff ? a.w : a.w * (0.22 + 0.55 * t);
        const float x2 = dot(dd, dd) / max(w * w, 1e-3);
        if (x2 > 6.0) continue;
        const float prof = puff ? 1.0 : smoothstep(0.0, 0.14, t) * (1.0 - t) * (1.0 - t);
        const float3 qp = float3(pa.x / 7.0, pa.y * (0.6 / 7.0) - lf_cloud3.y, pa.z / 7.0) + float3(dd.x, dd.y * 0.6, dd.z) / 7.0;
        const float wn = nz.SampleLevel(s_wrap, qp + float3(0.31, 0.0, 0.57), 0).b;
        const float wisp = puff ? 0.45 + 1.1 * saturate((wn - 0.35) * 2.5) : 0.15 + 1.7 * saturate((wn - 0.40) * 3.0);
        // optical depth: density x the chord through the profile (sqrt(pi) w), at most a thin veil (fire 0.28, puffs 0.15: they drift over the fight)
        const float tau = abs(b.z) * lf_cloud3.z * 2.0 * exp(-x2) * prof * wisp * w * 1.77;
        keep *= 1.0 - min(1.0 - exp(-tau), puff ? 0.15 : 0.28);
    }
    const float op = 1.0 - keep;
    // soot: a little darker and greyer than the light round it, so it shows pale over dark stone and dark over a lit floor
    const float l = lum(amb);
    return float4(lerp(amb, l.xxx, 0.5) * 0.85, op);
}

CompOut fog_apply(float4 pos, bool ms) {
    CompOut o;
    int2 px = int2(pos.xy);
    o.add = float4(0, 0, 0, 0); o.mul = float4(1, 1, 1, 1);
    if (any(px < int2(window.xy)) || any(px >= int2(window.zw))) return o;
    const float d = fog_depth(px, ms);
    const uint dbg = (uint)lf_dbg.x;
    const float zq = d > 0.0 ? screen.z / d : vol.w;
    const float2 pix = float2(px) + 0.5 - jit.xy;
    const float2 wuv = (pix - window.xy) / (window.zw - window.xy);
    // ---- the air between the eye and the surface: the lights' glow (froxels) and the ambient light (the picture round it),
    // each under its own soft limit
    const FogCols cols = fog_columns(pix, zq);
    float4 v = fog_volume_lookup(cols, zq);
    float T = max(v.a, lf_tint.w);
    // the glow's limit falls where the picture round it is already lit: over a lantern-lit courtyard or a glowing exit pad the
    // haze would otherwise wash the art out; in the dark it keeps its full limit
    const float4 sg_grid = fog_scene_grid(wuv);
    const float surround = sg_grid.a;
    // art pass 2: the lights' glow is also limited against how lit the picture round it looks (lf_glow.w x the plain mean of
    // the picture grid, which counts the emitters themselves): near a torch, a lava seam or a spell the picture is lit and the
    // haze glows; over dark rock a few metres away the picture is dark and the haze stays dark, also where the light's glow
    // reaches but the world shows no light from it (no ray tracing, or a light the world's light maps do not carry)
    const float glow_rel = lf_glow.w * max(surround, 0.002);
    const float glow_room = min(1.0 / (1.0 + 2.5 * surround), glow_rel / max(lf_noise.z, 1e-4));
    // diagnostic (GDL_SCENE_FOG_ABLATE, tools only): 1 no air ambient, 2 no ground ambient, 4 no air lights, 8 no ground lights,
    // 16 no light-pool raise of the mist
    const uint abl = (uint)lf_dbg.y;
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
    const float haze_w = lerp(1.0 - lf_day.z, 1.0, far_k);
    T = 1.0 - (1.0 - T) * haze_w;      // the air near is clearer, not only less lit: its veil thins with its light
    float3 s = fog_soft(v.rgb, lf_noise.z * glow_room) * ((abl & 4u) ? 0.0 : 1.0) +
               fog_soft(air_amb * ((1.0 - v.a) / look.w) * haze_w, lf_cap.x) * ((abl & 1u) ? 0.0 : 1.0);
    // ---- the ground layer over the surface
    float opacity = 0.0;
    float3 sg = 0.0;
    float3 pw = 0.0;
    float elev = 1.0;                                                     // sine of the view's elevation over the floor
    if (d > 0.0 && lf_ground.x > 0.0) {
        const float3 p = fog_view_pos(px, d);
        pw = view_to_world(p);
        const float3 cw = float3(v2w0.w, v2w1.w, v2w2.w);
        const float3 dir = normalize(cw - pw);                         // towards the eye
        elev = dir.y;
        float4 fl;
        float conf;
        float2 curl;
        const float top = fog_ground_top(pw.xz, fl, conf, curl);
        const float fade = 1.0 - smoothstep(lf_floor.z, lf_floor.w, zq);
        // the shares of the layer that do not depend on the march (below: clear zones of the flow field, a low camera, daylight
        // depth): where they leave nothing, nothing of the layer is worked out
        const float thin_flow = smoothstep(0.08, 0.85, fl.z), thin_low = lerp(lf_scale.w, 1.0, smoothstep(0.30, 0.92, dir.y));
        const float thin_day = lerp(lf_day.y, 1.0, smoothstep(0.72, 1.12, zq / lf_cloud.z));
        if (pw.y < top && conf > 0.0 && fade > 0.0 && thin_flow * thin_low * thin_day > 0.0) {
            // the stretch of the view ray between the surface and the top of the layer above it: every step lies in the fog,
            // so the edge of a bank is as smooth as the top is
            // (a grazing view counts as no flatter than 30 degrees: a longer way through the layer would lift every bank to the
            // cap and leave one flat veil where the wisps were)
            float tmax = min((top - pw.y) / max(dir.y, 0.5), min(lf_ground.y * 12.0, length(cw - pw) * 0.9));
            const uint steps = (uint)lf_cap.z;
            const float j = fog_bn(px);
            float tau = 0.0;
            for (uint i = 0; i < steps; ++i) tau += fog_ground_wisps(pw + dir * (tmax * (i + j) / steps), top, fl, curl);
            tau *= lf_ground.x * clamp(fl.z, 0.0, 2.5) * conf * tmax / steps * fade;
            // fog pushed aside piles up at the rim of the wake and along the trail: there it may lie a third thicker than the cap
            // of the undisturbed layer, so the parting reads at the gameplay camera as a clear lane between thicker banks
            const float cap = lf_ground.z * lerp(1.0, 1.35, saturate(fl.z - 1.0));
            opacity = cap * (1.0 - exp(-tau / cap));
            // smoke pass: where the flow field rests thin (a clear zone round a character or a pickup, a fresh wake) the layer
            // thins in proportion even where a deep pit or a booth gives it a long column that would still reach the cap
            opacity *= thin_flow;
            // a low camera sees the layer edge-on: every bank overlaps the next and the floor of a whole arena sinks under one
            // veil. Below about 60 degrees of elevation the layer thins (to lf_scale.w at 15 degrees), so a low view of a boss
            // arena reads as clearly as the steep views of most levels.
            opacity *= thin_low;
            // art pass 3: daylight depth: the layer thins before the focus, so the floor at the heroes' feet stays clear and the banks
            // lie in the middle distance and beyond (lf_day.y = 1: everywhere)
            opacity *= thin_day;
            // glowing art under the layer (a fire ring, runes, a gem) shines through it: its light lights the mist round it
            opacity *= 1.0 - fog_art_glow(float2(px) + 0.5, surround);
            // its own shadow: what lies between the middle of the stretch and the key light dims it (thick banks are greyer inside,
            // thin edges and the side towards the light brighter)
            const float3 lw = fog_dir_to_world(light_dir.xyz);
            const float self = fog_ground_wisps(pw + dir * (tmax * 0.5) + lw * (lf_ground.y * 0.6), top, fl, curl);
            float shade = 1.10 - 0.34 * saturate(self * clamp(fl.z, 0.0, 2.5));
            // art pass: the mist's hue drifts between two colours with large slow banks (dream: violet and rose; Underworld:
            // smoke and ember; battlefield: smoke and dust), so a realm's mist is not one flat tint
            float3 hue = 1.0;
            // art pass: mist in a pool of light (a hero light, a lamp, a sunlit patch) is lit by the same light as the floor under
            // it, so it is never darker than that floor (the picture grid is blurred: a lit spot in a dark cell dimmed under its mist)
            float3 mist_amb = fog_mist_ambient_c(sg_grid.rgb);
            const float3 mist_base = mist_amb;
            {
                // at most 1.6 x: over saturated glowing art (a fire ring under lightning, whose surround is bright too) a full raise
                // laid a white sheet on it; and the mist thins over the brightest art, which outshines a thin layer
                const float lraw = fog_local_bright(float2(px) + 0.5), lb = lraw * 0.92, la = lum(mist_amb);
                // (art pass 2: at most lf_counts.w x, per level; 1 in the darkest rooms, where dark mist lies silhouetted on the pools)
                if (lb > la && (abl & 16u) == 0u) mist_amb *= clamp(lb / max(la, 1e-4), 1.0, max(lf_counts.w, 1.0));
                opacity *= 1.0 - 0.5 * smoothstep(0.72, 0.95, lraw);
            }
            if (lf_mist2.w > 0.0) {
                Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
                const float2 qh = pw.xz * (lf_scale.y * 0.45) - lf_off_gnd.xy * 0.6;
                const float hn = smoothstep(0.30, 0.70, nz.SampleLevel(s_wrap, float3(qh.x, lf_off_ev.y * 0.5 + 0.37, qh.y), 0).g);
                hue = lerp(1.0, lf_mist2.rgb, lf_mist2.w * hn);
            }
            // the layer scatters the lights the froxels found near the surface (shadowed) and the ambient light of the picture
            // round it, each under its own soft limit: it glows round a torch, a lava flow or a spell and stays dim away from them
            const float3 lights_g = fog_soft(fog_light_lookup_c(cols, zq) * (lf_tint.y * opacity * shade), lf_noise.w * glow_room) * ((abl & 8u) ? 0.0 : 1.0);
            const float3 amb_g = fog_soft(mist_amb * (opacity * shade) * hue, lf_cap.y) * ((abl & 2u) ? 0.0 : 1.0);
            const float3 base_g = fog_soft(mist_base * (opacity * shade) * hue, lf_cap.y) * ((abl & 2u) ? 0.0 : 1.0);
            // art pass 2: the mist's raise in a pool of light and the lights' glow in the layer are the same light (the floor
            // under the mist shows the pool the lamp makes): the layer takes the larger of the two, not their sum, which laid a
            // white-hot pool on the planks by battle-h3's low lantern
            sg = base_g + max(lights_g, max(amb_g - base_g, 0.0));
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
        const float3 cw = float3(v2w0.w, v2w1.w, v2w2.w);
        const float3 sw = d > 0.0 ? view_to_world(fog_view_pos(px, d)) : view_to_world(fog_view_pos(px, screen.z / vol.w));
        const float3 W = fog_cloud_light(surround);
        // (debug view 25: the painted sky of K3 / K4 lies at 2.5-3 x the focus depth, K1's island and K4's lower ship at 1.0-1.5;
        // a height test cannot tell them apart, K1's floor reference lies 20 units over its island)
        const float void_k = smoothstep(lf_cloud3.x, lf_cloud3.x + 0.6, zq / lf_cloud.z);
        Texture3D<float4> nz = ResourceDescriptorHeap[lf_u2.y];
        [unroll] for (int k = 0; k < 2; ++k) {
            const float hy = lf_floor.x + (k == 0 ? -lf_cloud2.x : lf_cloud2.y);
            const float a_max = k == 0 ? lf_cloud.x * void_k : (lf_cloud2.y > 0.0 ? lf_cloud.x * lerp(lf_cloud2.w, 1.0, void_k) : 0.0);
            const float tc = (hy - cw.y) / (sw.y - cw.y);
            if (a_max <= 0.0 || !(tc > 0.0 && tc < 1.0)) continue;
            const float2 xz = lerp(cw.xz, sw.xz, tc);
            // wisps: billows stretched along the wind, curled by a finer octave, drifting with the ground banks' offsets
            const float2 along = lf_wind.xy, across = float2(-lf_wind.y, lf_wind.x);
            float2 q = float2(dot(xz, along) * 0.55, dot(xz, across)) * lf_cloud2.z - float2(k == 0 ? lf_off_air.w : lf_off_ev.w, 0.0);
            const float4 n0 = nz.SampleLevel(s_wrap, float3(q.x, lf_off_ev.y + 0.29 * k, q.y), 0);
            q += (n0.ga - 0.5) * 0.35;
            const float n = 0.68 * n0.r + 0.32 * nz.SampleLevel(s_wrap, float3(q.x * 2.7, lf_off_ev.z + 0.61, q.y * 2.7), 0).b;
            const float a = a_max * smoothstep(lf_cloud.w, lf_cloud.w + 0.22, n);
            m_surf *= 1.0 - a;
            g_surf = g_surf * (1.0 - a) + W * a;
        }
    }
    {   // smoke pass: smoke over fires and lava, puffs after explosions (fog_smoke), in front of the ground layer and the clouds
        const float3 cw = float3(v2w0.w, v2w1.w, v2w2.w);
        const float3 sw = d > 0.0 ? view_to_world(fog_view_pos(px, d)) : view_to_world(fog_view_pos(px, screen.z / vol.w));
        const float4 sm = fog_smoke(cw, sw, sg_grid.rgb);
        m_surf *= 1.0 - sm.a;
        g_surf = g_surf * (1.0 - sm.a) + sm.rgb * sm.a;
    }
    const float3 mul = T * m_surf;
    float3 add = g_surf * T + s;
    add += (fog_bn(px + int2(23, 7)) - 0.5) / 255.0 * saturate(lum(add) * 40.0);      // dither against banding (fixed pattern)
    if (dbg == 20u) { o.mul = 0; o.add = float4(opacity / max(lf_ground.z, 1e-3), (1.0 - v.a) * 4.0, opacity > 0.0 ? 0.15 : 0.0, 1); return o; }
    if (dbg == 21u) {
        float4 fl = fog_flow(pw.xz);
        o.mul = 0; o.add = float4(0.5 + fl.x * 0.06, 0.5 + fl.y * 0.06, d > 0.0 ? fl.z * 0.4 : 0.0, 1); return o;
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
    if (dbg == 24u) { o.mul = 0; o.add = float4(saturate(elev), saturate(elev) * 0.5, opacity / max(lf_ground.z, 1e-3), 1); return o; }
    if (dbg == 23u) { o.mul = 0; o.add = float4(fog_light_lookup(pix, zq) + fog_mist_ambient(wuv), 1); return o; }
    o.mul = float4(mul, 1);
    o.add = float4(max(add, 0.0), 0);
    return o;
}
[RootSignature(RSF)] CompOut PSFogApply(float4 pos : SV_Position) { return fog_apply(pos, false); }
[RootSignature(RSF)] CompOut PSFogApplyMS(float4 pos : SV_Position) { return fog_apply(pos, true); }
