// Ray-traced lighting for the native scene renderer (docs/raytracing.md).
// Compiled offline to DXIL (shader model 6.6, inline ray queries, DXR 1.1) by tools/gpu/rt/build_rt_shaders.py;
// the bytecode is embedded in rt_shaders_dxil.h, so the game needs no shader compiler at run time.
//
// Space: everything is traced in the game's VIEW space of the current frame (x right, y up, z forward, units of the
// game). The top-level structure is rebuilt every frame from the model-view matrices of the drawn objects, so the
// G-buffer of the main pass (depth, view normal) needs no conversion.
//
// Signals (all at render resolution):
//   shadow visibility of the game's directional light, ambient occlusion (full rate);
//   diffuse bounce radiance (rgb), traced on one pixel of every 2x2 block per frame (rotating), reconstructed by a
//   depth / normal aware gather in the temporal pass;
//   emitted light (rgb, demodulated irradiance without albedo): the ReSTIR-selected dynamic light with its shadow
//   ray (full rate) plus the light of emissive surfaces (lava, torch meshes) found by the bounce rays.
// Denoiser: temporal accumulation along the motion vectors of the main pass with depth / normal rejection (variance
// clipping of the emitted light against moving lights), then edge-stopping a-trous iterations.
// Composite: dual-source blend into the colour target, before translucent draws. The game's shade terms are scaled
// (shadow, AO, bounce tint); the emitted light is added on the base texel (albedo x irradiance) with a soft knee.

#define RS "RootFlags(CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED), CBV(b0), RootConstants(num32BitConstants=12, b1), " \
           "SRV(t0), SRV(t1), SRV(t2), SRV(t3), SRV(t4), " \
           "StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_WRAP, addressV=TEXTURE_ADDRESS_WRAP), " \
           "StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"

cbuffer RtFrame : register(b0) {
    float4 viewp;        // xscale, yscale, xcenter (incl. widescreen offset), ycenter: game pixels, y up
    float4 screen;       // game width, game height (384), near, frame index
    float4 rtsize;       // target width, height, 1 / width, 1 / height
    float4 light_dir;    // view-space direction towards the light (unit), w = tan of the soft-shadow cone half angle
    float4 up_dir;       // view-space world up (unit), w = scene scale (typical object radius, game units)
    float4 radii;        // ao radius, gi radius, shadow max distance, normal offset factor
    float4 counts;       // ao rays, gi rays, shadows on (1), gi on (1)
    float4 strength;     // ao strength lit / prelit, ao strength light-mapped, gi strength, shadow strength on light-mapped
    float4 shadeg;       // lit scale, lit offset, pre-lit scale, pre-lit offset (0x80244EA0..)
    float4 light;        // game light vector (as captured), intensity
    float4 sky;          // radiance of rays that leave the scene (rgb), w = gi tint clamp
    float4 window;       // 3D window in target pixels: x0, y0, x1, y1
    float4 jit;          // projection jitter of this frame in pixels (x right, y down), zw = previous frame
    float4 temporal;     // max history (shadow/ao), max history (gi), depth tolerance, 1 = history valid
    float4 gi_ref;       // gi reference luminance, intensity clamp lo, hi, debug view (0 off, 1 shadow, 2 ao, 3 gi, 4 factor)
    float4 atmosphere;   // strength, per-realm scattering scale, fog enable, requested amount
    float4 quality;      // dynamic-light count, GI bounces, direct RT tier, RTGI tier
    uint4 srv0;          // heap SRV indices: depth, gbuffer, albedo, motion (targets of the main pass)
    uint4 u0;            // heap UAV indices: raw shadow/ao, raw gi, history shadow/ao (previous), history gi (previous)
    uint4 u1;            // history shadow/ao (this frame), history gi (this frame), depth+normal (this frame), (previous)
    uint4 u2;            // filtered shadow/ao, filtered gi, unused, unused
    uint4 u3;            // DLSS Ray Reconstruction guides: normals (UAV), specular albedo (UAV), 1 = write them, unused
    uint4 u4;            // current/previous ReSTIR reservoirs, opaque colour copy, material G-buffer
    float4 v2w0, v2w1, v2w2;   // view -> world rotation rows (world-space guide normals)
    float4 emit;         // emitted-light gain, emitted-light max history, emissive-surface gain, 1 = interleaved bounce
    uint4 u5;            // emitted light: raw (dynamic), raw (emissive surfaces), history (previous), history (this frame)
    uint4 u6;            // emitted light: filtered (composite input), light samples per pixel, raw emissive (RR), 1 = add it
    uint4 u7;            // emissive-surface light: history (previous), history (this frame); emitted light total (filter input)
    // 24 DynamicLight records: position/range, direction/kind, colour/intensity
    float4 light_data[72];
    // path tracing (docs/raytracing.md section 12)
    float4 pt0;          // tier (0 = off), sample budget, cache cell size (world units), frame
    float4 pt1;          // light candidates per pixel, cache rays per cell, bounce damping, light count
    float4 pt2;          // light grid near z, grid z slices per octave, cache emitter gain, cache light history
    uint4 pu0;           // heap UAV indices: radiance cache, light grid; cache slot mask; unused
    uint4 pu1;           // light grid size x, y, z; cache cells updated per frame
    float4 c2w0, c2w1, c2w2;   // view -> world rows (rotation + camera position)
    float4 w2v0, w2v1, w2v2;   // world -> view rows
    float4 pt3;          // composite soft knee of the emitted light (path tracing), light bounce damping in the cache, crowd easing, unused
    float4 pt4;          // bounce quality 0..3, bounce depth 1..4, translucent shadows level 0..2, reserved
#ifdef GDL_RELIGHT
    // Lighting mood and specular of the traced lights (scene_relight.h, docs/NEXTGEN_OPTIONS_relight.md). Only the Rl variants of
    // the shaders (tools/relight/build_rt_dxil.py) see these; without the macro this file is the code as it was.
    float4 rl0;          // baked-light curve s, p, floor; w = 1 while the mood applies (moody / dark, gameplay frame)
    float4 rl1;          // level of surfaces without baked light, actor ambient share, far-occluder shadow strength, actor self-shadow floor
    float4 rl2;          // bounce share on the light-mapped world, specular gain (0 = off), specular bound, emitter size in the lobe
    float4 rl3;          // scale of the vertex shade after the curve, roughness override of the specular lobe (0 = the G-buffer's; test),
                         // z unused, w = least composite factor of the light-mapped world (lightfix; shadows / occlusion keep the mood's floor)
#endif
};
// pass_flags: bit 0 filter shadow / AO (when direct RT is on), bit 1 filter the emitted light (src_dl -> dst_dl),
//             bit 2 filter the bounce (when RTGI is on)
cbuffer Pass : register(b1) { uint pass_step; uint pass_src; uint pass_dst; uint pass_flags; uint pass_src_gi; uint pass_dst_gi; uint pass_src_dl; uint pass_dst_dl;
                              uint pass_pad0; uint pass_pad1; uint pass_pad2; uint pass_pad3; };

RaytracingAccelerationStructure scene : register(t0);
// One record per (instance, geometry): InstanceID() + GeometryIndex().
struct GeoRecord {
    uint vbase;          // first vertex in the static vertex buffer (44-byte vertices)
    uint ibase;          // first index in the static index buffer
    uint tex;            // heap index of the base texture (0 = white)
    uint lm;             // heap index of the light map (0 = none)
    float2 uvs;          // base uv scale (Glide units -> 0..1)
    float2 lms;          // light-map uv scale
    float4 uvx;          // texture scroll: uv' = uv * xy + zw
    float4 c0;           // node brightness (x), alpha-test threshold (y), shade mode (z), class (w)
    float4 tint;         // average albedo of the base texture (rgb), cutout (a > 0)
    float4 material;     // class, roughness, metallic, emission of the surface for bounce rays (0 = not emissive)
};
StructuredBuffer<GeoRecord> geos : register(t1);
ByteAddressBuffer vbuf : register(t2);
ByteAddressBuffer ibuf : register(t3);
// Path tracing lights of this frame (view space): position + range, colour (peak 1) + intensity, emitter radius
struct PtLight { float4 pos_range; float4 color_intensity; float4 radius; };
StructuredBuffer<PtLight> pt_lights : register(t4);
SamplerState s_wrap : register(s0);
SamplerState s_clamp : register(s1);

static const float PI = 3.14159265;
// Instance mask for queries that are not shadow-visibility rays (AO, GI, path tracing, water): excludes the shadow-only translucent
// instances (mask bit 8, translucent_shadows) so they never occlude; trace_visibility(..) alone treats them as pass-through. All other
// instances carry bit 1 or 2, so with translucent shadows off this is identical to 0xFF.
static const uint RT_MASK_NO_TRANSLUCENT = 0xF7u;

// ---------------------------------------------------------------- helpers
uint hash(uint x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
float rnd(inout uint s) { s = hash(s); return (s & 0xFFFFFF) / 16777216.0; }
// interleaved gradient noise, scrambled per frame by the golden ratio: low-discrepancy across a pixel neighbourhood
float ign(float2 p, float frame) { p += frame * 5.588238; return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }

// the pixel of each 2x2 block that traces the bounce this frame: every pixel once in four frames, diagonal first
uint2 phase_offset() {
    static const uint2 kPhase[4] = {uint2(0, 0), uint2(1, 1), uint2(1, 0), uint2(0, 1)};
    return kPhase[(uint)screen.w & 3u];
}

float2 oct_wrap(float2 v) { return (1.0 - abs(v.yx)) * select(v.xy >= 0.0, 1.0, -1.0); }
float2 oct_encode(float3 n) { n /= (abs(n.x) + abs(n.y) + abs(n.z)); n.xy = n.z >= 0.0 ? n.xy : oct_wrap(n.xy); return n.xy; }
float3 oct_decode(float2 f) {
    float3 n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += select(n.xy >= 0.0, -t, t);
    return normalize(n);
}
void basis(float3 n, out float3 t, out float3 b) {
    float s = n.z >= 0 ? 1.0 : -1.0;
    float a = -1.0 / (s + n.z), c = n.x * n.y * a;
    t = float3(1.0 + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}
float3 cosine_dir(float3 n, float u1, float u2) {
    float r = sqrt(u1), phi = 2.0 * PI * u2;
    float3 t, b; basis(n, t, b);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(0.0, 1.0 - u1)));
}
// GGX (Trowbridge-Reitz) importance-sampled half vector around n; the path-tracing bounce uses it for the specular lobe
// (BSDF importance sampling of metal and glossy surfaces, docs/raytracing.md section 12). roughness is in [0, 1].
float3 ggx_dir(float3 n, float roughness, float u1, float u2) {
    const float a = max(roughness * roughness, 1e-3);
    const float phi = 2.0 * PI * u1;
    const float cos_theta = sqrt((1.0 - u2) / (1.0 + (a * a - 1.0) * u2));
    const float sin_theta = sqrt(max(0.0, 1.0 - cos_theta * cos_theta));
    float3 t, b; basis(n, t, b);
    return normalize(t * (cos(phi) * sin_theta) + b * (sin(phi) * sin_theta) + n * cos_theta);
}
// two halves in a word (exact for values read from half-precision targets)
uint pack_h2(float a, float b) { return f32tof16(a) | (f32tof16(b) << 16); }
float2 unpack_h2(uint u) { return float2(f16tof32(u), f16tof32(u >> 16)); }
float lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
#ifdef GDL_RELIGHT
// lighting mood: the baked level remapped as the scene shader does it (scene_relight.h relight_level / relight_lm)
bool rl_on() { return rl0.w > 0.5; }
float rl_level(float y) {
    const float t = rl0.x * pow(max(y, 1e-4), rl0.y);
    const float fl = rl0.z * y;                    // lightfix: the floor keeps a share of the arcade level (scene_relight.h)
    return min(y, sqrt(t * t + fl * fl));
}
float3 rl_light(float3 l) {
    const float y = max(l.r, max(l.g, l.b));
    return y > 1e-4 ? l * (rl_level(y) / y) : l;
}
#endif
float3 fresnel_schlick(float cos_theta, float3 f0) {
    return f0 + (1.0 - f0) * pow(1.0 - cos_theta, 5.0);
}
float ggx_distribution(float ndoth, float roughness) {
    float a = max(roughness * roughness, 0.02);
    float a2 = a * a;
    float d = ndoth * ndoth * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-5);
}
float smith_schlick(float ndotv, float ndotl, float roughness) {
    float k = max(roughness + 1.0, 0.02);
    k = k * k * 0.125;
    float gv = ndotv / max(ndotv * (1.0 - k) + k, 1e-5);
    float gl = ndotl / max(ndotl * (1.0 - k) + k, 1e-5);
    return gv * gl;
}

// view position of a target pixel centre from the reverse-Z depth (depth = near / z)
float3 view_pos(float2 pix, float depth) {
    float2 p = pix + 0.5 - jit.xy;                               // the unjittered projection
    float gx = p.x * screen.x * rtsize.z, gy = screen.y - p.y * screen.y * rtsize.w;
    float z = screen.z / max(depth, 1e-7);
    return float3((gx - viewp.z) * z / viewp.x, (gy - viewp.w) * z / viewp.y, z);
}

// G-buffer: rg = octahedral view normal; b = class * 4 + direct term; a = ambient term.
// albedo:   rgb = base texel colour, a = 1 - fog
// material: r = class / 255, g = roughness, b = metallic, a = emission
struct Surface {
    float3 p; float3 n; uint cls, material; float roughness, metallic, emission, direct, amb;
#ifdef GDL_CHAR_COMPOSITE   // the composite variant of character shading (build_rt_shaders.py: PSCompositeChar); without it the code is unchanged
    float cw;            // character shading: skin weight (lit / pre-lit classes) or armour reflection weight (class 7); 0 = not a character
#endif
    float3 albedo; float vis; bool valid;
};
Surface surface(int2 px) {
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    Texture2D<float4> gb = ResourceDescriptorHeap[srv0.y];
    Texture2D<float4> al = ResourceDescriptorHeap[srv0.z];
    Texture2D<float4> mat = ResourceDescriptorHeap[u4.w];
    Surface s;
    float d = dep.Load(int3(px, 0));
    float4 g = gb.Load(int3(px, 0));
    float4 a = al.Load(int3(px, 0));
    s.cls = (uint)floor(g.z * 0.25 + 1e-3);
    s.direct = g.z - s.cls * 4.0;
    float4 m = mat.Load(int3(px, 0));
    s.material = (uint)round(m.x * 255.0);
#ifdef GDL_CHAR_COMPOSITE
    s.cw = 0.0;
    if (s.material >= 32u && s.material < 56u) {   // character pixels (scene_shaders.h): 32 + q = skin, 48 + q = armour; q / 7 = weight
        s.cw = float(s.material & 7u) / 7.0;
        s.material = s.material >= 48u ? 7u : 2u;
    }
#endif
    s.roughness = m.y;
    s.metallic = m.z;
    s.emission = m.w;
    s.amb = g.w;
    s.n = oct_decode(g.xy);
    s.p = view_pos(px, d);
    s.albedo = a.rgb;
    s.vis = a.a;
    s.valid = d > 0.0 && s.cls != 0;
    return s;
}

// ---------------------------------------------------------------- dynamic-light terms and picks
// One light's contribution at a surface point: Lambert diffuse plus a bounded GGX lobe, WITHOUT the surface's albedo and
// without visibility. Every estimator and the brute-force reference (debug view 13) sum this same quantity.
struct LightTerm { float3 value; float3 dir; float distance; };
struct LightView { float3 view_dir; float ndotv; float roughness; float f0; float scene_range; };
LightView light_view(Surface s) {
    LightView lv;
    lv.roughness = max(s.roughness, 0.04);
    lv.f0 = lerp(0.04, 1.0, s.metallic);
    lv.view_dir = normalize(-s.p);
    lv.ndotv = max(dot(s.n, lv.view_dir), 1e-3);
    lv.scene_range = max(up_dir.w, 1.0) * 12.0;
    return lv;
}
bool light_term(Surface s, LightView lv, float4 pr, float4 ci, out LightTerm t) {
    t.value = 0.0; t.dir = 0.0; t.distance = 0.0;
    if (ci.w <= 0.0) return false;
    const float3 delta = pr.xyz - s.p;
    const float distance = length(delta);
    const float range = pr.w > 0.0 ? pr.w : lv.scene_range;
    if (distance <= 1e-3 || distance >= range) return false;
    const float3 ldir = delta / distance;
    const float ndotl = max(dot(s.n, ldir), 0.0);
    if (ndotl <= 0.0) return false;
    float falloff = saturate(1.0 - distance / range);
    falloff *= falloff;
    const float3 incoming = ci.rgb * (ci.w * falloff);
#ifdef GDL_RELIGHT
    // specular of the traced lights on: the signal is the plain irradiance; the composite applies the diffuse response and
    // evaluates the GGX lobe itself (rl_specular), so the lobe is neither blurred by the denoiser nor multiplied by the albedo
    if (rl2.y > 0.0) { t.value = incoming * ndotl; t.dir = ldir; t.distance = distance; return true; }
#endif
    const float3 half_dir = normalize(lv.view_dir + ldir);
    const float ndoth = max(dot(s.n, half_dir), 0.0);
    const float vdot_h = max(dot(lv.view_dir, half_dir), 0.0);
    const float f = lv.f0 + (1.0 - lv.f0) * pow(1.0 - vdot_h, 5.0);
    // GGX lobe relative to the Lambert lobe (x PI), bounded so that a sharp highlight cannot dominate the picture
    const float specular = min(ggx_distribution(ndoth, lv.roughness) * smith_schlick(lv.ndotv, ndotl, lv.roughness) * f /
                               (4.0 * lv.ndotv * ndotl) * PI, 6.0);
    t.value = incoming * ndotl * ((1.0 - s.metallic) * (1.0 - f) + specular);
    t.dir = ldir; t.distance = distance;
    return true;
}
// Low-discrepancy numbers of one pixel: a per-pixel offset advanced along the two-dimensional R2 sequence by the frame index
// (integer arithmetic, so the sequence stays exact over 65536 frames). The picks and the shadow-ray points of a pixel are
// then stratified over the frames of the temporal accumulation (error ~ 1/N instead of 1/sqrt(N) in a static view).
float2 r2_frac(int2 px, uint salt) {
    const uint h = hash(px.x * 1973u + px.y * 9277u + salt * 26699u + 0x9E3779B9u);
    const uint n = (uint)screen.w & 0xFFFFu;
    const uint x = h + n * 3242174889u, y = hash(h ^ 0x85EBCA6Bu) + n * 2447445414u;
    return float2(x >> 8, y >> 8) * (1.0 / 16777216.0);
}
// The candidates of a pixel (the lights that reach it) with their weights w_i = luminance of the unshadowed contribution.
// A pick with P(i) = w_i / W gives  value_i * W / w_i * visibility_i  as an unbiased estimate of the SUM over all candidates
// (E = sum_i w_i/W * value_i W / w_i vis_i): no temporal mass, no division by the candidate count. With two rays the brightest
// light is traced exactly (weight 1) and one more is picked among all the others (weight W_rest / w), which has the same
// expectation and less variance than two independent picks, because the dominant light is not subject to the pick.
static const uint kMaxCands = 24;
// First pass of the two-pass pick (no per-thread arrays): candidate count, weight sum in candidate order, the brightest candidate (the
// first one of the largest weight, as cands_add keeps it)
struct DlScan { uint n; uint top; float wtop; float wsum; };
DlScan dl_scan_init() { DlScan c; c.n = 0; c.top = 0; c.wtop = 0.0; c.wsum = 0.0; return c; }
void dl_scan_add(inout DlScan c, uint light, float3 value) {
    if (c.n >= kMaxCands) return;
    const float w = max(lum(value), 1e-5);
    if (c.n == 0 || w > c.wtop) { c.top = light; c.wtop = w; }
    c.wsum += w;
    ++c.n;
}
// Shadow-casting lights (the "shadowed lights" setting, u6.y = K): the K brightest candidates of a pixel are shaded exactly with
// their own shadow ray every frame, so every nearby torch / spell casts its own stable shadow at once; one pick proportional to
// the weight among the others (weight W_rest / w) keeps the estimate of the plain sum unbiased. The list lives in registers
// (unrolled, constant indices): insertion keeps the K largest weights in descending order, earlier candidates first on ties.
static const uint kMaxExact = 16;
struct DlTop { float w[kMaxExact]; uint idx[kMaxExact]; };
DlTop dl_top_init() { DlTop t; [unroll] for (uint j = 0; j < kMaxExact; ++j) { t.w[j] = -1.0; t.idx[j] = 0u; } return t; }
void dl_top_insert(inout DlTop t, uint k, uint light, float w) {
    float cw = w; uint ci = light;
    [unroll] for (uint j = 0; j < kMaxExact; ++j) {
        if (j < k && cw > t.w[j]) { const float tw = t.w[j]; const uint ti = t.idx[j]; t.w[j] = cw; t.idx[j] = ci; cw = tw; ci = ti; }
    }
}
// membership mask of the first nx entries (light indices < 128) and their weight sum
uint4 dl_top_mask(DlTop t, uint nx, out float wex) {
    uint4 m = uint4(0u, 0u, 0u, 0u);
    wex = 0.0;
    [unroll] for (uint j = 0; j < kMaxExact; ++j) {
        if (j < nx) {
            const uint li = t.idx[j];
            m |= select(uint4(0u, 1u, 2u, 3u) == ((li >> 5) & 3u).xxxx, uint4(1u, 1u, 1u, 1u) << (li & 31u), uint4(0u, 0u, 0u, 0u));
            wex += t.w[j];
        }
    }
    return m;
}
bool dl_in_mask(uint4 m, uint li) {
    const uint sw = (li >> 5) & 3u;
    const uint mw = sw == 0u ? m.x : sw == 1u ? m.y : sw == 2u ? m.z : m.w;
    return (mw & (1u << (li & 31u))) != 0u;
}
uint dl_exact_count() { return min(u6.y, kMaxExact); }
struct Cands { float w[kMaxCands]; uint idx[kMaxCands]; uint n; uint top; float wsum; };
Cands cands_init() { Cands c; c.n = 0; c.top = 0; c.wsum = 0.0; return c; }
void cands_add(inout Cands c, uint light, float3 value) {
    if (c.n >= kMaxCands) return;
    const float w = max(lum(value), 1e-5);
    c.w[c.n] = w; c.idx[c.n] = light;
    if (w > c.w[c.top]) c.top = c.n;
    c.wsum += w;
    ++c.n;
}
// candidate chosen by u in [0, 1) with probability w / total (the brightest one excluded when skip_top); total = the weight sum used
uint cands_pick(Cands c, float u, bool skip_top, out float total) {
    total = c.wsum - (skip_top ? c.w[c.top] : 0.0);
    const float target = u * total;
    float acc = 0.0;
    uint last = skip_top && c.top == 0 ? 1u : 0u;
    for (uint k = 0; k < c.n; ++k) {
        if (skip_top && k == c.top) continue;
        acc += c.w[k]; last = k;
        if (target < acc) break;
    }
    return last;
}

// ---------------------------------------------------------------- ray queries with alpha-tested geometry
float3 vtx_pos(uint i) { return asfloat(vbuf.Load3(i * 44)); }
float2 vtx_uv(uint i) { return asfloat(vbuf.Load2(i * 44 + 12)); }
float2 vtx_uv2(uint i) { return asfloat(vbuf.Load2(i * 44 + 20)); }
float3 vtx_nrm(uint i) { return asfloat(vbuf.Load3(i * 44 + 28)); }
float vtx_shade(uint i) { return asfloat(vbuf.Load(i * 44 + 40)); }
uint3 tri_indices(GeoRecord g, uint prim) {
    uint3 k = ibuf.Load3((g.ibase + prim * 3) * 4);
    return k + g.vbase;
}
float2 bary_uv(GeoRecord g, uint3 k, float2 b) {
    float2 uv = vtx_uv(k.x) * (1.0 - b.x - b.y) + vtx_uv(k.y) * b.x + vtx_uv(k.z) * b.y;
    return (uv * g.uvx.xy + g.uvx.zw) * g.uvs;
}
bool alpha_pass(uint inst_id, uint geo, uint prim, float2 b) {
    GeoRecord g = geos[inst_id + geo];
    if (g.tex == 0) return true;
    uint3 k = tri_indices(g, prim);
    Texture2D t = ResourceDescriptorHeap[g.tex];
    float a = t.SampleLevel(s_wrap, bary_uv(g, k, b), 0).a;
    return a > g.c0.y;
}

// visibility along a ray (any opaque hit ends it); mask selects instance groups (1 = light-mapped world, 2 = other, 8 = translucent)
// Binary (any hit blocks). Used when translucent shadows are off; byte-identical to before.
float trace_visibility_hard(float3 o, float3 d, float tmax, uint mask) {
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}
// Soft visibility (translucent shadows): a translucent instance (mask bit 8, GeoRecord.tint.w > 1.5) lets a share of the
// light through and the ray continues; an opaque or cut-out hit blocks it. Returns the surviving transmittance 0..1.
float trace_visibility_soft(float3 o, float3 d, float tmax, uint mask) {
    const float pass_through = pt4.z > 1.5 ? 0.4 : 0.7;   // high: 40% survives each translucent surface, low: 70%
    float trans = 1.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
    while (q.Proceed()) {
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) { q.Abort(); return 0.0; }
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            GeoRecord g = geos[q.CandidateInstanceID() + q.CandidateGeometryIndex()];
            if (g.tex != 0) {
                uint3 k = tri_indices(g, q.CandidatePrimitiveIndex());
                Texture2D t = ResourceDescriptorHeap[g.tex];
                if (t.SampleLevel(s_wrap, bary_uv(g, k, q.CandidateTriangleBarycentrics()), 0).a <= g.c0.y) continue;
            }
            if (g.tint.w > 1.5) { trans *= pass_through; continue; }   // translucent: pass through, keep marching
            q.CommitNonOpaqueTriangleHit();
            q.Abort();
            return 0.0;
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : trans;
}
float trace_visibility(float3 o, float3 d, float tmax, uint mask) {
    return (pt4.z > 0.5 && (mask & 0x08u) != 0u) ? trace_visibility_soft(o, d, tmax, mask) : trace_visibility_hard(o, d, tmax, mask);
}

// closest hit distance (or tmax) for ambient occlusion
float trace_distance(float3 o, float3 d, float tmax) {
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? q.CommittedRayT() : tmax;
}

// radiance leaving the closest surface along a ray: the surface as the game lights it (light map, vertex shade or the
// directional light with its shadow); miss: the sky term
// emitted: light of an emissive surface (lava, glowing meshes: GeoRecord.material.w), kept apart from the bounce
float3 shade_hit(GeoRecord g, uint primitive, float2 b, float3x4 transform, float3 d,
                 float3 hit_p, bool shadows, out float3 albedo, out float3 hit_n, out float3 emitted) {
    uint3 k = tri_indices(g, primitive);
    float3 w = float3(1.0 - b.x - b.y, b.x, b.y);
    albedo = g.tint.rgb;
    if (g.tex != 0) { Texture2D t = ResourceDescriptorHeap[g.tex]; albedo = t.SampleLevel(s_wrap, bary_uv(g, k, b), 2).rgb; }
    emitted = albedo * albedo * g.material.w;     // squared: the saturated core of the texture glows, its dark crust less
    hit_n = vtx_nrm(k.x) * w.x + vtx_nrm(k.y) * w.y + vtx_nrm(k.z) * w.z;
    float hn_len = length(hit_n);
    hit_n = hn_len > 1e-4 ? mul((float3x3)transform, hit_n) : -d;
    hit_n = normalize(hit_n);
    if (dot(hit_n, d) > 0) hit_n = -hit_n;
    float3 light_term;
    uint mode = (uint)g.c0.z;
    if (g.lm != 0) {
        float2 uv2 = (vtx_uv2(k.x) * w.x + vtx_uv2(k.y) * w.y + vtx_uv2(k.z) * w.z) * g.lms;
        Texture2D l = ResourceDescriptorHeap[g.lm];
        light_term = l.SampleLevel(s_clamp, uv2, 0).rgb;
#ifdef GDL_RELIGHT
        if (rl_on()) light_term = rl_light(light_term);      // lighting mood: the bounce sees the compressed baked light
#endif
    } else if (mode == 2 || mode == 4) {
        float sh = vtx_shade(k.x) * w.x + vtx_shade(k.y) * w.y + vtx_shade(k.z) * w.z;
        float v = mode == 4 ? sh * shadeg.z / 255.0 + shadeg.w + g.c0.x : shadeg.w + g.c0.x + shadeg.z * (1.0 - sh / 255.0);
        light_term = saturate(v / 255.0).xxx;
#ifdef GDL_RELIGHT
        if (rl_on() && g.material.w <= 0.0 && light_term.x < 0.98) light_term = (rl_level(light_term.x) * rl3.x).xxx;   // (full shade: skies, liquids)
#endif
    } else if (mode == 1 || mode == 3) {
        // the directional light, shadowed, plus the ambient offset
        float nl = max(0.0, dot(hit_n, light_dir.xyz));
        float direct = nl * shadeg.x * light.w / 255.0;
        if (shadows && direct > 0.0 && counts.z > 0.5) direct *= trace_visibility(hit_p + hit_n * up_dir.w * 0.02, light_dir.xyz, radii.z, 0xFF);
        light_term = saturate(direct + (shadeg.y + g.c0.x) / 255.0).xxx;
#ifdef GDL_RELIGHT
        if (rl_on()) light_term = saturate(direct + (shadeg.y + g.c0.x) / 255.0 * rl1.y).xxx;
#endif
    } else {
        light_term = (0.75).xxx;
#ifdef GDL_RELIGHT
        if (rl_on() && g.material.w <= 0.0) light_term *= rl1.x;
#endif
    }
    return albedo * light_term;
}

// ================================================================ path tracing: light sampling and the world radiance cache
// Cache cell (64 bytes in a raw buffer): 0 key (0 = empty), 4 frame last touched, 8 sample count, 12 packed octahedral world
// normal, 16 world position of the surface point (xyz), 32 irradiance of the lights (rgb, multi-bounce, units of the
// dynamic-light signal), 48 radiance of the game-lit surfaces (rgb, the multi-bounce part of the bounce).
static const uint PT_CELL = 64;
bool pt_on() { return pt0.x > 0.5; }
float3 cam_world() { return float3(c2w0.w, c2w1.w, c2w2.w); }
float3 view_to_world(float3 p) { return float3(dot(c2w0.xyz, p) + c2w0.w, dot(c2w1.xyz, p) + c2w1.w, dot(c2w2.xyz, p) + c2w2.w); }
float3 view_to_world_dir(float3 d) { return float3(dot(c2w0.xyz, d), dot(c2w1.xyz, d), dot(c2w2.xyz, d)); }
float3 world_to_view(float3 p) { return float3(dot(w2v0.xyz, p) + w2v0.w, dot(w2v1.xyz, p) + w2v1.w, dot(w2v2.xyz, p) + w2v2.w); }
float3 world_to_view_dir(float3 d) { return float3(dot(w2v0.xyz, d), dot(w2v1.xyz, d), dot(w2v2.xyz, d)); }
uint pack_oct(float3 n) { float2 e = oct_encode(n) * 0.5 + 0.5; return (uint)(saturate(e.x) * 65535.0 + 0.5) | ((uint)(saturate(e.y) * 65535.0 + 0.5) << 16); }
float3 unpack_oct(uint u) { return oct_decode(float2(u & 0xFFFFu, u >> 16) * (2.0 / 65535.0) - 1.0); }

// key of the cell of a world point: coarser cells further from the camera (up to 16x), six normal buckets
uint pt_key(float3 wp, float3 wn, out uint slot0, out float cell) {
    float dist = length(wp - cam_world());
    uint lod = (uint)clamp(floor(log2(max(dist / (pt0.z * 10.0), 1.0))), 0.0, 4.0);
    cell = pt0.z * (float)(1u << lod);
    int3 c = (int3)floor(wp / cell);
    float3 a = abs(wn);
    uint nb = (a.x >= a.y && a.x >= a.z) ? (wn.x >= 0.0 ? 0u : 1u) : (a.y >= a.z ? (wn.y >= 0.0 ? 2u : 3u) : (wn.z >= 0.0 ? 4u : 5u));
    uint h = hash((uint)c.x * 0x9E3779B1u + hash((uint)c.y * 0x85EBCA6Bu + hash((uint)c.z * 0xC2B2AE35u + lod * 8u + nb)));
    slot0 = hash(h ^ 0xB5297A4Du) & pu0.z;
    return h | 1u;
}
// New cells are queued (per frame parity) so that the update pass fills them the next frame instead of waiting for the sweep:
// the light grid buffer holds, after its cells, two counters and two lists of PT_NEW_MAX slot indices.
static const uint PT_NEW_MAX = 16384;
uint pt_new_counter(uint parity) { return pu1.x * pu1.y * pu1.z * 17u + parity; }
uint pt_new_list(uint parity) { return pu1.x * pu1.y * pu1.z * 17u + 4u + parity * PT_NEW_MAX; }
void pt_enqueue(uint slot) {
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    uint idx;
    grid.InterlockedAdd(pt_new_counter((uint)pt0.w & 1u) * 4u, 1u, idx);
    if (idx < PT_NEW_MAX) grid.Store((pt_new_list((uint)pt0.w & 1u) + idx) * 4u, slot);
}
// slot of the cell of a point (8-slot probe); insert: claim an empty or long-stale slot and record the surface point
uint pt_find(RWByteAddressBuffer cache, float3 wp, float3 wn, bool insert, out float cell) {
    uint slot0;
    const uint key = pt_key(wp, wn, slot0, cell);
    const uint frame = (uint)pt0.w;
    [unroll] for (uint k = 0; k < 8; ++k) {
        const uint slot = (slot0 + k) & pu0.z;
        const uint base = slot * PT_CELL;
        const uint cur = cache.Load(base);
        if (cur == key) { if (insert && frame - cache.Load(base + 4) >= 8u) cache.Store(base + 4, frame); return slot; }
        if (!insert) { if (cur == 0) return ~0u; continue; }
        if (cur == 0 || frame - cache.Load(base + 4) > 90u) {
            uint old;
            cache.InterlockedCompareExchange(base, cur, key, old);
            if (old == cur) {
                cache.Store(base + 4, frame); cache.Store(base + 8, 0u);
                cache.Store(base + 12, pack_oct(wn)); cache.Store3(base + 16, asuint(wp));
                cache.Store3(base + 32, uint3(0, 0, 0)); cache.Store3(base + 48, uint3(0, 0, 0));
                pt_enqueue(slot);
                return slot;
            }
            if (old == key) return slot;
        }
    }
    return ~0u;
}
bool pt_read(RWByteAddressBuffer cache, uint slot, out float3 e_light, out float3 l_gi) {
    const uint base = slot * PT_CELL;
    e_light = asfloat(cache.Load3(base + 32)); l_gi = asfloat(cache.Load3(base + 48));
    return cache.Load(base + 8) > 0u;
}
// cache radiance at a surface point of a ray hit: the cell of the point (inserted when new, so that it gets filled)
bool pt_hit(float3 view_p, float3 view_n, bool insert, out float3 e_light, out float3 l_gi) {
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    float cell;
    const uint slot = pt_find(cache, view_to_world(view_p), view_to_world_dir(view_n), insert, cell);
    e_light = 0.0; l_gi = 0.0;
    return slot != ~0u && pt_read(cache, slot, e_light, l_gi);
}
// cache radiance at a visible surface point: a random neighbour in the tangent plane (the cell grid is filtered stochastically,
// the denoiser integrates it), the point's own cell as the fallback; the own cell is inserted
bool pt_query(float3 view_p, float3 view_n, inout uint seed, out float3 e_light, out float3 l_gi) {
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    const float3 wp = view_to_world(view_p), wn = view_to_world_dir(view_n);
    float cell, cell_j;
    const uint self_slot = pt_find(cache, wp, wn, true, cell);
    float3 t, b; basis(wn, t, b);
    e_light = 0.0; l_gi = 0.0;
    float3 acc_e = 0.0, acc_g = 0.0, e, g;
    float n = 0.0;
    // two random neighbours in the tangent plane: the cell grid is filtered stochastically (the denoiser integrates it)
    [unroll] for (uint k = 0; k < 2; ++k) {
        const float2 j = float2(rnd(seed), rnd(seed)) - 0.5;
        const uint nb = pt_find(cache, wp + (t * j.x + b * j.y) * cell * 1.1, wn, false, cell_j);
        if (nb != ~0u && pt_read(cache, nb, e, g)) { acc_e += e; acc_g += g; n += 1.0; }
    }
    if (n > 0.0) { e_light = acc_e / n; l_gi = acc_g / n; return true; }
    return self_slot != ~0u && pt_read(cache, self_slot, e_light, l_gi);
}

// Effect lights of one emitter come as several overlapping sprites / strips (lava sheets, fire walls): adding them all at full
// strength overlights the scene, so the sum is eased by the number of lights that reach the point (1 light: unchanged)
float pt_crowd(float contributing) { return 1.0 / (1.0 + pt3.z * max(contributing - 1.0, 0.0)); }
float shadow_reach_r(float range, float distance) {
    return max(distance - min(max(range, 1e-3) * 0.25, distance * 0.6), 1e-3);
}
// visibility of a random point of the light's emitter sphere (soft area-light shadow); the ray stops short of the emitter mesh
float pt_shadow(float3 origin, uint light, inout uint seed) {
    PtLight l = pt_lights[light];
    float3 to = l.pos_range.xyz - origin;
    float d = max(length(to), 1e-4);
    float3 dir = to / d, t, b;
    basis(dir, t, b);
    float a = 2.0 * PI * rnd(seed), r = sqrt(rnd(seed)) * l.radius.x;
    float3 v = l.pos_range.xyz + (t * cos(a) + b * sin(a)) * r - origin;
    float dd = max(length(v), 1e-4);
    return trace_visibility(origin, v / dd, shadow_reach_r(l.pos_range.w, dd), 0xFF);
}
// the same with the sample point of the emitter sphere given (u in [0, 1)^2: stratified over the frames, see r2_frac)
float pt_shadow_u(float3 origin, uint light, float2 u) {
    PtLight l = pt_lights[light];
    float3 to = l.pos_range.xyz - origin;
    float d = max(length(to), 1e-4);
    float3 dir = to / d;
    if (l.radius.x <= 1e-4) return trace_visibility(origin, dir, shadow_reach_r(l.pos_range.w, d), 0xFF);
    float3 t, b;
    basis(dir, t, b);
    float a = 2.0 * PI * u.x, r = sqrt(u.y) * l.radius.x;
    float sa, ca; sincos(a, sa, ca);
    float3 v = to + (t * ca + b * sa) * r;
    float dd = max(length(v), 1e-4);
    return trace_visibility(origin, v / dd, shadow_reach_r(l.pos_range.w, dd), 0xFF);
}
// irradiance of the lights at a view-space point (Lambert, no albedo): a weighted reservoir over every light, one soft shadow
// ray for the selected one. Used where no light grid cell exists: ray hit points of the cache update and of reflections.
float3 pt_light_at(float3 p, float3 n, inout uint seed) {
    const uint count = (uint)pt1.w;
    float wsum = 0.0, selp = 0.0, crowd = 0.0;
    uint sel = ~0u;
    float3 selv = 0.0;
    const float scene_range = max(up_dir.w, 1.0) * 12.0;
    for (uint i = 0; i < count; ++i) {
        PtLight l = pt_lights[i];
        float3 delta = l.pos_range.xyz - p;
        float dist = length(delta);
        float range = l.pos_range.w > 0.0 ? l.pos_range.w : scene_range;
        if (dist <= 1e-3 || dist >= range || l.color_intensity.w <= 0.0) continue;
        float nl = max(dot(n, delta / dist), 0.0);
        if (nl <= 0.0) continue;
        float f = saturate(1.0 - dist / range);
        float3 v = l.color_intensity.rgb * (l.color_intensity.w * f * f * nl);
        float pdf = max(lum(v), 1e-5);
        wsum += pdf; crowd += 1.0;
        if (rnd(seed) < pdf / wsum) { sel = i; selv = v; selp = pdf; }
    }
    if (sel == ~0u) return 0.0;
    return selv * (wsum / selp) * pt_shadow(p, sel, seed) * pt_crowd(crowd);
}

// light grid cell (view-space froxel) of a pixel
uint pt_grid_cell(int2 px, float z) {
    float2 f = (float2(px) + 0.5 - window.xy) / max(window.zw - window.xy, 1.0);
    uint cx = min((uint)(saturate(f.x) * pu1.x), pu1.x - 1u), cy = min((uint)(saturate(f.y) * pu1.y), pu1.y - 1u);
    uint cz = (uint)clamp(log2(max(z, pt2.x) / pt2.x) * pt2.y, 0.0, (float)(pu1.z - 1u));
    return (cz * pu1.y + cy) * pu1.x + cx;
}
// dynamic lights of the pixel as irradiance (demodulated): the most important lights of the pixel's grid cell are
// evaluated exactly, the sum over them is estimated with one pick (two rays on High: the brightest light exactly plus one pick
// among the rest) and soft shadow rays to the emitter spheres: an unbiased estimate of the plain sum of the cell's lights.
// Picks and shadow-ray points are stratified over the frames (r2_frac).
float3 trace_dynamic_lighting_pt(Surface s, float3 ray_origin, int2 px, inout uint seed) {
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x];
    const uint base = pt_grid_cell(px, s.p.z) * 17u;
    const uint n = min(min(grid.Load(base * 4u), (uint)pt1.x), kMaxCands);
    const LightView lv = light_view(s);
    const uint kx = dl_exact_count();
    // the same estimator as with a candidate list (cands_add / cands_pick), in two passes over the cell's lights without one: the weight
    // sum and the brightest lights first, then the pick walks the cumulative weights again (each weight recomputed bit for bit); the
    // per-thread candidate arrays lived in local memory and cost more than the recomputation
    DlScan c = dl_scan_init();
    DlTop top = dl_top_init();
    for (uint k = 0; k < n; ++k) {
        const uint i = grid.Load((base + 1u + k) * 4u);
        PtLight l = pt_lights[i];
        LightTerm t;
        if (light_term(s, lv, l.pos_range, l.color_intensity, t)) {
            if (kx > 0u) dl_top_insert(top, kx, i, max(lum(t.value), 1e-5));
            dl_scan_add(c, i, t.value);
        }
    }
    const uint dbgv = (uint)gi_ref.w;
    if (dbgv == 8u) return float3(n / 16.0, 0.0, 0.0);
    if (dbgv == 9u) return c.wsum.xxx;
    if (c.n == 0) { if (atmosphere.x > 0.0) current_reservoir[px] = 0.0; return 0.0; }
    const float2 u_pick = r2_frac(px, 1u);
    float3 direct = 0.0;
    uint shown = 0u;
    LightTerm t;
    const uint nx = min(kx, c.n);
    float wex;
    const uint4 exmask = dl_top_mask(top, nx, wex);
    // the pick among the lights not shaded exactly: the candidate where the cumulative weight first exceeds u x total
    if (c.n > nx) {
        const float total = max(c.wsum - wex, 1e-5);
        const float target = (nx > 0u ? u_pick.y : u_pick.x) * total;
        float acc = 0.0, wsel = 0.0;
        uint sel = 0u;
        for (uint k = 0; k < n; ++k) {
            const uint i = grid.Load((base + 1u + k) * 4u);
            if (dl_in_mask(exmask, i)) continue;
            PtLight l = pt_lights[i];
            LightTerm tk;
            if (!light_term(s, lv, l.pos_range, l.color_intensity, tk)) continue;
            const float w = max(lum(tk.value), 1e-5);
            acc += w; sel = i; wsel = w; t = tk;
            if (target < acc) break;
        }
        if (nx == 0u && dbgv == 10u) return t.value * (total / wsel);
        direct = t.value * (total / wsel) * pt_shadow_u(ray_origin, sel, r2_frac(px, 4u));
        shown = sel;
    }
    // the brightest lights, each with its own soft shadow ray
    [unroll] for (uint j = 0; j < kMaxExact; ++j) {
        if (j < nx) {
            const uint li = top.idx[j];
            PtLight lt = pt_lights[li];
            if (light_term(s, lv, lt.pos_range, lt.color_intensity, t))
                direct += t.value * pt_shadow_u(ray_origin, li, r2_frac(px, 3u + 8u * j));
        }
    }
    if (nx > 0u) shown = top.idx[0];
    if (dbgv == 10u) return float3(0, 0, 0);
    if (atmosphere.x > 0.0) current_reservoir[px] = float4(shown + 1u, c.wsum, c.n, c.wtop);     // read only by the per-pixel scatter
    return direct * pt_crowd((float)c.n);
}

float3 trace_radiance(float3 o, float3 d, float tmax, bool second_bounce, inout uint seed, out float3 emitted, bool with_lights) {
    emitted = 0.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return sky.rgb;
    GeoRecord g = geos[q.CommittedInstanceID() + q.CommittedGeometryIndex()];
    float3 hit_p = o + d * q.CommittedRayT();
    float3 albedo, hit_n;
    float3 radiance = shade_hit(g, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(),
                                q.CommittedObjectToWorld3x4(), d, hit_p, true, albedo, hit_n, emitted);
    // emissive surfaces fade with distance like a bounded area light (the bounce radius is the range)
    emitted *= saturate(1.0 - q.CommittedRayT() / tmax);
    if (pt_on()) {
        // path tracing: the transport beyond this hit comes from the world cache (multi-bounce, not limited to the screen):
        // the radiance of the game-lit surfaces around it; for reflections also the light of the lamps / emitters it sees
        float3 hit_e, hit_g;
        const float3 off_p = hit_p + hit_n * max(up_dir.w * 0.02, 0.01);
        if (pt_hit(off_p, hit_n, false, hit_e, hit_g)) radiance += albedo * hit_g * pt1.z;   // lookup only: the pixels and the update rays fill the cache
        else hit_e = 0.0;
        if (with_lights) radiance += albedo * (pt_light_at(off_p, hit_n, seed) + hit_e) * pt3.y;
    }
    if (second_bounce) {
        float second_u = rnd(seed), second_v = rnd(seed);
        float3 second_dir = cosine_dir(hit_n, second_u, second_v);
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q2;
        RayDesc r2;
        r2.Origin = hit_p + hit_n * max(up_dir.w * 0.02, 0.01);
        r2.Direction = second_dir; r2.TMin = 0.0; r2.TMax = radii.y;
        q2.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r2);
        while (q2.Proceed()) {
            if (q2.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                alpha_pass(q2.CandidateInstanceID(), q2.CandidateGeometryIndex(), q2.CandidatePrimitiveIndex(),
                           q2.CandidateTriangleBarycentrics()))
                q2.CommitNonOpaqueTriangleHit();
        }
        float3 incoming = sky.rgb;
        if (q2.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            GeoRecord g2 = geos[q2.CommittedInstanceID() + q2.CommittedGeometryIndex()];
            float3 second_albedo, second_normal, second_emitted;
            incoming = shade_hit(g2, q2.CommittedPrimitiveIndex(), q2.CommittedTriangleBarycentrics(),
                                 q2.CommittedObjectToWorld3x4(), second_dir, r2.Origin + second_dir * q2.CommittedRayT(),
                                 false, second_albedo, second_normal, second_emitted);
            emitted += albedo * second_emitted * 0.48 * saturate(1.0 - q2.CommittedRayT() / radii.y);
        }
        // Half of the primary samples carry this term. Compensate for the
        // sample count and keep the extra transport below the baked lighting.
        radiance += albedo * incoming * 0.48;
    }
    return radiance;
}

// Length of a shadow ray towards dynamic light i at the given distance: the light position is the centre of its
// emitter, so the ray stops short by about the emitter's size (a quarter of its effective range).
float shadow_reach(uint i, float distance) {
    float range = max(light_data[i * 3].w, 1e-3);
    return max(distance - min(range * 0.25, distance * 0.6), 1e-3);
}

// Emitted light of the dynamic lights (torches, spells, effect lights) arriving at the surface, demodulated: the
// irradiance (incoming x cos) with a specular share, WITHOUT the surface's albedo, so that the denoiser filters a smooth
// signal and the composite multiplies the texture back. An unbiased estimate of the plain sum over the bounded light set
// (docs/raytracing.md section 12.6): one pick proportional to the unshadowed contribution and one hard shadow ray; Ultra
// traces the brightest light exactly and one pick among the others. The temporal denoiser accumulates the estimate; the picks
// are stratified over its frames (r2_frac).
float3 trace_dynamic_lighting(Surface s, float3 ray_origin, int2 px, inout uint seed) {
    const LightView lv = light_view(s);
    const uint light_count = min((uint)quality.x, kMaxCands);
    const uint kx = dl_exact_count();
    // two passes without a candidate list (see trace_dynamic_lighting_pt): weight sum and brightest lights, then the pick
    DlScan c = dl_scan_init();
    DlTop top = dl_top_init();
    for (uint i = 0; i < light_count; ++i) {
        const float4 pr = light_data[i * 3];
        const float4 dk = light_data[i * 3 + 1];
        const float4 ci = light_data[i * 3 + 2];
        if (dk.w > 0.5) continue;
        LightTerm t;
        if (light_term(s, lv, pr, ci, t)) {
            if (kx > 0u) dl_top_insert(top, kx, i, max(lum(t.value), 1e-5));
            dl_scan_add(c, i, t.value);
        }
    }
    RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x];
    if (c.n == 0) { if (atmosphere.x > 0.0) current_reservoir[px] = 0.0; return 0.0; }
    const float2 u_pick = r2_frac(px, 1u);
    float3 direct = 0.0;
    uint shown = 0u;
    LightTerm t;
    const uint nx = min(kx, c.n);
    float wex;
    const uint4 exmask = dl_top_mask(top, nx, wex);
    if (c.n > nx) {
        const float total = max(c.wsum - wex, 1e-5);
        const float target = (nx > 0u ? u_pick.y : u_pick.x) * total;
        float acc = 0.0, wsel = 0.0;
        uint sel = 0u;
        for (uint i = 0; i < light_count; ++i) {
            if (dl_in_mask(exmask, i)) continue;
            if (light_data[i * 3 + 1].w > 0.5) continue;
            LightTerm tk;
            if (!light_term(s, lv, light_data[i * 3], light_data[i * 3 + 2], tk)) continue;
            const float w = max(lum(tk.value), 1e-5);
            acc += w; sel = i; wsel = w; t = tk;
            if (target < acc) break;
        }
        direct = t.value * (total / wsel) * trace_visibility(ray_origin, t.dir, shadow_reach(sel, t.distance), 0xFF);
        shown = sel;
    }
    // the brightest lights, each with its own shadow ray; the light sits inside its emitter (flame mesh, lava sheet): the
    // shadow ray stops at the emitter's extent
    [unroll] for (uint j = 0; j < kMaxExact; ++j) {
        if (j < nx) {
            const uint li = top.idx[j];
            if (light_term(s, lv, light_data[li * 3], light_data[li * 3 + 2], t))
                direct += t.value * trace_visibility(ray_origin, t.dir, shadow_reach(li, t.distance), 0xFF);
        }
    }
    if (nx > 0u) shown = top.idx[0];
    if (atmosphere.x > 0.0) current_reservoir[px] = float4(shown + 1u, c.wsum, c.n, c.wtop);     // read only by the per-pixel scatter
    return direct * pt_crowd((float)c.n);
}

// ---------------------------------------------------------------- brute-force reference (debug views 12 / 13)
// The plain sum over every light of lobe x shadow ray, with the same lobe and the same visibility model as the estimators:
// the unbiased estimators must reproduce its mean (tools/gpu/rt/rt_estimator_check.py). Encoded for the 8-bit debug picture
// as log2(1 + v) / 6 per channel.
float3 reference_lights(Surface s, float3 ray_origin, inout uint seed) {
    const LightView lv = light_view(s);
    float3 sum = 0.0;
    const bool path = pt_on();
    const uint count = path ? min((uint)pt1.w, 128u) : min((uint)quality.x, 24u);
    for (uint i = 0; i < count; ++i) {
        float4 pr, ci;
        if (path) { PtLight l = pt_lights[i]; pr = l.pos_range; ci = l.color_intensity; }
        else { if (light_data[i * 3 + 1].w > 0.5) continue; pr = light_data[i * 3]; ci = light_data[i * 3 + 2]; }
        LightTerm t;
        if (!light_term(s, lv, pr, ci, t)) continue;
        const float vis = path ? pt_shadow(ray_origin, i, seed) : trace_visibility(ray_origin, t.dir, shadow_reach(i, t.distance), 0xFF);
        sum += t.value * vis;
    }
    return sum;
}
float3 debug_encode(float3 v) { return saturate(log2(1.0 + max(v, 0.0)) * (1.0 / 6.0)); }

// ---------------------------------------------------------------- pass 1: trace
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTrace(uint3 id : SV_DispatchThreadID) {
    // the dispatch covers the whole target when the Ray Reconstruction guides are written, else the 3D window
    int2 px = int2(id.xy) + (u3.z != 0 ? int2(0, 0) : int2(window.xy));
    if (px.x >= (int)rtsize.x || px.y >= (int)rtsize.y) return;
    bool inwin = px.x >= (int)window.x && px.y >= (int)window.y && px.x < (int)window.z && px.y < (int)window.w;
    Surface s = surface(px);
    if (u3.z != 0) {
        RWTexture2D<float4> g_n = ResourceDescriptorHeap[u3.x];
        RWTexture2D<float4> g_s = ResourceDescriptorHeap[u3.y];
        float3 nw = float3(dot(v2w0.xyz, s.n), dot(v2w1.xyz, s.n), dot(v2w2.xyz, s.n));
        g_n[px] = (inwin && s.valid) ? float4(normalize(nw), s.roughness) : float4(0, 0, 0, 1);
        float3 specular_f0 = s.material == 8u ? (0.018).xxx :
                             lerp((0.04).xxx, s.albedo, s.metallic);
        g_s[px] = (inwin && s.valid) ? float4(specular_f0, 0) : float4(0, 0, 0, 0);
    }
    if (!inwin) return;
    RWTexture2D<float4> out_sa = ResourceDescriptorHeap[u0.x];
    RWTexture2D<float4> out_gi = ResourceDescriptorHeap[u0.y];
    RWTexture2D<float4> out_zn = ResourceDescriptorHeap[u1.z];
    if (!s.valid) {
        out_sa[px] = float4(1, 1, 0, 0); out_gi[px] = float4(0, 0, 0, 0); out_zn[px] = float4(0, 0, 0, 0);
        RWTexture2D<float4> invalid_dl = ResourceDescriptorHeap[u5.x];
        RWTexture2D<float4> invalid_ge = ResourceDescriptorHeap[u5.y];
        invalid_dl[px] = 0.0; invalid_ge[px] = 0.0;
        RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x];
        if (atmosphere.x > 0.0) current_reservoir[px] = 0.0;
        return;
    }
    out_zn[px] = float4(s.p.z, oct_encode(s.n), 1.0);
    uint seed = hash(px.x * 1973u + px.y * 9277u + (uint)screen.w * 26699u);
    float n0 = ign(float2(px), screen.w);
    float3 v = -normalize(s.p);
    // ray origin: pushed off the surface along the normal, by a share of the distance (depth precision) and of the scene scale
    float off = max(s.p.z * radii.w, up_dir.w * 0.01);
    float3 o = s.p + s.n * off;
    float3 world_up = normalize(up_dir.xyz);
    // Keep broad ambient occlusion off decks and slopes. Directional visibility
    // below still traces the caster silhouette on these surfaces.
    bool floor_surface = abs(dot(s.n, world_up)) > 0.55;

    // shadow: the game's directional light within a small cone. The light-mapped world bakes its static shadows, so it only
    // takes shadows from the other objects (mask 2); everything else is shadowed by all geometry.
    float vis = 1.0;
    bool lit = s.cls == 2;
    if (counts.z > 0.5 &&
        ((!lit && (s.cls == 1 || s.cls == 3)) ||
         (lit && s.direct > 0.0 && dot(s.n, light_dir.xyz) > -0.2))) {
        float3 t, b; basis(light_dir.xyz, t, b);
        float a = 2.0 * PI * n0, rr = sqrt(rnd(seed)) * light_dir.w;
        float3 d = normalize(light_dir.xyz + (t * cos(a) + b * sin(a)) * rr);
        // Baked receivers can have two-sided normals. Bias toward the light
        // and cap the offset so distant receivers still catch shadows at feet.
        float3 shadow_normal = dot(s.n, d) >= 0.0 ? s.n : -s.n;
        float3 shadow_origin = s.p + shadow_normal * min(off, up_dir.w * 0.03);
        // Characters and props: the traced mesh is the game's low-poly one, the drawn surface may be refined or
        // interpolated off it; start the ray past the object's own skin so it does not shadow itself everywhere
        float self_skip = s.cls == 1 ? 0.0 : up_dir.w * 0.6;
        float3 so = shadow_origin + d * self_skip;
        // other objects shadow everything over the full reach; the level geometry shadows lit characters only
        // nearby (a wall or ledge right over them), so the ceiling of an indoor level cannot switch off the key light
        const float reach = radii.z - self_skip;
        if (lit) {
            vis = trace_visibility(so, d, reach, 0x02);
            if (vis > 0.0) vis = trace_visibility(so, d, up_dir.w * 3.0, 0x01);
        } else {
            // World and pre-lit receivers take the shadow at strength.w (0.90 since the blob shadows are left out). That is
            // for casters near the receiver (a character or prop at its feet, within 4 object radii); a distant occluder
            // (an overhang or a big object over a whole room) keeps the former 0.48 so a room under it does not go dark.
            const float near_t = min(up_dir.w * 4.0, reach);
            vis = trace_visibility(so, d, near_t, 0x02);
            if (vis > 0.0 && reach > near_t) {
#ifdef GDL_RELIGHT
                // lighting mood: the overhang rule is lifted with the mood (rl1.z; 0.48 in arcade)
                const float far_occlusion = min((rl_on() ? rl1.z : 0.48) / max(strength.w, 1e-3), 1.0);
#else
                const float far_occlusion = min(0.48 / max(strength.w, 1e-3), 1.0);
#endif
                vis = 1.0 - far_occlusion * (1.0 - trace_visibility(so + d * near_t, d, reach - near_t, 0x02));
            }
        }
    }
    // ambient occlusion: cosine-weighted rays, linear falloff over the radius
    float ao = 1.0;
    uint nao = floor_surface ? 0u : (uint)counts.x;
    if (nao > 0) {
        float acc = 0.0;
        for (uint k = 0; k < nao; ++k) {
            float u1 = frac(n0 + (k + 0.5) / nao), u2 = rnd(seed);
            float3 d = cosine_dir(s.n, u1, u2);
            float h = trace_distance(o, d, radii.x);
            acc += saturate(h / radii.x);
        }
        ao = acc / nao;
    }
    out_sa[px] = float4(vis, ao, 0, 1);
    RWTexture2D<float4> out_dl = ResourceDescriptorHeap[u5.x];
    RWTexture2D<float4> out_ge = ResourceDescriptorHeap[u5.y];
    // one-bounce diffuse: irradiance (cosine-weighted estimator: mean of the incoming radiance). Interleaved: only the
    // pixel of each 2x2 block selected by this frame's phase traces (with more rays); the temporal pass gathers the
    // block's samples for the others. Reflective surfaces (water, chrome) trace their reflection on every pixel.
    // raw bounce alpha: 0 = no sample here, 1 = diffuse sample, 2 = reflection sample
    float3 gi = float3(0, 0, 0), ge = float3(0, 0, 0);
    float gi_kind = 0.0;
    uint ngi = (uint)counts.y;
    bool traced = emit.w < 0.5 || all(uint2(px & 1) == phase_offset());
    if ((s.material == 7u || s.material == 8u) && quality.z >= 3.0 && ngi > 0) {
        float3 incident = normalize(s.p);
        float3 reflection = reflect(incident, s.n);
        float3 t, b;
        basis(reflection, t, b);
        for (uint k = 0; k < min(ngi, 2u); ++k) {
            float a = 2.0 * PI * rnd(seed);
            float r = sqrt(rnd(seed)) * s.roughness * 0.18;
            float3 d = normalize(reflection + (t * cos(a) + b * sin(a)) * r);
            float3 e;
            gi += trace_radiance(o, d, radii.y, false, seed, e, true);
            gi += e * emit.z;          // a glowing surface seen in the reflection
        }
        gi /= min(ngi, 2u);
        gi_kind = 2.0;
    }
    else if (counts.w > 0.5 && ngi > 0 && traced && (pass_pad3 & 6u) == 0u) {     // bit 1: ReSTIR GI; bit 2: CSTraceGi half-res pass
        const float azimuth = frac(rnd(seed) + n0 * 0.618);
        for (uint k = 0; k < ngi; ++k) {
            float u1 = (k + rnd(seed)) / ngi;
            float u2 = frac(azimuth + float(k) * 0.618034);
            float3 d = cosine_dir(s.n, u1, u2);
            // Alternate the paths receiving the extra bounce across frames and pixels.
            bool second = quality.y > 1.5 && ((k + uint(screen.w) + uint(px.x) + uint(px.y)) & 1u) == 0u;
            float3 e;
            gi += trace_radiance(o, d, radii.y, second, seed, e, false);
            ge += e;
        }
        gi /= ngi;
        // mean radiance of the emissive surfaces x PI = their irradiance, in the units of the dynamic lights
        ge *= PI * emit.z / ngi;
        gi_kind = 1.0;
    }
    const bool deferred_gi = (pass_pad3 & 4u) != 0u && traced && gi_kind == 0.0;
    if (!deferred_gi) {
        out_gi[px] = float4(gi, gi_kind);
        if (gi_ref.w > 11.5 && gi_ref.w < 13.5) ge = 0.0;      // measurement views 12 / 13: the sampled lights only, no emissive-surface light
        out_ge[px] = float4(ge, gi_kind == 1.0 ? 1.0 : 0.0);
    }
    float3 dl = 0.0;
    if (quality.x > 0.5 && (pass_pad3 & 1u) == 0u) dl = pt_on() ? trace_dynamic_lighting_pt(s, o, px, seed) : trace_dynamic_lighting(s, o, px, seed);
    else if (atmosphere.x > 0.0) { RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x]; current_reservoir[px] = 0.0; }
    if (pt_on()) {
        // light that arrives indirectly (bounced, off-screen emitters, several bounces): the world cache
        // (debug views 6 / 7: the direct sampled lights only / the cache only)
        float3 cache_light, cache_gi;
        const uint dbg_view = (uint)gi_ref.w;
        if (dbg_view == 7u) dl = 0.0;
        if (dbg_view != 6u && dbg_view != 12u && dbg_view != 13u && pt_query(s.p, s.n, seed, cache_light, cache_gi)) dl += cache_light * pt2.z;
    }
    out_dl[px] = float4(dl, 1.0);
}

// Half-resolution interleaved GI bounce pass: every thread in the warp maps to an active 2x2 phase pixel (32/32 warp
// occupancy instead of 8/32 inside CSTrace). Writes out_gi / out_ge for traced non-reflective pixels only.
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTraceGi(uint3 id : SV_DispatchThreadID) {
    const int2 base = (int2(window.xy) & ~1) + int2(phase_offset());
    const int2 px = base + int2(id.xy) * 2;
    if (px.x < (int)window.x || px.y < (int)window.y || px.x >= (int)window.z || px.y >= (int)window.w) return;
    const Surface s = surface(px);
    if (!s.valid) return;
    if ((s.material == 7u || s.material == 8u) && quality.z >= 3.0) return;   // reflective pixels traced in CSTrace
    const uint ngi = (uint)counts.y;
    if (ngi == 0u) return;
    uint seed = hash(px.x * 1973u + px.y * 9277u + (uint)screen.w * 26699u + 0x517CC1B7u);
    const float n0 = ign(float2(px), screen.w);
    const float off = max(s.p.z * radii.w, up_dir.w * 0.01);
    const float3 o = s.p + s.n * off;
    float3 gi = float3(0, 0, 0), ge = float3(0, 0, 0);
    const float azimuth = frac(rnd(seed) + n0 * 0.618);
    for (uint k = 0; k < ngi; ++k) {
        const float u1 = (k + rnd(seed)) / ngi;
        const float u2 = frac(azimuth + float(k) * 0.618034);
        const float3 d = cosine_dir(s.n, u1, u2);
        const bool second = quality.y > 1.5 && ((k + uint(screen.w) + uint(px.x) + uint(px.y)) & 1u) == 0u;
        float3 e;
        gi += trace_radiance(o, d, radii.y, second, seed, e, false);
        ge += e;
    }
    gi /= ngi;
    ge *= PI * emit.z / ngi;
    RWTexture2D<float4> out_gi = ResourceDescriptorHeap[u0.y];
    RWTexture2D<float4> out_ge = ResourceDescriptorHeap[u5.y];
    out_gi[px] = float4(gi, 1.0);
    if (gi_ref.w > 11.5 && gi_ref.w < 13.5) ge = 0.0;
    out_ge[px] = float4(ge, 1.0);
}

// ---------------------------------------------------------------- pass 2: temporal accumulation
// History is fetched bilinearly at the reprojected position; each of the four taps is kept only when its linear depth
// and normal agree with this pixel. Disocclusions restart the history.
// Bounce: a pixel without its own sample this frame (interleaved tracing) takes the depth / normal / distance weighted
// mean of the samples of the 3x3 neighbouring blocks (a joint bilateral reconstruction); with none it keeps its
// history unchanged. Emitted light: the dynamic-light sample of the pixel plus the reconstructed emissive-surface light;
// the history is clipped to the mean +- 2.5 sigma of the 3x3 neighbourhood of the new dynamic samples, so a moving
// torch or spell does not leave a trail.
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTemporal(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(id.xy) + int2(window.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    RWTexture2D<float4> raw_sa = ResourceDescriptorHeap[u0.x];
    RWTexture2D<float4> raw_gi = ResourceDescriptorHeap[u0.y];
    RWTexture2D<float4> h_sa = ResourceDescriptorHeap[u0.z];
    RWTexture2D<float4> h_gi = ResourceDescriptorHeap[u0.w];
    RWTexture2D<float4> zn = ResourceDescriptorHeap[u1.z];
    RWTexture2D<float4> zn_prev = ResourceDescriptorHeap[u1.w];
    Texture2D<float2> mvt = ResourceDescriptorHeap[srv0.w];
    RWTexture2D<float4> o_sa = ResourceDescriptorHeap[u1.x];
    RWTexture2D<float4> o_gi = ResourceDescriptorHeap[u1.y];
    RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
    RWTexture2D<float4> raw_ge = ResourceDescriptorHeap[u5.y];
    RWTexture2D<float4> h_dl = ResourceDescriptorHeap[u5.z];
    RWTexture2D<float4> o_dl = ResourceDescriptorHeap[u5.w];
    RWTexture2D<float4> h_ge = ResourceDescriptorHeap[u7.x];
    RWTexture2D<float4> o_ge = ResourceDescriptorHeap[u7.y];
    RWTexture2D<float4> o_em = ResourceDescriptorHeap[u7.z];
    float4 cur_zn = zn[px];
    // No surface: nothing is accumulated. The history of such a pixel is never read again (the history taps of a later
    // frame are rejected by the previous frame's zn, which says "no surface", and the a-trous tiles skip z < 0), so the
    // five history writes and the raw read of the old path were pure bandwidth. The composite returns before reading the
    // filtered targets for these pixels as well.
    if (cur_zn.w < 0.5) return;
    float4 sa = raw_sa[px];
    float3 n = oct_decode(cur_zn.yz);
    // ---- this frame's bounce and emissive-surface light at px
    // idle channels (RTGI off, no dynamic light) skip their reads
    const bool gi_on = counts.w > 0.5, dl_on = quality.x > 0.5;
    float4 own = gi_on ? raw_gi[px] : float4(0, 0, 0, 0);
    float3 gi = own.rgb, ge = gi_on ? raw_ge[px].rgb : float3(0, 0, 0);
    bool has_gi = own.w > 0.5;
    if (!has_gi && emit.w > 0.5 && counts.w > 0.5) {
        const int2 base = (px & ~1) + int2(phase_offset());
        float3 sg = 0.0, se = 0.0;
        float sw = 0.0;
        [unroll] for (int by = -1; by <= 1; ++by)
            [unroll] for (int bx = -1; bx <= 1; ++bx) {
                int2 q = base + int2(bx, by) * 2;
                if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) continue;
                float4 sq = raw_gi[q];
                if (abs(sq.w - 1.0) > 0.25) continue;            // diffuse samples only
                float4 zq = zn[q];
                if (zq.w < 0.5) continue;
                float dz = abs(zq.x - cur_zn.x) / max(cur_zn.x, 1e-3);
                float wn = saturate(dot(oct_decode(zq.yz), n));
                wn *= wn; wn *= wn; wn *= wn;                         // ^8
                float2 dd = float2(q - px);
                float w = exp(-dz * 40.0) * wn * exp(-dot(dd, dd) * 0.22);
                sg += sq.rgb * w; se += raw_ge[q].rgb * w; sw += w;
            }
        if (sw > 1e-4) { gi = sg / sw; ge = se / sw; has_gi = true; }
    }
    float3 dl = dl_on ? raw_dl[px].rgb : float3(0, 0, 0);
    // ---- history
    // motion vector: previous - current position (unjittered), target pixels. The pixel centre px + 0.5 shows the
    // unjittered point px + 0.5 - jit; that point was at + mv in the previous frame, drawn at + jit_prev there.
    // Bilinear base: centre - 0.5.
    float2 prevp = float2(px) + mvt.Load(int3(px, 0)) - jit.xy + jit.zw;
    float4 acc_sa = 0, acc_gi = 0, acc_dl = 0, acc_ge = 0;
    float wsum = 0, wsum_gi = 0;
    if (temporal.w > 0.5) {
        int2 b = int2(floor(prevp));
        float2 f = prevp - b;
        float bw[4] = {(1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y};
        int2 offs[4] = {int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1)};
        [unroll] for (int k = 0; k < 4; ++k) {
            int2 q = b + offs[k];
            if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) continue;
            float4 pz = zn_prev[q];
            if (pz.w < 0.5) continue;
            float dz = abs(pz.x - cur_zn.x) / max(cur_zn.x, 1e-3);
            float nd = dot(oct_decode(pz.yz), n);
            if (dz > temporal.z || nd < 0.8) continue;
            float w = bw[k];
            acc_sa += h_sa[q] * w;
            if (dl_on) acc_dl += h_dl[q] * w;
            if (gi_on) {
                float4 hg = h_gi[q];
                if (hg.w > 0.0) { acc_gi += hg * w; acc_ge += h_ge[q] * w; wsum_gi += w; }
            }   // a history without any bounce sample yet is skipped
            wsum += w;
        }
    }
    // variance clipping window of the emitted light (dynamic part: full rate, so the 3x3 neighbourhood is fresh)
    float3 m1 = 0.0, m2 = 0.0;
    if (dl_on) [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
        float3 v = raw_dl[clamp(px + int2(x, y), int2(window.xy), int2(window.zw) - 1)].rgb;
        m1 += v; m2 += v * v;
    }
    m1 /= 9.0; m2 /= 9.0;
    float3 sigma = sqrt(max(m2 - m1 * m1, 0.0));
    float3 dl_lo = m1 - 2.5 * sigma - 0.02, dl_hi = m1 + 2.5 * sigma + 0.02;
    float3 dl_in = dl;
    float4 out_dl, out_ge;
    if (wsum > 0.05) {
        acc_sa /= wsum; acc_dl /= wsum;
        float len_shadow = min(acc_sa.z + 1.0, temporal.x);
        float len_ao = min(acc_sa.w + 1.0, temporal.x);
        float len_dl = min(acc_dl.w + 1.0, emit.y);
        // shadows of moving objects: the history may not move further than the 3x3 neighbourhood of the new samples allows
        float2 mn = sa.xy, mx = sa.xy;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            float2 v = raw_sa[clamp(px + int2(x, y), int2(window.xy), int2(window.zw) - 1)].xy;
            mn = min(mn, v); mx = max(mx, v);
        }
        float2 hs = clamp(acc_sa.xy, mn - 0.15, mx + 0.15);
        float2 rsa = float2(lerp(hs.x, sa.x, 1.0 / len_shadow),
                            lerp(hs.y, sa.y, 1.0 / len_ao));
        o_sa[px] = float4(rsa, len_shadow, len_ao);
        float3 hdl = clamp(acc_dl.rgb, dl_lo, dl_hi);
        out_dl = float4(lerp(hdl, dl_in, 1.0 / len_dl), len_dl);
    } else {
        o_sa[px] = float4(sa.xy, 1, 1);
        out_dl = float4(dl_in, 1);
    }
    // the emissive-surface light shares the bounce's sampling and history length (16 frames at most: lava moves)
    if (wsum_gi > 0.05) {
        acc_gi /= wsum_gi; acc_ge /= wsum_gi;
        if (has_gi) {
            float len_gi = min(acc_gi.w + 1.0, temporal.y);
            o_gi[px] = float4(lerp(acc_gi.rgb, gi, 1.0 / len_gi), len_gi);
            out_ge = float4(lerp(acc_ge.rgb, ge, 1.0 / min(len_gi, 16.0)), 1.0);
        } else {
            o_gi[px] = acc_gi;                                       // no sample this frame: the history as it is
            out_ge = acc_ge;
        }
    } else {
        o_gi[px] = has_gi ? float4(gi, 1) : float4(0, 0, 0, 0);       // alpha 0: no bounce known here yet
        out_ge = has_gi ? float4(ge, 1) : float4(0, 0, 0, 0);
    }
    o_dl[px] = out_dl;
    o_ge[px] = out_ge;
    // both emitted parts are filtered together (one channel in the a-trous passes)
    o_em[px] = float4(out_dl.rgb + out_ge.rgb, out_dl.w);
}

// ---------------------------------------------------------------- pass 3: a-trous filter (5x5 B3 spline, step 1, 2, 4)
// Edge-stopping on linear depth (relative, scaled by the step) and normal. Fresh history (short accumulation) is
// filtered harder than converged history. Bounce taps without any sample (alpha 0) are skipped, so the filter also
// fills them. The emitted light (bit 1 of pass_flags) adds a relative luminance edge-stop, keeping torch shadow edges.
// A 16 x 16 group first loads its tile (16 + 4 steps square: every tap of its pixels) into group-shared memory, decoding each
// normal once: 1.6 / 2.3 / 4 loads per pixel instead of 25 (the pass was bound by its 64-bit texel loads). The signals come
// from half-precision targets and are kept as packed halves (exact); the filter arithmetic is that of the per-tap version.
#define AT_G 16
#ifndef AT_STEP
#define AT_STEP 4               // the step of this variant (CSAtrous: 4; CSAtrous1 / CSAtrous2: built with AT_STEP=1 / 2): a compile-time tile, the
#endif                          // smaller tiles of steps 1 and 2 need less group-shared memory (more groups per multiprocessor)
#define AT_T (AT_G + 4 * AT_STEP)
// 32 bytes per texel (the 32 KB limit at step 4): the decoded normal, then halves (exact: the targets are half precision):
// z | shadow, ao | bounce rgb, samples | emitted rgb; z < 0: no surface or outside the window
groupshared float3 at_n[AT_T * AT_T];
groupshared uint4 at_a[AT_T * AT_T];     // z, shadow | ao, bounce r | bounce g, b | samples, emitted r
groupshared uint at_b[AT_T * AT_T];      // emitted g, b
// at_b[0] doubles as the tile vote before the apron load overwrites it (a separate flag would exceed the 32 KB limit).
[RootSignature(RS)]
[numthreads(AT_G, AT_G, 1)]
void CSAtrous(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    // shadow/ao, bounce and emitted light in one pass: src/dst of each
    RWTexture2D<float4> src = ResourceDescriptorHeap[pass_src];
    RWTexture2D<float4> dst = ResourceDescriptorHeap[pass_dst];
    RWTexture2D<float4> src_gi = ResourceDescriptorHeap[pass_src_gi];
    RWTexture2D<float4> dst_gi = ResourceDescriptorHeap[pass_dst_gi];
    RWTexture2D<float4> src_dl = ResourceDescriptorHeap[pass_src_dl];
    RWTexture2D<float4> dst_dl = ResourceDescriptorHeap[pass_dst_dl];
    RWTexture2D<float4> zn = ResourceDescriptorHeap[u1.z];
    const bool filter_direct = (pass_flags & 1u) != 0u;
    const bool filter_dl = (pass_flags & 2u) != 0u;
    const bool filter_gi = (pass_flags & 4u) != 0u;
    const int step = AT_STEP;      // pass_step of the root constants names the same step
    const int apron = 2 * step, tw = AT_T;
    const int2 px = int2(window.xy) + int2(gid.xy) * AT_G + int2(gtid.xy);
    const bool inside = px.x < (int)window.z && px.y < (int)window.w;
    // Centre first. A pixel without a surface keeps whatever the target already holds: the composite returns before
    // reading it, and the next pass skips such texels on its z < 0 test, so writing the copy was pure bandwidth.
    // When the whole output tile has no surface the apron and the 25 taps are skipped too (identical picture).
    float4 z0 = 0.0;
    if (inside) z0 = zn[px];
    if (gtid.x == 0 && gtid.y == 0) at_b[0] = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (inside && z0.w >= 0.5) at_b[0] = 1u;
    GroupMemoryBarrierWithGroupSync();
    if (at_b[0] == 0u) return;
    const int2 origin = int2(window.xy) + int2(gid.xy) * AT_G - apron;
    for (uint e = gtid.y * AT_G + gtid.x; e < (uint)(tw * tw); e += AT_G * AT_G) {
        const int2 q = origin + int2(e % (uint)tw, e / (uint)tw);
        float3 n = 0.0, d = 0.0;
        float z = -1.0;
        float2 sa = 0.0;
        float4 g = 0.0;
        if (all(q >= int2(window.xy)) && all(q < int2(window.zw))) {
            const float4 zq = zn[q];
            if (zq.w >= 0.5) {
                n = oct_decode(zq.yz); z = zq.x;
                if (filter_direct) sa = src[q].xy;
                if (filter_gi) g = src_gi[q];
                if (filter_dl) d = src_dl[q].rgb;
            }
        }
        at_n[e] = n;
        at_a[e] = uint4(pack_h2(z, sa.x), pack_h2(sa.y, g.x), pack_h2(g.y, g.z), pack_h2(g.w, d.x));
        at_b[e] = pack_h2(d.y, d.z);
    }
    GroupMemoryBarrierWithGroupSync();
    if (!inside || z0.w < 0.5) return;      // no surface (or outside the window): the target keeps its contents
    float4 c = filter_direct ? src[px] : 0.0;
    float4 cg = filter_gi ? src_gi[px] : 0.0;
    float4 cd = filter_dl ? src_dl[px] : 0.0;
    float3 n0 = oct_decode(z0.yz);
    static const float k[3] = {3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0};
    float sum_shadow = 0, sum_ao = 0;
    float3 sum_gi = 0, sum_dl = 0;
    float shadow_wsum = 0, ao_wsum = 0, wsum_gi = 0, wsum_dl = 0;
    static const float kNegLog2E = -1.44269504;
    const float shadow_history = max(c.z, 1.0) * (0.5 * kNegLog2E);
    const float ao_history = max(c.w, 1.0) * (0.5 * kNegLog2E);
    const float zs = kNegLog2E / (z0.x * 0.02 * step + 1e-3);
    const float l0 = lum(cd.rgb);
    const float dl_sharp = (0.25 * kNegLog2E) / (0.35 * l0 + 0.04) * sqrt(max(cd.w, 1.0));
    const int centre = (int(gtid.y) + apron) * tw + int(gtid.x) + apron;
    [unroll] for (int y = -2; y <= 2; ++y)
        [unroll] for (int x = -2; x <= 2; ++x) {
            const int e = centre + (y * tw + x) * step;
            const uint4 pa = at_a[e];
            const float zq = f16tof32(pa.x);
            if (zq < 0.0) continue;                                // no surface, or outside the window
            float wz = exp2(abs(zq - z0.x) * zs);
            float wn = saturate(dot(at_n[e], n0));
            wn *= wn; wn *= wn; wn *= wn; wn *= wn; wn *= wn;     // ^32
            float wg = k[abs(x)] * k[abs(y)] * wz * wn;
            if (filter_direct) {
                // Shadow and AO have separate history lengths and edge rejection.
                float2 v = float2(f16tof32(pa.x >> 16), f16tof32(pa.y));
                float shadow_w = wg * exp2(abs(v.x - c.x) * shadow_history);
                float ao_w = wg * exp2(abs(v.y - c.y) * ao_history);
                sum_shadow += v.x * shadow_w; shadow_wsum += shadow_w;
                sum_ao += v.y * ao_w; ao_wsum += ao_w;
            }
            // bounce: low frequency, geometry edges only
            if (filter_gi) {
                float4 g = float4(f16tof32(pa.y >> 16), unpack_h2(pa.z), f16tof32(pa.w));
                if (g.w > 0.0) { sum_gi += g.rgb * wg; wsum_gi += wg; }
            }
            if (filter_dl) {
                float3 ev = float3(f16tof32(pa.w >> 16), unpack_h2(at_b[e]));
                float wl = wg * exp2(abs(lum(ev) - l0) * dl_sharp);
                sum_dl += ev * wl; wsum_dl += wl;
            }
        }
    if (filter_direct) dst[px] = float4(sum_shadow / max(shadow_wsum, 1e-5), sum_ao / max(ao_wsum, 1e-5), c.z, c.w);
    if (filter_gi) dst_gi[px] = wsum_gi > 1e-5 ? float4(sum_gi / wsum_gi, max(cg.w, 1.0)) : cg;
    // Only the passes that filter the emitted light write it: the last pass (step 4) has it disabled, where this used to
    // be a full-resolution copy of the previous target. The composite reads the target of the last pass that filtered it.
    if (filter_dl) dst_dl[px] = wsum_dl > 1e-5 ? float4(sum_dl / wsum_dl, cd.w) : cd;
}

// ---------------------------------------------------------------- pass 4: composite (dual-source blend: dst * src1 + src0)
struct CompOut { float4 add : SV_Target0; float4 mul : SV_Target1; };
[RootSignature(RS)]
float4 VSComposite(uint vid : SV_VertexID) : SV_Position { return float4(vid == 1 ? 3.0 : -1.0, vid == 2 ? -3.0 : 1.0, 0.0, 1.0); }

#ifdef GDL_CHAR_COMPOSITE
// Skin (character shading): the shadow terminator of the ray-traced shadow is softened and red-shifted the way light
// scatters through skin: across the penumbra (vis between 0 and 1) a little light bleeds through, most in red, least in blue.
// Full shadow and full light are untouched; cw = 0 (everything but character skin) returns vis exactly.
float3 skin_visibility(float vis, float cw) {
    const float bell = 4.0 * vis * (1.0 - vis);
    return saturate(vis.xxx + cw * bell * float3(0.26, 0.11, 0.05));
}
#endif

#ifdef GDL_RELIGHT
// Specular of the traced lights (docs/NEXTGEN_OPTIONS_relight.md). The GGX lobe of the lights of this pixel (the direct tiers:
// the frame's light list; path tracing: the candidates of the pixel's light-grid cell), evaluated here from the G-buffer normal
// and roughness, relative to the Lambert response (x PI) like the bounded lobe of light_term. Each emitter is a sphere, so its
// angular size widens the lobe (energy kept): no pin-point glints, nothing to shimmer. Shadows: the ratio of the denoised
// irradiance e to the unshadowed irradiance of the same lights is the visibility the highlight is scaled with.
float3 rl_specular(Surface s, int2 px, float3 e) {
    const float3 v = normalize(-s.p);
    const float ndotv = max(dot(s.n, v), 1e-3);
    const float rough = clamp(rl3.y > 0.0 ? rl3.y : s.roughness, 0.08, 1.0);
    const float3 f0 = lerp((0.04).xxx, s.albedo, s.metallic);
    const float scene_range = max(up_dir.w, 1.0) * 12.0;
    const bool path = pt_on();
    uint n = min((uint)quality.x, kMaxCands), base = 0u;
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    if (path) { base = pt_grid_cell(px, s.p.z) * 17u; n = min(min(grid.Load(base * 4u), (uint)pt1.x), kMaxCands); }
    float3 spec = 0.0, unshadowed = 0.0;
    for (uint k = 0; k < n; ++k) {
        float4 pr, ci;
        float radius;
        if (path) { PtLight l = pt_lights[grid.Load((base + 1u + k) * 4u)]; pr = l.pos_range; ci = l.color_intensity; radius = l.radius.x; }
        else {
            if (light_data[k * 3 + 1].w > 0.5) continue;
            pr = light_data[k * 3]; ci = light_data[k * 3 + 2]; radius = pr.w * 0.08;
        }
        if (ci.w <= 0.0) continue;
        const float3 delta = pr.xyz - s.p;
        const float distance = length(delta);
        const float range = pr.w > 0.0 ? pr.w : scene_range;
        if (distance <= 1e-3 || distance >= range) continue;
        const float3 ldir = delta / distance;
        const float ndotl = max(dot(s.n, ldir), 0.0);
        if (ndotl <= 0.0) continue;
        float falloff = saturate(1.0 - distance / range);
        falloff *= falloff;
        const float3 incoming = ci.rgb * (ci.w * falloff) * ndotl;
        unshadowed += incoming;
        const float wide = saturate(rough + rl2.w * radius / distance);
        const float3 h = normalize(v + ldir);
        const float ndoth = max(dot(s.n, h), 0.0), vdoth = max(dot(v, h), 0.0);
        // Fresnel with a grazing limit that falls with the roughness: the plain Schlick term gave every rough wall seen at a
        // grazing angle a broad white sheen (battle-h2: +9 mean luminance from stone at roughness 0.93)
        const float3 fr = f0 + (max((1.0 - rough).xxx, f0) - f0) * pow(1.0 - vdoth, 5.0);
        const float d = ggx_distribution(ndoth, wide);       // the widened distribution is normalised itself: the energy is kept
        spec += incoming * fr * min(d * smith_schlick(ndotv, ndotl, wide) / (4.0 * ndotv * ndotl) * PI, rl2.z);
    }
    return spec * saturate(lum(e) / max(lum(unshadowed), 1e-4));
}
#endif

[RootSignature(RS)]
CompOut PSComposite(float4 pos : SV_Position) {
    CompOut o;
    int2 px = int2(pos.xy);
    o.add = float4(0, 0, 0, 0); o.mul = float4(1, 1, 1, 1);
    Surface s = surface(px);
    if (!s.valid) {
        if (gi_ref.w > 11.5 && gi_ref.w < 14.5) { o.mul = 0; o.add = float4(0, 0, 0, 1); }   // measurement views: only surfaces
        return o;
    }
    RWTexture2D<float4> fsa = ResourceDescriptorHeap[u2.x];
    RWTexture2D<float4> fgi = ResourceDescriptorHeap[u2.y];
    float2 sa = fsa[px].xy;
    float3 gi = fgi[px].rgb;
    float vis = sa.x, ao = sa.y;
    // colour bleeding: the hue of the bounced light, and a bounded change of its level against the reference
    float gl = lum(gi);
    float3 raw_tint = gi / max(gl, 1e-3);
    // 2026-11-26: saturation 1.45 -> 1.15 and channel range 0.35..2.1 -> 0.6..1.5: the bounce tinted whole rooms green or grey
    // (town graveyard, swamp) and pushed single channels of enemies to double brightness
    float tint_saturation = quality.w > 0.5 ? 1.15 : 1.0;
    float3 tint = clamp(lerp((1.0).xxx, raw_tint, tint_saturation), 0.6, 1.5);
    // square-root response: a dim bounce lowers the ambient only gently (dark dungeons keep their authored level)
    float level = clamp(sqrt(gl / max(gi_ref.x, 1e-3)), gi_ref.y, gi_ref.z);
    // without RTGI there is no bounce estimate: the ambient keeps its authored level and hue
    float3 bounce = counts.w > 0.5 ? lerp(float3(1, 1, 1), tint * level, strength.z) : float3(1, 1, 1);
    float3 f;
    if (s.cls == 2) {
        // lit: shade = direct + ambient, clamped at 255 as the game does. The direct part is shadowed; the ambient part
        // is occluded and tinted by the bounce. The picture is scaled by new / old shade.
        float old_sh = min(s.direct + s.amb, 1.0);
        float3 amb = s.amb * lerp(1.0, ao, strength.x) * bounce;
        // characters, enemies and pickups: the traced mesh is the game's low-poly one and the game's light was never placed
        // for shadows, so their own head and arms threw solid black holes over their bodies (the djinn's back). A shadow keeps
        // 45 percent of the direct light, like a soft key shadow, instead of removing it all (2026-11-26)
#ifdef GDL_RELIGHT
        vis = rl_on() ? lerp(rl1.w, 1.0, vis) : lerp(0.45, 1.0, vis);      // lighting mood: a deeper self-shadow
#else
        vis = lerp(0.45, 1.0, vis);
#endif
#ifdef GDL_CHAR_COMPOSITE
        float3 new_sh = min(s.direct * (s.cw > 0.0 ? skin_visibility(vis, s.cw) : vis.xxx) + amb, 1.0);   // character skin: softer terminator
#else
        float3 new_sh = min(s.direct * vis + amb, 1.0);
#endif
        f = new_sh / max(old_sh, 1e-3);
    } else if (s.cls == 1) {
        // light-mapped world: its static light, shadows and bounce are baked. Contact occlusion, the shadows of the
        // other objects (characters, props) and a weaker bounce tint are added.
        float sh = lerp(1.0, vis, strength.w);
#ifdef GDL_RELIGHT
        // lighting mood: the compressed baked light leaves the bounce a larger share of the fill (rl2.x; 0.5 in arcade)
        f = sh * lerp(1.0, ao, strength.y) * lerp(float3(1, 1, 1), bounce, rl_on() ? rl2.x : 0.5);
        // lightfix: traced shadows and occlusion keep at least rl3.w of the compressed baked light (its floor is the lowest
        // level a room may show; without this a shadowed, occluded corner fell to a tenth of it: pitch black with path tracing)
        if (rl_on()) f = max(f, rl3.w);
#else
        f = sh * lerp(1.0, ao, strength.y) * lerp(float3(1, 1, 1), bounce, 0.5);
#endif
    } else {
        // pre-lit (vertex-shaded) objects; their own low-poly mesh shadows them like the lit class (see there): soft floor
#ifdef GDL_RELIGHT
        vis = rl_on() ? lerp(rl1.w, 1.0, vis) : lerp(0.45, 1.0, vis);
#else
        vis = lerp(0.45, 1.0, vis);
#endif
#ifdef GDL_CHAR_COMPOSITE
        float3 sh = lerp((1.0).xxx, s.cw > 0.0 ? skin_visibility(vis, s.cw) : vis.xxx, strength.w);      // character skin
#else
        float sh = lerp(1.0, vis, strength.w);
#endif
        f = sh * lerp(1.0, ao, strength.x) * bounce;
    }
    f = lerp(float3(1, 1, 1), f, s.vis);            // fogged surfaces keep their fog colour
    float3 reflected = 0.0;
    if ((s.material == 7u || s.material == 8u) && quality.z >= 3.0) {
        float3 f0 = s.material == 8u ? (0.018).xxx : lerp((0.04).xxx, s.albedo, s.metallic);
        float3 fresnel = fresnel_schlick(max(dot(s.n, normalize(-s.p)), 0.0), f0);
#ifdef GDL_CHAR_COMPOSITE
        if (s.cw > 0.0) fresnel *= s.cw * 0.45;    // character armour: the weight rises smoothly from 0 at the class edge (no hard contour);
                                                   // 0.45: full-strength mirror reflections made painted armour read as chrome (2026-11-26)
#endif
        float3 reflection_dir = reflect(normalize(s.p), s.n);
        float3 ssr = gi;
        bool found = false;
        Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
        Texture2D<float4> colour_copy = ResourceDescriptorHeap[u4.z];
        float step_distance = max(up_dir.w * 0.18, 0.1);
        for (uint sample = 1; sample <= 16u; ++sample) {
            float3 hit = s.p + reflection_dir * step_distance;
            float2 projected = float2(
                (hit.x / max(hit.z, 1e-4) * viewp.x + viewp.z) * rtsize.x / screen.x,
                (screen.y - (hit.y / max(hit.z, 1e-4) * viewp.y + viewp.w)) *
                    rtsize.y / screen.y);
            projected = projected - 0.5 + jit.xy;
            int2 q = int2(floor(projected));
            if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) break;
            float sampled_depth = dep.Load(int3(q, 0));
            if (sampled_depth <= 0.0) { step_distance *= 1.38; continue; }
            float hit_distance = screen.z / sampled_depth;
            float thickness = max(up_dir.w * 0.05, hit.z * 0.015);
            if (hit.z >= hit_distance && hit.z - hit_distance <= thickness) {
                ssr = colour_copy.Load(int3(q, 0)).rgb;
                found = true;
                break;
            }
            step_distance *= 1.38;
            if (step_distance > radii.y) break;
        }
#ifdef GDL_CHAR_COMPOSITE
        if (s.cw > 0.0) ssr = lerp(ssr, gi, smoothstep(0.22, 0.55, s.roughness));    // rough metal: the blurred environment, not a sharp copy
#endif
        reflected = ssr * fresnel * (found ? 0.85 : (s.material == 8u ? 0.8 : 1.0));
        if (s.material == 8u) {
            int2 refracted_pixel = clamp(
                px + int2(s.n.x * 4.0, s.n.y * 4.0),
                int2(window.xy), int2(window.zw) - 1);
            float3 refracted = colour_copy.Load(int3(refracted_pixel, 0)).rgb;
            reflected += refracted * (1.0 - fresnel) * 0.16;
            int2 edge_pixels[4] = {
                int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)
            };
            float edge = 0.0;
            [unroll] for (uint neighbour = 0; neighbour < 4; ++neighbour) {
                int2 q = clamp(px + edge_pixels[neighbour], int2(window.xy), int2(window.zw) - 1);
                float neighbour_depth = dep.Load(int3(q, 0));
                float neighbour_z = screen.z / max(neighbour_depth, 1e-5);
                edge = max(edge, abs(neighbour_z - s.p.z) / max(s.p.z, 1.0));
            }
            float foam = smoothstep(0.025, 0.14, edge);
            reflected += (0.12 * foam).xxx;
        }
        f *= saturate(1.0 - fresnel);
    }
    float3 scatter = 0.0;
    if (atmosphere.x > 0.0 && quality.x > 0.5) {
        RWTexture2D<float4> reservoir = ResourceDescriptorHeap[u4.x];
        int light_index = (int)round(reservoir[px].x) - 1;
        if (light_index >= 0 && light_index < min((int)quality.x, pt_on() ? 128 : 24)) {
            float4 pr, dk, ci;
            if (pt_on()) {
                PtLight pl = pt_lights[light_index];
                pr = pl.pos_range; dk = float4(0, 0, 0, 0); ci = pl.color_intensity;
            } else {
                pr = light_data[light_index * 3];
                dk = light_data[light_index * 3 + 1];
                ci = light_data[light_index * 3 + 2];
            }
            float3 ray = normalize(s.p);
            float distance_to_surface = length(s.p);
            uint steps = atmosphere.w > 1.5 ? 4u : 2u;
            if (dk.w < 0.5 && ci.w > 0.0) {
                for (uint step = 0; step < steps; ++step) {
                    float ray_t = distance_to_surface * ((step + 0.5) / steps);
                    float3 sample_position = ray * ray_t;
                    float3 delta = pr.xyz - sample_position;
                    float distance_to_light = length(delta);
                    float range = max(pr.w, max(up_dir.w, 1.0));
                    if (distance_to_light <= 1e-3 || distance_to_light >= range) continue;
                    float3 to_light = delta / distance_to_light;
                    float falloff = saturate(1.0 - distance_to_light / range);
                    falloff *= falloff;
                    float forward = 0.55 + 0.45 * pow(saturate(dot(to_light, -ray)), 4.0);
                    float visibility = trace_visibility(
                        sample_position, to_light,
                        shadow_reach_r(pr.w, distance_to_light), 0xFF);   // stop at the emitter
                    float transmittance = lerp(0.65, 1.0, s.vis);
                    scatter += ci.rgb * ci.w * falloff * forward * visibility * transmittance / steps;
                }
            }
        }
        scatter *= atmosphere.x * atmosphere.y;
    }
    // emitted light (dynamic lights + emissive surfaces): added on the base texel, a soft knee keeps bright spots from
    // clipping to white; fog and the surface's own emission (it is the light) take it back
    float3 emitted = 0.0;
    if (quality.x > 0.5 || counts.w > 0.5) {
        RWTexture2D<float4> fdl = ResourceDescriptorHeap[u6.x];
        float3 e = fdl[px].rgb;
        if (u6.w != 0u) { RWTexture2D<float4> raw_emissive = ResourceDescriptorHeap[u6.z]; e += raw_emissive[px].rgb; }
        e = max(e, 0.0);
        float3 a = s.albedo * e * emit.x;
#ifdef GDL_RELIGHT
        // specular of the traced lights (rl2.y > 0): e is the plain irradiance; the diffuse response of the surface and the GGX
        // lobe of the pixel's lights share the soft knee. The lobe is not light the light map already holds, so the light-map
        // blend of the de-lit albedo (material.a on the light-mapped world) does not take it back.
        float3 lobe = 0.0;
        if (rl2.y > 0.0) {
            a *= (1.0 - s.metallic) * 0.96;
            lobe = rl_specular(s, px, e) * (emit.x * rl2.y);
        }
        const float knee = 1.0 / (1.0 + lum(a + lobe) * pt3.x);
        emitted = a * knee * s.vis * (1.0 - saturate(s.emission));
        lobe *= knee * s.vis * ((s.cls == 1 && s.material != 4u) ? 1.0 : 1.0 - saturate(s.emission));
        if (s.cls != 1) {
            const float3 cur = saturate(s.albedo * (s.cls == 2 ? min(s.direct + s.amb, 1.0) : 1.0) * f);
            emitted *= 0.55 * (1.0 - cur) * (1.0 - cur);
            lobe *= 1.0 - cur;
        }
        emitted += lobe;
#else
        emitted = a / (1.0 + lum(a) * pt3.x) * s.vis * (1.0 - saturate(s.emission));
        if (s.cls != 1) {
            // game-lit and pre-lit objects (characters, enemies, bosses, pickups) already carry the game's light: the dynamic
            // light goes into the headroom that is left (a screen blend), so a torch, a spell or a lava pit next to a hero warms it
            // instead of bleaching it. The emitted term alone was about as bright as the whole lit picture: pale heroes, and the
            // hell boss's lava-lit legs clipped to white (2026-11-26).
            const float3 cur = saturate(s.albedo * (s.cls == 2 ? min(s.direct + s.amb, 1.0) : 1.0) * f);
            emitted *= 0.55 * (1.0 - cur) * (1.0 - cur);
        }
#endif
    }
    uint dbg = (uint)gi_ref.w;
    if (dbg == 12u || dbg == 13u) {
        // 12: the estimator's filtered direct-light irradiance; 13: the brute-force reference (both encoded, no albedo / gain)
        float3 r = 0.0;
        if (dbg == 12u) { RWTexture2D<float4> fdl12 = ResourceDescriptorHeap[u6.x]; r = fdl12[px].rgb; }
        else {
            uint rseed = hash(px.x * 1597u + px.y * 4561u + (uint)screen.w * 7919u + 12345u);
            float off = max(s.p.z * radii.w, up_dir.w * 0.01);
            r = reference_lights(s, s.p + s.n * off, rseed);
        }
        o.mul = 0; o.add = float4(debug_encode(r), 1); return o;
    }
    if (dbg == 14u) { o.mul = 0; o.add = float4((px.x / rtsize.x).xxx, 1); return o; }
    if (dbg >= 5 && dbg != 1 && dbg < 11) { o.mul = 0; o.add = float4(emitted, 1); return o; }
    if (dbg == 1) { o.mul = 0; o.add = float4(vis.xxx, 1); return o; }
    if (dbg == 2) { o.mul = 0; o.add = float4(ao.xxx, 1); return o; }
    if (dbg == 3) { o.mul = 0; o.add = float4(gi, 1); return o; }
    if (dbg == 4) { o.mul = 0; o.add = float4(f * 0.5, 1); return o; }
    o.mul = float4(f, 1);
    o.add = float4(scatter + reflected + emitted, 0);
    return o;
}

// ================================================================ path tracing passes
// view-space point of a window pixel corner at view depth z (the unjittered projection)
float3 pos_at(float2 pix, float z) {
    float2 p = pix - jit.xy;
    float gx = p.x * screen.x * rtsize.z, gy = screen.y - p.y * screen.y * rtsize.w;
    return float3((gx - viewp.z) * z / viewp.x, (gy - viewp.w) * z / viewp.y, z);
}

// Light grid: for every froxel (screen tile x log-depth slice) of the 3D window the 16 most important lights (by the contribution
// at the closest point of the froxel bounding sphere), stored as count + indices (17 words per cell).
[RootSignature(RS)]
[numthreads(64, 1, 1)]
void CSLightGrid(uint3 id : SV_DispatchThreadID) {
    const uint gx = pu1.x, gy = pu1.y, gz = pu1.z;
    if (id.x >= gx * gy * gz) return;
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    const uint cx = id.x % gx, cy = (id.x / gx) % gy, cz = id.x / (gx * gy);
    const float2 ww = window.zw - window.xy;
    const float2 p0 = window.xy + ww * float2(cx, cy) / float2(gx, gy), p1 = window.xy + ww * float2(cx + 1, cy + 1) / float2(gx, gy);
    const float z0 = cz == 0 ? 0.01 : pt2.x * exp2((float)cz / pt2.y), z1 = pt2.x * exp2((float)(cz + 1) / pt2.y);
    float3 c = 0.0;
    float3 corner[8];
    [unroll] for (uint k = 0; k < 8; ++k) {
        corner[k] = pos_at(float2((k & 1) ? p1.x : p0.x, (k & 2) ? p1.y : p0.y), (k & 4) ? z1 : z0);
        c += corner[k] * 0.125;
    }
    float radius = 0.0;
    [unroll] for (uint k2 = 0; k2 < 8; ++k2) radius = max(radius, length(corner[k2] - c));
    const uint count = (uint)pt1.w;
    const float scene_range = max(up_dir.w, 1.0) * 12.0;
    float score[16];
    uint index[16];
    uint n = 0;
    for (uint i = 0; i < count; ++i) {
        PtLight l = pt_lights[i];
        float range = l.pos_range.w > 0.0 ? l.pos_range.w : scene_range;
        float d = max(length(l.pos_range.xyz - c) - radius, 0.0);
        if (d >= range || l.color_intensity.w <= 0.0) continue;
        float f = saturate(1.0 - d / range);
        float sc = lum(l.color_intensity.rgb) * l.color_intensity.w * f * f;
        if (sc <= 0.0) continue;
        uint pos;
        if (n < 16u) pos = n++;
        else if (sc > score[15]) pos = 15u;
        else continue;
        score[pos] = sc; index[pos] = i;
        while (pos > 0u && score[pos] > score[pos - 1u]) {
            float ts = score[pos]; score[pos] = score[pos - 1u]; score[pos - 1u] = ts;
            uint ti = index[pos]; index[pos] = index[pos - 1u]; index[pos - 1u] = ti;
            --pos;
        }
    }
    if (id.x == 0) grid.Store(pt_new_counter((uint)pt0.w & 1u) * 4u, 0u);    // the list the trace pass appends to this frame
    const uint base = id.x * 17u;
    grid.Store(base * 4u, n);
    for (uint j = 0; j < n; ++j) grid.Store((base + 1u + j) * 4u, index[j]);
}

// Empties the radiance cache (camera cut, new cell size, tier change): key 0 = free slot
[RootSignature(RS)]
[numthreads(64, 1, 1)]
void CSCacheClear(uint3 id : SV_DispatchThreadID) {
    if (id.x > pu0.z) return;
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    cache.Store(id.x * PT_CELL, 0u);
    cache.Store(id.x * PT_CELL + 8, 0u);
}

// Radiance cache update: a window of pu1.w consecutive slots (sweeping the table over the frames) is visited; cells touched in
// the last 30 frames trace a few cosine rays from their surface point. A ray hit contributes
//   game-lit channel:  radiance of the hit as the game lights it + albedo x cached radiance of the cell of the hit (damped)
//   light channel:     albedo x (light irradiance at the hit + cached light irradiance of its cell) (damped)
//                      + PI x emission of the hit (lava, torch meshes: the bounce rays find emissive surfaces)
// so every bounce is one cache lookup and the transport converges to many bounces over the frames, anywhere in the TLAS.
[RootSignature(RS)]
[numthreads(64, 1, 1)]
void CSCacheUpdate(uint3 id : SV_DispatchThreadID) {
    if (id.x >= pu1.w) return;
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    const uint frame = (uint)pt0.w;
    // cells queued by the previous frame first (at most half of the threads), then the sweep of the table
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    const uint read_parity = ((uint)pt0.w + 1u) & 1u;
    const uint n_new = min(min(grid.Load(pt_new_counter(read_parity) * 4u), PT_NEW_MAX), pu1.w / 2u);
    const uint slot = id.x < n_new ? (grid.Load((pt_new_list(read_parity) + id.x) * 4u) & pu0.z) : ((id.x + frame * pu1.w) & pu0.z);
    const uint base = slot * PT_CELL;
    if (cache.Load(base) == 0u) return;
    if (frame - cache.Load(base + 4) > 30u) return;
    const uint count = cache.Load(base + 8);
    const float3 wp = asfloat(cache.Load3(base + 16));
    const float3 wn = unpack_oct(cache.Load(base + 12));
    uint seed = hash(slot * 747796405u + frame * 2891336453u + 17u);
    const float3 vn = normalize(world_to_view_dir(wn));
    const float off = max(up_dir.w * 0.02, 0.02);
    const float3 o = world_to_view(wp) + vn * off;
    const uint nrays = max((uint)pt1.y, 1u);
    const float reach = radii.y * 1.5;
    float3 acc_l = 0.0, acc_g = 0.0;
    for (uint k = 0; k < nrays; ++k) {
        float3 d = cosine_dir(vn, (k + rnd(seed)) / nrays, rnd(seed));
        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
        RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = reach;
        q.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r);
        while (q.Proceed()) {
            if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
                q.CommitNonOpaqueTriangleHit();
        }
        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) { acc_g += sky.rgb; continue; }
        GeoRecord g = geos[q.CommittedInstanceID() + q.CommittedGeometryIndex()];
        const float t = q.CommittedRayT();
        const float3 hit_p = o + d * t;
        float3 albedo, hit_n, emitted;
        float3 radiance = shade_hit(g, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                                    d, hit_p, false, albedo, hit_n, emitted);
        const float3 hp = hit_p + hit_n * max(up_dir.w * 0.02, 0.01);
        float3 hit_e, hit_g;
        if (!pt_hit(hp, hit_n, true, hit_e, hit_g)) { hit_e = 0.0; hit_g = 0.0; }
        const float3 direct = pt_light_at(hp, hit_n, seed);
        const uint extra = (uint)max(pt4.y, 1.0) - 1u;
        if (extra == 0u) {
            acc_g += radiance + albedo * hit_g * pt1.z;
            acc_l += albedo * (direct + hit_e) * pt3.y + emitted * (PI * saturate(1.0 - t / reach));
        } else {
            // Full multi-bounce (path tracing, docs/raytracing.md): follow the surface BSDF for up to (pt4.y - 1) more
            // bounces. The cache value of a hit already holds all the light arriving there, so the explicit path REPLACES
            // it at every vertex but the last one (only the path's end reads the cache). Adding both counted the same
            // light twice per bounce: loop gain 0.62 * a * (1 + a) > 1 for the red channel of the lava levels, so the
            // cache diverged to an overbright red. Each vertex carries its BSDF weight times the bounce damping
            // (pt3.y emitted, pt1.z game-lit), exactly what the single-bounce recursion applies, so it stays bounded.
            acc_g += radiance;
            acc_l += albedo * direct * pt3.y + emitted * (PI * saturate(1.0 - t / reach));
            float3 o2 = hp, n2 = hit_n, a_c = albedo, e_c = hit_e, g_c = hit_g;
            float3 thr_l = 1.0, thr_g = 1.0;
            bool tail = true;
            GeoRecord gc = g;
            for (uint b = 0; b < extra; ++b) {
                const float rough = saturate(gc.material.y);
                const float metal = saturate(gc.material.z);
                const float spec_p = saturate(metal + (1.0 - rough) * 0.5);
                const bool spec = rnd(seed) < spec_p;
                const float3 d2 = spec ? ggx_dir(n2, rough, rnd(seed), rnd(seed)) : cosine_dir(n2, rnd(seed), rnd(seed));
                const float3 w = spec ? lerp(a_c, float3(1.0, 1.0, 1.0), metal) : a_c;   // BSDF weight of this vertex
                thr_l *= w * pt3.y; thr_g *= w * pt1.z;
                RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q2;
                RayDesc r2; r2.Origin = o2; r2.Direction = d2; r2.TMin = 0.0; r2.TMax = reach;
                q2.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r2);
                while (q2.Proceed()) {
                    if (q2.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                        alpha_pass(q2.CandidateInstanceID(), q2.CandidateGeometryIndex(), q2.CandidatePrimitiveIndex(), q2.CandidateTriangleBarycentrics()))
                        q2.CommitNonOpaqueTriangleHit();
                }
                if (q2.CommittedStatus() != COMMITTED_TRIANGLE_HIT) { acc_g += thr_g * sky.rgb; tail = false; break; }
                GeoRecord g2 = geos[q2.CommittedInstanceID() + q2.CommittedGeometryIndex()];
                const float t2 = q2.CommittedRayT();
                const float3 h2 = o2 + d2 * t2;
                float3 a2, nrm2, em2;
                const float3 rad2 = shade_hit(g2, q2.CommittedPrimitiveIndex(), q2.CommittedTriangleBarycentrics(), q2.CommittedObjectToWorld3x4(),
                                              d2, h2, false, a2, nrm2, em2);
                const float3 p2 = h2 + nrm2 * max(up_dir.w * 0.02, 0.01);
                float3 e2, gb2;
                if (!pt_hit(p2, nrm2, true, e2, gb2)) { e2 = 0.0; gb2 = 0.0; }
                const float3 dir2 = pt_light_at(p2, nrm2, seed);
                acc_g += thr_g * rad2;
                acc_l += thr_l * (a2 * dir2 * pt3.y + em2 * (PI * saturate(1.0 - t2 / reach)));
                a_c = a2; e_c = e2; g_c = gb2;
                gc = g2; n2 = nrm2; o2 = p2;
                if (lum(thr_l * a_c) < 0.02) break;
            }
            // the path's end: the cached light arriving there (the rest of the bounces)
            if (tail) {
                acc_l += thr_l * a_c * e_c * pt3.y;
                acc_g += thr_g * a_c * g_c * pt1.z;
            }
        }
    }
    acc_l /= nrays; acc_g /= nrays;
    const float3 old_l = asfloat(cache.Load3(base + 32)), old_g = asfloat(cache.Load3(base + 48));
    float3 new_l = acc_l, new_g = acc_g;
    if (count > 0u) {
        // firefly guard: a single ray may not lift the mean by more than a bounded factor
        const float ll = lum(acc_l), lo = lum(old_l) * 6.0 + 1.0;
        if (ll > lo) acc_l *= lo / ll;
        const float lg = lum(acc_g), lgo = lum(old_g) * 6.0 + 1.0;
        if (lg > lgo) acc_g *= lgo / lg;
        new_l = lerp(old_l, acc_l, max(1.0 / (count + 1.0), 1.0 / pt2.w));        // lights move: short history
        new_g = lerp(old_g, acc_g, max(1.0 / (count + 1.0), 1.0 / (pt2.w * 2.0)));
    }
    cache.Store3(base + 32, asuint(new_l));
    cache.Store3(base + 48, asuint(new_g));
    cache.Store(base + 8, min(count + 1u, 1023u));
}
