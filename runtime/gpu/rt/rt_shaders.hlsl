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
    float4 pt4;          // bounce quality 0..3, bounce depth 1..4, translucent shadows level 0..2, light grid far z
    // Lighting mood and specular of the traced lights (scene_relight.h, docs/NEXTGEN_OPTIONS_relight.md). Always present in
    // the cbuffer layout so next-gen fields below keep fixed offsets across Rl and non-Rl variants.
    float4 rl0;          // baked-light curve s, p, floor; w = 1 while the mood applies (moody / dark, gameplay frame), 2 with place light
    float4 rl1;          // level of surfaces without baked light, actor ambient share, far-occluder shadow strength, actor self-shadow floor
    float4 rl2;          // bounce share on the light-mapped world, specular gain (0 = off), specular bound, emitter size in the lobe
    float4 rl3;          // scale of the vertex shade after the curve, roughness override of the specular lobe (0 = the G-buffer's; test),
                         // z unused, w = least composite factor of the light-mapped world (lightfix; shadows / occlusion keep the mood's floor)
    // Next-gen SDR RT extensions (full-scene glossy reflections, unleashed PT, floor RTAO, char self-shadow, RGB translucent shadows)
    uint4 u8;            // glossy reflections: raw_refl (UAV), hist_refl_prev (SRV), hist_refl_cur (UAV), filt_refl (SRV)
    uint4 u9;            // x = raw_sh_tint (UAV), y = rt_ext_flags, z = raw_sh_tint (SRV), w = tier flags (rt_exact_lights ..)
    float4 viewp_prev;   // previous frame projection (for virtual hit-point reflection reprojection)
    float4 c2p0, c2p1, c2p2;   // current view -> previous view (3x4 rows)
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

// Tier flags in u9.w (rt_lighting.h fill_constants):
//   bit 0: exact lights: every one of the brightest lights traces its own shadow ray (no shared ray for clustered lights, no
//          dim-light shortcuts; the Ultra direct tier keeps the reference picture)
//   bit 1: conservative bounce: the bounce is traced on every second frame only, so the 2x2 phase advances once per traced frame
//   bit 2: this is a conservative bounce rest frame: no new diffuse bounce sample anywhere (CSTemporal keeps the history)
//   bit 3: conservative bounce floor: the bounce darkens the ambient by at most 10 % per channel (the arcade mood's own lower
//          bound) and brightens it as much as the other tiers do
bool rt_exact_lights() { return (u9.w & 1u) != 0u; }
bool rt_gi_rest() { return (u9.w & 4u) != 0u; }
bool rt_gi_soft_floor() { return (u9.w & 8u) != 0u; }
// the pixel of each 2x2 block that traces the bounce this frame: every pixel once in four (traced) frames, diagonal first
uint2 phase_offset() {
    static const uint2 kPhase[4] = {uint2(0, 0), uint2(1, 1), uint2(1, 0), uint2(0, 1)};
    const uint f = (uint)screen.w;
    return kPhase[((u9.w & 2u) != 0u ? f >> 1 : f) & 3u];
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
float3 cosine_dir_basis(float3 t, float3 b, float3 n, float u1, float u2) {
    float r = sqrt(u1), phi = 2.0 * PI * u2;
    float sp, cp; sincos(phi, sp, cp);
    return t * (r * cp) + b * (r * sp) + n * sqrt(max(0.0, 1.0 - u1));
}
float3 cosine_dir(float3 n, float u1, float u2) {
    float3 t, b; basis(n, t, b);
    return cosine_dir_basis(t, b, n, u1, u2);
}
// GGX (Trowbridge-Reitz) importance-sampled half vector around n; the path-tracing bounce uses it for the specular lobe
// (BSDF importance sampling of metal and glossy surfaces, docs/raytracing.md section 12). roughness is in [0, 1].
float3 ggx_dir(float3 n, float roughness, float u1, float u2) {
    const float a = max(roughness * roughness, 1e-3);
    const float phi = 2.0 * PI * u1;
    const float cos_theta = sqrt((1.0 - u2) / (1.0 + (a * a - 1.0) * u2));
    const float sin_theta = sqrt(max(0.0, 1.0 - cos_theta * cos_theta));
    float sp, cp; sincos(phi, sp, cp);
    float3 t, b; basis(n, t, b);
    return t * (cp * sin_theta) + b * (sp * sin_theta) + n * cos_theta;
}
// Eric Heitz (2018) GGX VNDF importance sampling: samples a microfacet normal visible from view vector v (towards camera)
// so glossy reflection rays never waste energy below the surface horizon.
float3 ggx_vndf_dir(float3 v, float3 n, float roughness, float u1, float u2) {
    const float a = max(roughness * roughness, 0.002);
    float3 t, b; basis(n, t, b);
    const float3 vl = float3(dot(v, t), dot(v, b), max(dot(v, n), 1e-3));
    const float3 vh = normalize(float3(a * vl.x, a * vl.y, vl.z));
    const float lensq = vh.x * vh.x + vh.y * vh.y;
    const float3 t1 = lensq > 1e-7 ? float3(-vh.y, vh.x, 0.0) * rsqrt(lensq) : float3(1.0, 0.0, 0.0);
    const float3 t2 = cross(vh, t1);
    const float r = sqrt(saturate(u1));
    const float phi = 2.0 * PI * u2;
    float sp, cp; sincos(phi, sp, cp);
    float p1 = r * cp;
    float p2 = r * sp;
    const float s = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - s) * sqrt(max(1.0 - p1 * p1, 0.0)) + s * p2;
    const float3 nh = p1 * t1 + p2 * t2 + sqrt(max(0.0, 1.0 - p1 * p1 - p2 * p2)) * vh;
    const float3 hl = normalize(float3(a * nh.x, a * nh.y, max(nh.z, 1e-4)));
    return normalize(t * hl.x + b * hl.y + n * hl.z);
}
uint rt_refl_level() { return u9.y & 3u; }
bool rt_unleashed() { return (u9.y & 4u) != 0u; }
bool rt_enhanced_ao_sh() { return (u9.y & 8u) != 0u; }
bool rt_rgb_trans() { return (u9.y & 16u) != 0u; }
// two halves in a word (exact for values read from half-precision targets)
uint pack_h2(float a, float b) { return f32tof16(a) | (f32tof16(b) << 16); }
float2 unpack_h2(uint u) { return float2(f16tof32(u), f16tof32(u >> 16)); }
// Shadow/AO history & filtered targets packed into 32 bits (R32_UINT): 11-bit vis, 11-bit ao, 5-bit len_sh, 5-bit len_ao.
// Halves VRAM bandwidth vs RGBA16F with equal-or-better precision on [0, 1] (0.00049 step) and exact integer history 0..31.
uint pack_sa(float vis, float ao, float len_sh, float len_ao) {
    const uint v = (uint)round(saturate(vis) * 2047.0);
    const uint a = (uint)round(saturate(ao) * 2047.0);
    const uint ls = min((uint)round(max(len_sh, 0.0)), 31u);
    const uint la = min((uint)round(max(len_ao, 0.0)), 31u);
    return v | (a << 11) | (ls << 22) | (la << 27);
}
float4 unpack_sa(uint p) {
    return float4(float(p & 2047u) * (1.0 / 2047.0), float((p >> 11) & 2047u) * (1.0 / 2047.0),
                  float((p >> 22) & 31u), float(p >> 27));
}
// Depth + octahedral normal + surface flag packed into 32 bits (R32_UINT):
// bits 0..14 = positive fp16 linear depth (0 = invalid surface), bit 15 = reflective marker, bits 16..23 / 24..31 = oct.xy.
// Halves VRAM/cache bandwidth across CSTrace, CSRestirDi, CSTemporal (5 reads/px), and CSAtrous (3 passes).
uint pack_zn(float z, float2 oct, bool is_refl) {
    const uint hz = min(f32tof16(clamp(z, 1e-3, 65000.0)), 0x7BFFu);
    const uint ox = (uint)round(saturate(oct.x * 0.5 + 0.5) * 255.0);
    const uint oy = (uint)round(saturate(oct.y * 0.5 + 0.5) * 255.0);
    return hz | (is_refl ? 0x8000u : 0u) | (ox << 16) | (oy << 24);
}
float4 unpack_zn(uint p) {
    if (p == 0u) return float4(0.0, 0.0, 0.0, 0.0);
    return float4(f16tof32(p & 0x7FFFu),
                  float((p >> 16) & 255u) * (2.0 / 255.0) - 1.0,
                  float(p >> 24) * (2.0 / 255.0) - 1.0,
                  (p & 0x8000u) != 0u ? 2.0 : 1.0);
}
float lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
// non-finite signals (a NaN / inf from one bad ray or a corrupt history texel) are dropped to 0 so they never enter an accumulation
float3 fin3(float3 v) { return all(isfinite(v)) ? v : float3(0.0, 0.0, 0.0); }
float4 fin4(float4 v) { return all(isfinite(v)) ? v : float4(0.0, 0.0, 0.0, 0.0); }
#ifdef GDL_RELIGHT
// lighting mood: the baked level remapped as the scene shader does it (scene_relight.h relight_level / relight_lm)
bool rl_on() { return rl0.w > 0.5; }
bool rl_props() { return rl0.w > 1.5; }            // pre-lit props are drawn in the light of their place (scene_render/scene_prop_light.h)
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
float pow5_1m(float x) { float u = 1.0 - x; float u2 = u * u; return u2 * u2 * u; }
float3 fresnel_schlick(float cos_theta, float3 f0) {
    return f0 + (1.0 - f0) * pow5_1m(cos_theta);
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
    Surface s = (Surface)0;
    float d = dep.Load(int3(px, 0));
    if (d <= 0.0) { s.valid = false; return s; }
    float4 g = gb.Load(int3(px, 0));
    s.cls = (uint)floor(g.z * 0.25 + 1e-3);
    if (s.cls == 0) { s.valid = false; return s; }
    s.direct = g.z - s.cls * 4.0;
    float4 a = al.Load(int3(px, 0));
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
    s.valid = true;
    return s;
}
// Lean surface read for trace / ReSTIR DI passes that never need albedo (except DLSS-RR)
Surface surface_trace(int2 px) {
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    Texture2D<float4> gb = ResourceDescriptorHeap[srv0.y];
    Texture2D<float4> mat = ResourceDescriptorHeap[u4.w];
    Surface s = (Surface)0;
    float d = dep.Load(int3(px, 0));
    if (d <= 0.0) { s.valid = false; return s; }
    float4 g = gb.Load(int3(px, 0));
    s.cls = (uint)floor(g.z * 0.25 + 1e-3);
    if (s.cls == 0) { s.valid = false; return s; }
    s.direct = g.z - s.cls * 4.0;
    float4 m = mat.Load(int3(px, 0));
    s.material = (uint)round(m.x * 255.0);
    s.roughness = m.y;
    s.metallic = m.z;
    s.emission = m.w;
    s.amb = g.w;
    s.n = oct_decode(g.xy);
    s.p = view_pos(px, d);
    s.valid = true;
    return s;
}
// Lean surface read for GI bounce passes that never touch albedo, direct/ambient shade, or roughness/metallic/emission
Surface surface_gi(int2 px, bool need_mat = true) {
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    Texture2D<float4> gb = ResourceDescriptorHeap[srv0.y];
    Surface s = (Surface)0;
    float d = dep.Load(int3(px, 0));
    if (d <= 0.0) { s.valid = false; return s; }
    float4 g = gb.Load(int3(px, 0));
    s.cls = (uint)floor(g.z * 0.25 + 1e-3);
    if (s.cls == 0) { s.valid = false; return s; }
    if (need_mat) {
        Texture2D<float4> mat = ResourceDescriptorHeap[u4.w];
        s.material = (uint)round(mat.Load(int3(px, 0)).x * 255.0);
    }
    s.n = oct_decode(g.xy);
    s.p = view_pos(px, d);
    s.valid = true;
    return s;
}

// ---------------------------------------------------------------- dynamic-light terms and picks
// One light's contribution at a surface point: Lambert diffuse plus a bounded GGX lobe, WITHOUT the surface's albedo and
// without visibility. Every estimator and the brute-force reference (debug view 13) sum this same quantity.
struct LightTerm { float3 value; float3 dir; float distance; };
struct LightView {
    float3 view_dir; float ndotv; float roughness; float f0; float scene_range;
    float a2; float a2_m1; float k; float one_m_k; float gv_scale; float diffuse_w; float one_m_f0;
};
LightView light_view(Surface s) {
    LightView lv = (LightView)0;
    lv.scene_range = max(up_dir.w, 1.0) * 12.0;
#ifdef GDL_RELIGHT
    // When relight specular is on (rl2.y > 0), light_term returns plain irradiance and never reads the GGX fields below.
    [branch] if (rl2.y > 0.0) return lv;
#endif
    lv.roughness = max(s.roughness, 0.04);
    lv.f0 = lerp(0.04, 1.0, s.metallic);
    lv.one_m_f0 = 1.0 - lv.f0;
    lv.diffuse_w = 1.0 - s.metallic;
    lv.view_dir = normalize(-s.p);
    lv.ndotv = max(dot(s.n, lv.view_dir), 1e-3);
    const float a = max(lv.roughness * lv.roughness, 0.02);
    lv.a2 = a * a;
    lv.a2_m1 = lv.a2 - 1.0;
    const float r1 = max(lv.roughness + 1.0, 0.02);
    lv.k = r1 * r1 * 0.125;
    lv.one_m_k = 1.0 - lv.k;
    // gv / (4 * ndotv) * PI = (1 / (ndotv * (1 - k) + k)) * (PI / 4), constant across all lights for this pixel
    lv.gv_scale = (PI * 0.25) / max(lv.ndotv * lv.one_m_k + lv.k, 1e-5);
    return lv;
}
bool light_term(Surface s, LightView lv, float4 pr, float4 ci, out LightTerm t) {
    t.value = 0.0; t.dir = 0.0; t.distance = 0.0;
    if (ci.w <= 0.0) return false;
    const float3 delta = pr.xyz - s.p;
    const float nd = dot(s.n, delta);
    if (nd <= 0.0) return false;
    const float range = pr.w > 0.0 ? pr.w : lv.scene_range;
    const float d2 = dot(delta, delta);
    if (d2 <= 1e-6 || d2 >= range * range) return false;
    const float inv_dist = rsqrt(d2);
    const float distance = d2 * inv_dist;
    const float3 ldir = delta * inv_dist;
    const float ndotl = nd * inv_dist;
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
    const float f = lv.f0 + lv.one_m_f0 * pow5_1m(vdot_h);
    // GGX lobe relative to the Lambert lobe (x PI), using pixel-invariant terms from LightView
    const float denom_d = ndoth * ndoth * lv.a2_m1 + 1.0;
    const float D = lv.a2 / max(PI * denom_d * denom_d, 1e-5);
    const float gl_over_ndotl = 1.0 / max(ndotl * lv.one_m_k + lv.k, 1e-5);
    const float specular = min(D * lv.gv_scale * gl_over_ndotl * f, 6.0);
    t.value = incoming * ndotl * (lv.diffuse_w * (1.0 - f) + specular);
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
// Register-only top-4 light tracker (the default kDefaultShadowLights = 4): avoids dynamically-indexed
// local-memory arrays in the common path while keeping exact top-k ordering and eviction semantics.
struct DlTop4 { float4 w; uint4 idx; };
struct DlTop4Val { float4 vr, vg, vb; };
DlTop4 dl_top4_init() { DlTop4 t; t.w = -1.0; t.idx = 0u; return t; }
DlTop4Val dl_top4_val_init() { DlTop4Val v; v.vr = 0.0; v.vg = 0.0; v.vb = 0.0; return v; }
bool dl_top4_insert_evict(inout DlTop4 t, uint k, uint light, float w, out uint ev_light, out float ev_w) {
    float cw = w; uint ci = light;
    if (k >= 1u && cw > t.w.x) { float tw = t.w.x; uint ti = t.idx.x; t.w.x = cw; t.idx.x = ci; cw = tw; ci = ti; }
    if (k >= 2u && cw > t.w.y) { float tw = t.w.y; uint ti = t.idx.y; t.w.y = cw; t.idx.y = ci; cw = tw; ci = ti; }
    if (k >= 3u && cw > t.w.z) { float tw = t.w.z; uint ti = t.idx.z; t.w.z = cw; t.idx.z = ci; cw = tw; ci = ti; }
    if (k >= 4u && cw > t.w.w) { float tw = t.w.w; uint ti = t.idx.w; t.w.w = cw; t.idx.w = ci; cw = tw; ci = ti; }
    ev_light = ci; ev_w = cw;
    return cw > 0.0;
}
bool dl_top4_insert_evict_val(inout DlTop4 t, inout DlTop4Val tv, uint k, uint light, float w, float3 val,
                              out uint ev_light, out float ev_w, out float3 ev_val) {
    float cw = w; uint ci = light; float3 cv = val;
    if (k >= 1u && cw > t.w.x) { float tw = t.w.x; uint ti = t.idx.x; float3 v0 = float3(tv.vr.x, tv.vg.x, tv.vb.x); t.w.x = cw; t.idx.x = ci; tv.vr.x = cv.r; tv.vg.x = cv.g; tv.vb.x = cv.b; cw = tw; ci = ti; cv = v0; }
    if (k >= 2u && cw > t.w.y) { float tw = t.w.y; uint ti = t.idx.y; float3 v0 = float3(tv.vr.y, tv.vg.y, tv.vb.y); t.w.y = cw; t.idx.y = ci; tv.vr.y = cv.r; tv.vg.y = cv.g; tv.vb.y = cv.b; cw = tw; ci = ti; cv = v0; }
    if (k >= 3u && cw > t.w.z) { float tw = t.w.z; uint ti = t.idx.z; float3 v0 = float3(tv.vr.z, tv.vg.z, tv.vb.z); t.w.z = cw; t.idx.z = ci; tv.vr.z = cv.r; tv.vg.z = cv.g; tv.vb.z = cv.b; cw = tw; ci = ti; cv = v0; }
    if (k >= 4u && cw > t.w.w) { float tw = t.w.w; uint ti = t.idx.w; float3 v0 = float3(tv.vr.w, tv.vg.w, tv.vb.w); t.w.w = cw; t.idx.w = ci; tv.vr.w = cv.r; tv.vg.w = cv.g; tv.vb.w = cv.b; cw = tw; ci = ti; cv = v0; }
    ev_light = ci; ev_w = cw; ev_val = cv;
    return cw > 0.0;
}
uint dl_top4_idx(DlTop4 t, uint j) { return j == 0u ? t.idx.x : j == 1u ? t.idx.y : j == 2u ? t.idx.z : t.idx.w; }
uint dl_top4_count(DlTop4 t, uint k) {
    return (k >= 1u && t.w.x > 0.0 ? 1u : 0u) + (k >= 2u && t.w.y > 0.0 ? 1u : 0u) +
           (k >= 3u && t.w.z > 0.0 ? 1u : 0u) + (k >= 4u && t.w.w > 0.0 ? 1u : 0u);
}
uint4 dl_top4_mask(DlTop4 t, uint nx) {
    uint4 m = uint4(0u, 0u, 0u, 0u);
    if (nx >= 1u) { const uint li = t.idx.x; m |= select(uint4(0u, 1u, 2u, 3u) == ((li >> 5) & 3u).xxxx, uint4(1u, 1u, 1u, 1u) << (li & 31u), 0u); }
    if (nx >= 2u) { const uint li = t.idx.y; m |= select(uint4(0u, 1u, 2u, 3u) == ((li >> 5) & 3u).xxxx, uint4(1u, 1u, 1u, 1u) << (li & 31u), 0u); }
    if (nx >= 3u) { const uint li = t.idx.z; m |= select(uint4(0u, 1u, 2u, 3u) == ((li >> 5) & 3u).xxxx, uint4(1u, 1u, 1u, 1u) << (li & 31u), 0u); }
    if (nx >= 4u) { const uint li = t.idx.w; m |= select(uint4(0u, 1u, 2u, 3u) == ((li >> 5) & 3u).xxxx, uint4(1u, 1u, 1u, 1u) << (li & 31u), 0u); }
    return m;
}
static const uint kMaxExact = 16;
struct DlTop { float w[kMaxExact]; uint idx[kMaxExact]; };
DlTop dl_top_init() { DlTop t; [unroll] for (uint j = 0; j < kMaxExact; ++j) { t.w[j] = -1.0; t.idx[j] = 0u; } return t; }
// Inserts (light, w) into the top-k brightest lights; returns true and outputs the evicted (ev_light, ev_w)
// whenever an entry is displaced (or when this candidate itself does not enter the top-k). Every evicted item is
// guaranteed not to be in the final top-k, enabling single-pass reservoir sampling of the remaining lights.
bool dl_top_insert_evict(inout DlTop t, uint k, uint light, float w, out uint ev_light, out float ev_w) {
    if (k > 0u && w <= t.w[k - 1u]) { ev_light = light; ev_w = w; return w > 0.0; }
    float cw = w; uint ci = light;
    for (uint j = 0; j < k; ++j) {
        if (cw > t.w[j]) { const float tw = t.w[j]; const uint ti = t.idx[j]; t.w[j] = cw; t.idx[j] = ci; cw = tw; ci = ti; }
    }
    ev_light = ci; ev_w = cw;
    return cw > 0.0;
}
void dl_top_insert(inout DlTop t, uint k, uint light, float w) {
    uint el; float ew;
    dl_top_insert_evict(t, k, light, w, el, ew);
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
    Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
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
// Single-pass traversal keeps one TLAS walk per unoccluded ray and avoids duplicating RayQuery register state.
float trace_visibility_soft(float3 o, float3 d, float tmax, uint mask) {
    const float pass_through = pt4.z > 1.5 ? 0.4 : 0.7;   // high: 40% survives each translucent surface, low: 70%
    float trans = 1.0;
    // Translucent instances (mask 0x08, g.tint.w > 1.5) are always non-opaque candidates and never call
    // CommitNonOpaqueTriangleHit(), so ACCEPT_FIRST_HIT_AND_END_SEARCH terminates immediately on any opaque
    // or alpha-passing cutout occluder while still visiting every translucent surface along unblocked rays.
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            GeoRecord g = geos[q.CandidateInstanceID() + q.CandidateGeometryIndex()];
            if (g.tex != 0) {
                uint3 k = tri_indices(g, q.CandidatePrimitiveIndex());
                Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
                if (t.SampleLevel(s_wrap, bary_uv(g, k, q.CandidateTriangleBarycentrics()), 0).a <= g.c0.y) continue;
            }
            if (g.tint.w > 1.5) {
                trans *= pass_through;
                if (trans < 0.005) { q.Abort(); return 0.0; }
                continue;
            }   // translucent: pass through, keep marching
            q.CommitNonOpaqueTriangleHit();
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : trans;
}
// Binary visibility returning hit distance (or tmax on miss) for single-ray near/far key shadow testing
float trace_visibility_hard_t(float3 o, float3 d, float tmax, uint mask) {
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? q.CommittedRayT() : tmax;
}
// RGB colored transmissive shadow query against mask 0x08u only (opaque casters tested separately by caller).
float trace_trans_rgb_only(float3 o, float3 d, float tmax, out float3 rgb_tint) {
    rgb_tint = float3(1.0, 1.0, 1.0);
    const float pass_through = pt4.z > 1.5 ? 0.45 : 0.72;
    float trans = 1.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, 0x08u, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            GeoRecord g = geos[q.CandidateInstanceID() + q.CandidateGeometryIndex()];
            float3 tc = g.tint.rgb;
            if (g.tex != 0) {
                uint3 k = tri_indices(g, q.CandidatePrimitiveIndex());
                Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
                float4 s = t.SampleLevel(s_wrap, bary_uv(g, k, q.CandidateTriangleBarycentrics()), 0);
                if (s.a <= g.c0.y) continue;
                tc = s.rgb;
            }
            const float peak = max(tc.r, max(tc.g, tc.b));
            const float low = min(tc.r, min(tc.g, tc.b));
            const float sat = (peak - low) / max(peak, 1e-3);
            const float3 norm_hue = peak > 1e-3 ? tc / peak : float3(1.0, 1.0, 1.0);
            const float3 filter_c = lerp(float3(1.0, 1.0, 1.0), saturate(norm_hue * 1.25 + 0.08), sat * (1.0 - pass_through) * 1.35);
            rgb_tint *= filter_c;
            trans *= lerp(pass_through, min(pass_through * 1.35, 0.88), sat);
            if (trans < 0.01) { q.Abort(); return 0.0; }
        }
    }
    return trans;
}
float trace_visibility(float3 o, float3 d, float tmax, uint mask) {
    if ((mask & 0x08u) == 0u) return trace_visibility_hard(o, d, tmax, mask);
    // Unified single-RayQuery visibility: avoids duplicating inline RayQuery register state machines across hard/soft branches.
    const bool soft = pt4.z > 0.5;
    const float pass_through = pt4.z > 1.5 ? 0.4 : 0.7;
    float trans = 1.0;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            GeoRecord g = geos[q.CandidateInstanceID() + q.CandidateGeometryIndex()];
            if (g.tex != 0) {
                uint3 k = tri_indices(g, q.CandidatePrimitiveIndex());
                Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
                if (t.SampleLevel(s_wrap, bary_uv(g, k, q.CandidateTriangleBarycentrics()), 0).a <= g.c0.y) continue;
            }
            if (soft && g.tint.w > 1.5) {
                trans *= pass_through;
                if (trans < 0.005) { q.Abort(); return 0.0; }
                continue;
            }
            q.CommitNonOpaqueTriangleHit();
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : trans;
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
                 float3 hit_p, bool shadows, bool need_normal, out float3 albedo, out float3 hit_n, out float3 emitted) {
    uint3 k = tri_indices(g, primitive);
    float3 w = float3(1.0 - b.x - b.y, b.x, b.y);
    albedo = g.tint.rgb;
    float2 uv2 = 0.0;
    if (g.tex != 0 && g.lm != 0) {
        // Load both uv and uv2 in one 128-bit load per vertex instead of two 64-bit loads
        const float4 u0 = asfloat(vbuf.Load4(k.x * 44 + 12));
        const float4 u1 = asfloat(vbuf.Load4(k.y * 44 + 12));
        const float4 u2 = asfloat(vbuf.Load4(k.z * 44 + 12));
        const float4 uv_all = u0 * w.x + u1 * w.y + u2 * w.z;
        Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
        albedo = t.SampleLevel(s_wrap, (uv_all.xy * g.uvx.xy + g.uvx.zw) * g.uvs, 2).rgb;
        uv2 = uv_all.zw * g.lms;
    } else if (g.tex != 0) {
        Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
        albedo = t.SampleLevel(s_wrap, bary_uv(g, k, b), 2).rgb;
    } else if (g.lm != 0) {
        uv2 = (vtx_uv2(k.x) * w.x + vtx_uv2(k.y) * w.y + vtx_uv2(k.z) * w.z) * g.lms;
    }
    emitted = albedo * albedo * g.material.w;     // squared: the saturated core of the texture glows, its dark crust less
    uint mode = (uint)g.c0.z;
    const bool compute_n = need_normal || (g.lm == 0 && (mode == 1 || mode == 3));
    hit_n = -d;
    float sh_preloaded = 0.0;
    bool have_sh = false;
    if (compute_n) {
        if (g.lm == 0 && (mode == 2 || mode == 4)) {
            const float4 n0 = asfloat(vbuf.Load4(k.x * 44 + 28));
            const float4 n1 = asfloat(vbuf.Load4(k.y * 44 + 28));
            const float4 n2 = asfloat(vbuf.Load4(k.z * 44 + 28));
            const float4 ns = n0 * w.x + n1 * w.y + n2 * w.z;
            hit_n = ns.xyz; sh_preloaded = ns.w; have_sh = true;
        } else {
            hit_n = vtx_nrm(k.x) * w.x + vtx_nrm(k.y) * w.y + vtx_nrm(k.z) * w.z;
        }
        hit_n = dot(hit_n, hit_n) > 1e-8 ? mul((float3x3)transform, hit_n) : -d;
        hit_n = normalize(hit_n);
        if (dot(hit_n, d) > 0) hit_n = -hit_n;
    }
    float3 light_term;
#ifdef GDL_RELIGHT
    // lighting mood: a prop with a place light (scene_render/scene_prop_light.h) is as light as its place: c0.w = class + factor / 4
    const float place = rl_on() ? frac(g.c0.w) * 4.0 : 0.0;
#endif
    if (g.lm != 0) {
        Texture2D l = ResourceDescriptorHeap[NonUniformResourceIndex(g.lm)];
        light_term = l.SampleLevel(s_clamp, uv2, 0).rgb;
#ifdef GDL_RELIGHT
        if (rl_on()) light_term = rl_light(light_term);      // lighting mood: the bounce sees the compressed baked light
#endif
    } else if (mode == 2 || mode == 4) {
        float sh = have_sh ? sh_preloaded : (vtx_shade(k.x) * w.x + vtx_shade(k.y) * w.y + vtx_shade(k.z) * w.z);
        float v = mode == 4 ? sh * shadeg.z / 255.0 + shadeg.w + g.c0.x : shadeg.w + g.c0.x + shadeg.z * (1.0 - sh / 255.0);
        light_term = saturate(v / 255.0).xxx;
#ifdef GDL_RELIGHT
        if (place > 0.0) light_term = saturate(light_term * place);
        else if (rl_on() && g.material.w <= 0.0 && light_term.x < 0.98) light_term = (rl_level(light_term.x) * rl3.x).xxx;   // (full shade: skies, liquids)
#endif
    } else if (mode == 1 || mode == 3) {
        // the directional light, shadowed, plus the ambient offset
        float nl = max(0.0, dot(hit_n, light_dir.xyz));
        float direct = nl * shadeg.x * light.w / 255.0;
        if (shadows && direct > 0.0 && counts.z > 0.5) direct *= trace_visibility(hit_p + hit_n * up_dir.w * 0.02, light_dir.xyz, radii.z, 0xFF);
        light_term = saturate(direct + (shadeg.y + g.c0.x) / 255.0).xxx;
#ifdef GDL_RELIGHT
        if (rl_on()) light_term = saturate((direct + (shadeg.y + g.c0.x) / 255.0 * rl1.y) * (place > 0.0 ? place : 1.0)).xxx;
#endif
    } else {
        light_term = (0.75).xxx;
#ifdef GDL_RELIGHT
        if (rl_on() && g.material.w <= 0.0) light_term *= place > 0.0 ? place : rl1.x;
#endif
    }
    return albedo * light_term;
}

// ================================================================ path tracing: light sampling and the world radiance cache
// Compact 1 MB SoA key array at offset 0 (keys[slot] at slot * 4, 0 = empty; 8 linear probes fit in 1 cache line),
// followed by 64-byte payloads at PT_KEY_BYTES + slot * PT_CELL: 0 key, 4 frame last touched, 8 sample count,
// 12 packed octahedral world normal, 16 world position (xyz), 32 irradiance of the lights (rgb), 48 radiance of game-lit surfaces (rgb).
static const uint PT_CELL = 64;
static const uint PT_KEY_BYTES = (1u << 18) * 4u;
bool pt_on() { return pt0.x > 0.5; }
float3 cam_world() { return float3(c2w0.w, c2w1.w, c2w2.w); }
float3 view_to_world(float3 p) { return float3(dot(c2w0.xyz, p) + c2w0.w, dot(c2w1.xyz, p) + c2w1.w, dot(c2w2.xyz, p) + c2w2.w); }
float3 view_to_world_dir(float3 d) { return float3(dot(c2w0.xyz, d), dot(c2w1.xyz, d), dot(c2w2.xyz, d)); }
float3 world_to_view(float3 p) { return float3(dot(w2v0.xyz, p) + w2v0.w, dot(w2v1.xyz, p) + w2v1.w, dot(w2v2.xyz, p) + w2v2.w); }
float3 world_to_view_dir(float3 d) { return float3(dot(w2v0.xyz, d), dot(w2v1.xyz, d), dot(w2v2.xyz, d)); }
uint pack_oct(float3 n) { float2 e = oct_encode(n) * 0.5 + 0.5; return (uint)(saturate(e.x) * 65535.0 + 0.5) | ((uint)(saturate(e.y) * 65535.0 + 0.5) << 16); }
float3 unpack_oct(uint u) { return oct_decode(float2(u & 0xFFFFu, u >> 16) * (2.0 / 65535.0) - 1.0); }

// key of the cell of a world point: coarser cells further from the camera (up to 16x), six normal buckets
uint pt_key_cell(float3 wp, float3 wn, out uint slot0, out float cell, out int3 c_out, out uint lod_nb) {
    float dist = length(wp - cam_world());
    uint lod = (uint)clamp(floor(log2(max(dist / (pt0.z * 10.0), 1.0))), 0.0, 4.0);
    cell = pt0.z * (float)(1u << lod);
    int3 c = (int3)floor(wp / cell);
    c_out = c;
    float3 a = abs(wn);
    uint nb = (a.x >= a.y && a.x >= a.z) ? (wn.x >= 0.0 ? 0u : 1u) : (a.y >= a.z ? (wn.y >= 0.0 ? 2u : 3u) : (wn.z >= 0.0 ? 4u : 5u));
    lod_nb = lod * 8u + nb;
    uint h = hash((uint)c.x * 0x9E3779B1u + hash((uint)c.y * 0x85EBCA6Bu + hash((uint)c.z * 0xC2B2AE35u + lod_nb)));
    slot0 = hash(h ^ 0xB5297A4Du) & pu0.z;
    return h | 1u;
}
uint pt_key(float3 wp, float3 wn, out uint slot0, out float cell) {
    int3 c_unused; uint ln_unused;
    return pt_key_cell(wp, wn, slot0, cell, c_unused, ln_unused);
}
// New cells are queued (per frame parity) so that the update pass fills them the next frame instead of waiting for the sweep:
// the light grid buffer holds, after its cells, two counters and two lists of PT_NEW_MAX slot indices.
static const uint PT_NEW_MAX = 16384;
uint pt_new_counter(uint parity) { return pu1.x * pu1.y * pu1.z * 17u + parity; }
uint pt_new_list(uint parity) { return pu1.x * pu1.y * pu1.z * 17u + 4u + parity * PT_NEW_MAX; }
void pt_enqueue(uint slot) {
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    const uint ctr_off = pt_new_counter((uint)pt0.w & 1u) * 4u;
    if (grid.Load(ctr_off) >= PT_NEW_MAX) return;
    uint idx;
    grid.InterlockedAdd(ctr_off, 1u, idx);
    if (idx < PT_NEW_MAX) grid.Store((pt_new_list((uint)pt0.w & 1u) + idx) * 4u, slot);
}
// slot of the cell of a point (8-slot probe over compact 1 MB SoA key array); insert: claim an empty or long-stale slot
uint pt_find_key(RWByteAddressBuffer cache, uint key, uint slot0, float3 wp, float3 wn, bool insert) {
    if (!insert) {
        [unroll] for (uint k = 0; k < 8; ++k) {
            const uint slot = (slot0 + k) & pu0.z;
            const uint cur = cache.Load(slot * 4u);
            if (cur == key) return slot;
            if (cur == 0u) return ~0u;
        }
        return ~0u;
    }
    const uint frame = (uint)pt0.w;
    [unroll] for (uint k = 0; k < 8; ++k) {
        const uint slot = (slot0 + k) & pu0.z;
        const uint cur = cache.Load(slot * 4u);
        const uint pbase = PT_KEY_BYTES + slot * PT_CELL;
        if (cur == key) {
            if (frame - cache.Load(pbase + 4u) >= 8u) cache.Store(pbase + 4u, frame);
            return slot;
        }
        if (cur == 0u || frame - cache.Load(pbase + 4u) > 90u) {
            uint old;
            cache.InterlockedCompareExchange(slot * 4u, cur, key, old);
            if (old == cur) {
                cache.Store4(pbase, uint4(key, frame, 0u, pack_oct(wn)));
                cache.Store3(pbase + 16u, asuint(wp));
                cache.Store3(pbase + 32u, uint3(0, 0, 0));
                cache.Store3(pbase + 48u, uint3(0, 0, 0));
                pt_enqueue(slot);
                return slot;
            }
            if (old == key) return slot;
        }
    }
    return ~0u;
}
uint pt_find(RWByteAddressBuffer cache, float3 wp, float3 wn, bool insert, out float cell) {
    uint slot0;
    const uint key = pt_key(wp, wn, slot0, cell);
    return pt_find_key(cache, key, slot0, wp, wn, insert);
}
bool pt_read(RWByteAddressBuffer cache, uint slot, out float3 e_light, out float3 l_gi) {
    const uint base = PT_KEY_BYTES + slot * PT_CELL;
    if (cache.Load(base + 8u) == 0u) { e_light = 0.0; l_gi = 0.0; return false; }
    e_light = asfloat(cache.Load3(base + 32u)); l_gi = asfloat(cache.Load3(base + 48u));
    return true;
}
bool pt_read_light(RWByteAddressBuffer cache, uint slot, out float3 e_light) {
    const uint base = PT_KEY_BYTES + slot * PT_CELL;
    if (cache.Load(base + 8u) == 0u) { e_light = 0.0; return false; }
    e_light = asfloat(cache.Load3(base + 32u));
    return true;
}
bool pt_read_gi(RWByteAddressBuffer cache, uint slot, out float3 l_gi) {
    const uint base = PT_KEY_BYTES + slot * PT_CELL;
    if (cache.Load(base + 8u) == 0u) { l_gi = 0.0; return false; }
    l_gi = asfloat(cache.Load3(base + 48u));
    return true;
}
// cache radiance at a surface point of a ray hit: the cell of the point (inserted when new, so that it gets filled)
bool pt_hit(float3 view_p, float3 view_n, bool insert, out float3 e_light, out float3 l_gi) {
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    float cell;
    const uint slot = pt_find(cache, view_to_world(view_p), view_to_world_dir(view_n), insert, cell);
    e_light = 0.0; l_gi = 0.0;
    return slot != ~0u && pt_read(cache, slot, e_light, l_gi);
}
// GI-only cache lookup at a diffuse bounce hit (avoids loading unused e_light channel and count: newly claimed cells zero base+48)
bool pt_hit_gi(float3 view_p, float3 view_n, out float3 l_gi) {
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    float cell;
    const uint slot = pt_find(cache, view_to_world(view_p), view_to_world_dir(view_n), false, cell);
    if (slot == ~0u) { l_gi = 0.0; return false; }
    l_gi = asfloat(cache.Load3(PT_KEY_BYTES + slot * PT_CELL + 48u));
    return true;
}
// cache light irradiance at a visible surface point: one random neighbour in the tangent plane (the denoiser integrates
// the stochastic cell filtering over 12 frames x 20 taps), with the point's own cell as fallback; only phase pixels
// insert/touch (and only look up self proactively when inserting) to cut hash probes up to 3x on non-phase pixels.
bool pt_query_light(float3 view_p, float3 view_n, bool can_insert, inout uint seed, out float3 e_light) {
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    const float3 wp = view_to_world(view_p), wn = view_to_world_dir(view_n);
    uint slot0, lod_nb;
    float cell;
    int3 c_self;
    const uint self_key = pt_key_cell(wp, wn, slot0, cell, c_self, lod_nb);
    uint self_slot = ~0u;
    bool self_looked = false;
    if (can_insert) {
        self_slot = pt_find_key(cache, self_key, slot0, wp, wn, true);
        self_looked = true;
    }
    float3 t, b; basis(wn, t, b);
    const float2 j = float2(rnd(seed), rnd(seed)) - 0.5;
    const float3 wp_j = wp + (t * j.x + b * j.y) * (cell * 1.1);
    const int3 c_j = (int3)floor(wp_j / cell);
    if (!all(c_j == c_self)) {
        const uint h = hash((uint)c_j.x * 0x9E3779B1u + hash((uint)c_j.y * 0x85EBCA6Bu + hash((uint)c_j.z * 0xC2B2AE35u + lod_nb)));
        const uint s0 = hash(h ^ 0xB5297A4Du) & pu0.z;
        const uint nb = pt_find_key(cache, h | 1u, s0, wp_j, wn, false);
        if (nb != ~0u && pt_read_light(cache, nb, e_light)) return true;
    }
    if (!self_looked) self_slot = pt_find_key(cache, self_key, slot0, wp, wn, false);
    if (self_slot != ~0u) {
        // Newly claimed cells zero base+32, so loading e_light directly avoids an extra count load on the fallback path.
        e_light = asfloat(cache.Load3(PT_KEY_BYTES + self_slot * PT_CELL + 32u));
        return true;
    }
    e_light = 0.0;
    return false;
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
float pt_shadow_l(float3 origin, PtLight l, float2 u) {
    float3 to = l.pos_range.xyz - origin;
    float d2 = max(dot(to, to), 1e-8);
    float inv_d = rsqrt(d2);
    float dd = d2 * inv_d;
    float3 dir = to * inv_d;
    if (l.radius.x > 1e-4) {
        float3 t, b;
        basis(dir, t, b);
        float a = 2.0 * PI * u.x, r = sqrt(u.y) * l.radius.x;
        float sa, ca; sincos(a, sa, ca);
        float3 v = to + (t * ca + b * sa) * r;
        float v2 = max(dot(v, v), 1e-8);
        float inv_v = rsqrt(v2);
        dd = v2 * inv_v;
        dir = v * inv_v;
    }
    return trace_visibility(origin, dir, shadow_reach_r(l.pos_range.w, dd), 0xFF);
}
float pt_shadow_u(float3 origin, uint light, float2 u) {
    return pt_shadow_l(origin, pt_lights[light], u);
}
// light grid cell (view-space froxel) of a pixel
uint pt_grid_cell(int2 px, float z) {
    float2 f = (float2(px) + 0.5 - window.xy) / max(window.zw - window.xy, 1.0);
    uint cx = min((uint)(saturate(f.x) * pu1.x), pu1.x - 1u), cy = min((uint)(saturate(f.y) * pu1.y), pu1.y - 1u);
    uint cz = (uint)clamp(log2(max(z, pt2.x) / pt2.x) * pt2.y, 0.0, (float)(pu1.z - 1u));
    return (cz * pu1.y + cy) * pu1.x + cx;
}
// irradiance of the lights at a view-space point (Lambert, no albedo): a weighted reservoir over the lights, one soft shadow
// ray for the selected one. Uses the view-space light grid for in-frustum hits, falling back to the full light list off-screen.
float3 pt_light_at(float3 p, float3 n, inout uint seed) {
    const uint count = (uint)pt1.w;
    if (count == 0u) return 0.0;
    float wsum = 0.0, selp = 0.0, crowd = 0.0;
    uint sel = ~0u;
    float3 selv = 0.0;
    const float scene_range = max(up_dir.w, 1.0) * 12.0;
    const float grid_zfar = pt4.w > 0.0 ? pt4.w : (pt2.x * exp2((float)pu1.z / pt2.y));
    bool use_grid = false;
    uint gbase = 0u, gcount = 0u;
    if (p.z > 0.01 && p.z <= grid_zfar) {
        const float inv_z = 1.0 / p.z;
        const float gx = p.x * inv_z * viewp.x + viewp.z;
        const float gy = p.y * inv_z * viewp.y + viewp.w;
        const float2 pix = float2(gx * rtsize.x / screen.x, (screen.y - gy) * rtsize.y / screen.y) + jit.xy;
        if (all(pix >= window.xy) && all(pix < window.zw)) {
            use_grid = true;
            gbase = pt_grid_cell(int2(floor(pix)), p.z) * 17u;
        }
    }
    if (use_grid) {
        RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
        const uint n_total = grid.Load(gbase * 4u);
        if (n_total == 0u) return 0.0;
        gcount = min(n_total, 16u);
        uint4 cached_ids = 0;
        for (uint k = 0; k < gcount; ++k) {
            if ((k & 3u) == 0u) cached_ids = grid.Load4((gbase + 1u + k) * 4u);
            const uint i = (k & 3u) == 0u ? cached_ids.x : (k & 3u) == 1u ? cached_ids.y : (k & 3u) == 2u ? cached_ids.z : cached_ids.w;
            PtLight l = pt_lights[i];
            if (l.color_intensity.w <= 0.0) continue;
            float3 delta = l.pos_range.xyz - p;
            float nd = dot(n, delta);
            if (nd <= 0.0) continue;
            float range = l.pos_range.w > 0.0 ? l.pos_range.w : scene_range;
            float d2 = dot(delta, delta);
            if (d2 <= 1e-6 || d2 >= range * range) continue;
            float inv_dist = rsqrt(d2);
            float dist = d2 * inv_dist;
            float nl = nd * inv_dist;
            float f = saturate(1.0 - dist / range);
            float3 v = l.color_intensity.rgb * (l.color_intensity.w * f * f * nl);
            float pdf = max(lum(v), 1e-5);
            wsum += pdf; crowd += 1.0;
            if (rnd(seed) < pdf / wsum) { sel = i; selv = v; selp = pdf; }
        }
    } else {
        for (uint i = 0; i < count; ++i) {
            PtLight l = pt_lights[i];
            if (l.color_intensity.w <= 0.0) continue;
            float3 delta = l.pos_range.xyz - p;
            float nd = dot(n, delta);
            if (nd <= 0.0) continue;
            float range = l.pos_range.w > 0.0 ? l.pos_range.w : scene_range;
            float d2 = dot(delta, delta);
            if (d2 <= 1e-6 || d2 >= range * range) continue;
            float inv_dist = rsqrt(d2);
            float dist = d2 * inv_dist;
            float nl = nd * inv_dist;
            float f = saturate(1.0 - dist / range);
            float3 v = l.color_intensity.rgb * (l.color_intensity.w * f * f * nl);
            float pdf = max(lum(v), 1e-5);
            wsum += pdf; crowd += 1.0;
            if (rnd(seed) < pdf / wsum) { sel = i; selv = v; selp = pdf; }
        }
    }
    if (sel == ~0u) return 0.0;
    return selv * (wsum / selp) * pt_shadow(p, sel, seed) * pt_crowd(crowd);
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
    const bool fast4 = kx <= 4u;
    // Single-pass selection: the kx brightest lights stay in DlTop4+DlTop4Val (registers, avoiding a second light_term)
    // or DlTop (>4); every evicted light streams directly into a weighted reservoir for the remaining lights.
    DlScan c = dl_scan_init();
    DlTop4 top4 = dl_top4_init();
    DlTop4Val top4v = dl_top4_val_init();
    DlTop top = dl_top_init();
    float w_rest = 0.0, wsel = 0.0;
    uint sel = 0u;
    float3 sel_v = 0.0;
    bool have_sel_v = false;
    uint4 cached_ids = 0;
    for (uint k = 0; k < n; ++k) {
        if ((k & 3u) == 0u) cached_ids = grid.Load4((base + 1u + k) * 4u);
        const uint i = (k & 3u) == 0u ? cached_ids.x : (k & 3u) == 1u ? cached_ids.y : (k & 3u) == 2u ? cached_ids.z : cached_ids.w;
        PtLight l = pt_lights[i];
        LightTerm t;
        if (light_term(s, lv, l.pos_range, l.color_intensity, t)) {
            const float w = max(lum(t.value), 1e-5);
            dl_scan_add(c, i, t.value);
            if (kx > 0u) {
                uint ei; float ew;
                if (fast4) {
                    float3 ev;
                    if (dl_top4_insert_evict_val(top4, top4v, kx, i, w, t.value, ei, ew, ev)) {
                        w_rest += ew;
                        if (rnd(seed) * w_rest < ew) { sel = ei; wsel = ew; sel_v = ev; have_sel_v = true; }
                    }
                } else {
                    if (dl_top_insert_evict(top, kx, i, w, ei, ew)) {
                        w_rest += ew;
                        if (rnd(seed) * w_rest < ew) { sel = ei; wsel = ew; have_sel_v = (ei == i); if (have_sel_v) sel_v = t.value; }
                    }
                }
            } else {
                w_rest += w;
                if (rnd(seed) * w_rest < w) { sel = i; wsel = w; sel_v = t.value; have_sel_v = true; }
            }
        }
    }
    const uint dbgv = (uint)gi_ref.w;
    if (dbgv == 8u) return float3(n / 16.0, 0.0, 0.0);
    if (dbgv == 9u) return c.wsum.xxx;
    if (c.n == 0) { if (atmosphere.x > 0.0) current_reservoir[px] = 0.0; return 0.0; }
    float3 direct = 0.0;
    uint shown = 0u;
    LightTerm t;
    const uint nx = min(kx, c.n);
    if (c.n > nx && w_rest > 0.0) {
        if (!have_sel_v) {
            PtLight ls = pt_lights[sel];
            if (light_term(s, lv, ls.pos_range, ls.color_intensity, t)) { sel_v = t.value; have_sel_v = true; }
        }
        if (have_sel_v) {
            if (nx == 0u && dbgv == 10u) return sel_v * (w_rest / wsel);
            direct = sel_v * (w_rest / wsel) * pt_shadow_u(ray_origin, sel, r2_frac(px, 4u));
            shown = sel;
        }
    }
    const bool exact = rt_exact_lights();
    if (fast4) {
        // Clustered top-4 exact lights (from CSRestirDiFast): lights closer than 0.35 of their range share one shadow ray;
        // uses register-cached top4v (no second light_term) and skips dim lights below 3e-4 or 0.4% of accumulated direct.
        // rt_exact_lights: one shadow ray per light, no skips (as trace_dynamic_lighting).
        float4 lw = exact ? top4.w : select(top4.w > 3e-4, top4.w, 0.0);
        float4 qx = 0.0, qy = 0.0, qz = 0.0, qr = 1.0;
        [unroll] for (uint j0 = 0; j0 < 4u; ++j0) {
            if (j0 >= nx) { lw[j0] = 0.0; continue; }
            if (lw[j0] > 0.0) {
                const float4 pr0 = pt_lights[dl_top4_idx(top4, j0)].pos_range;
                qx[j0] = pr0.x; qy[j0] = pr0.y; qz[j0] = pr0.z;
                qr[j0] = pr0.w > 0.0 ? pr0.w : lv.scene_range;
            }
        }
        uint4 grp = uint4(0u, 1u, 2u, 3u);
        uint4 gsize = uint4(1u, 1u, 1u, 1u);
        [unroll] for (uint jg = 1; jg < 4u; ++jg) {
            [unroll] for (uint ig = 0; ig < jg; ++ig) {
                const float3 dq = float3(qx[jg] - qx[ig], qy[jg] - qy[ig], qz[jg] - qz[ig]);
                const float rm = 0.35 * min(qr[jg], qr[ig]);
                if (!exact && grp[jg] == jg && grp[ig] == ig && gsize[ig] < 4u && lw[jg] > 0.0 && lw[ig] > 0.0 && dot(dq, dq) < rm * rm) {
                    grp[jg] = ig; gsize[ig] += 1u;
                }
            }
        }
        const float u_pick = frac((float)(hash(px.x * 1973u + px.y * 9277u + 0x68E31DA4u) >> 8) * (1.0 / 16777216.0) +
                                  (float)((uint)screen.w & 0xFFFFu) * 0.5497004779);
        [loop] for (uint j = 0; j < nx; ++j) {
            if (lw[j] <= 0.0 || grp[j] != j) continue;
            const float4 mw = select(grp == j.xxxx, lw, 0.0);
            const float wsum = mw.x + mw.y + mw.z + mw.w;
            const float4 gmask = select(grp == j.xxxx, 1.0, 0.0);
            const float3 gsum = float3(dot(top4v.vr, gmask), dot(top4v.vg, gmask), dot(top4v.vb, gmask));
            if (!exact && j > 0u && wsum < lum(direct) * 0.004) { direct += gsum * 0.5; continue; }
            const float target = frac(u_pick + 0.754878 * (float)j) * wsum;
            const uint pick = exact ? j : target < mw.x ? 0u : target < mw.x + mw.y ? 1u : target < mw.x + mw.y + mw.z ? 2u : (mw.w > 0.0 ? 3u : (mw.z > 0.0 ? 2u : (mw.y > 0.0 ? 1u : 0u)));
            direct += gsum * pt_shadow_l(ray_origin, pt_lights[dl_top4_idx(top4, pick)], r2_frac(px, 3u + 8u * j));
        }
    } else {
        // the brightest lights, each with its own soft shadow ray (loop, not unrolled 16x RayQuery!)
        [loop] for (uint j = 0; j < nx; ++j) {
            const uint li = top.idx[j];
            PtLight lt = pt_lights[li];
            if (light_term(s, lv, lt.pos_range, lt.color_intensity, t)) {
                const float ltl = lum(t.value);
                if (!exact && ltl <= 3e-4) continue;
                if (!exact && j > 0u && ltl < lum(direct) * 0.004) { direct += t.value * 0.5; continue; }
                direct += t.value * pt_shadow_l(ray_origin, lt, r2_frac(px, 3u + 8u * j));
            }
        }
    }
    if (nx > 0u) shown = fast4 ? top4.idx.x : top.idx[0];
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
                                q.CommittedObjectToWorld3x4(), d, hit_p, with_lights, pt_on() || second_bounce, albedo, hit_n, emitted);
    // emissive surfaces fade with distance like a bounded area light (the bounce radius is the range)
    emitted *= saturate(1.0 - q.CommittedRayT() / tmax);
    if (pt_on()) {
        // path tracing: the transport beyond this hit comes from the world cache (multi-bounce, not limited to the screen):
        // the radiance of the game-lit surfaces around it; for reflections also the light of the lamps / emitters it sees
        const float3 off_p = hit_p + hit_n * max(up_dir.w * 0.02, 0.01);
        if (with_lights) {
            float3 hit_e, hit_g;
            if (pt_hit(off_p, hit_n, false, hit_e, hit_g)) radiance += albedo * hit_g * pt1.z;
            else hit_e = 0.0;
            radiance += albedo * (pt_light_at(off_p, hit_n, seed) + hit_e) * pt3.y;
        } else {
            float3 hit_g;
            if (pt_hit_gi(off_p, hit_n, hit_g)) radiance += albedo * hit_g * pt1.z;
        }
    }
    [branch] if (second_bounce) {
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
                                 false, false, second_albedo, second_normal, second_emitted);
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
    const bool fast4 = kx <= 4u;
    // Single-pass eviction-stream selection with register-cached top4 values (see trace_dynamic_lighting_pt)
    DlScan c = dl_scan_init();
    DlTop4 top4 = dl_top4_init();
    DlTop4Val top4v = dl_top4_val_init();
    DlTop top = dl_top_init();
    float w_rest = 0.0, wsel = 0.0;
    uint sel = 0u;
    float3 sel_v = 0.0;
    bool have_sel_v = false;
    for (uint i = 0; i < light_count; ++i) {
        const float4 pr = light_data[i * 3];
        const float4 dk = light_data[i * 3 + 1];
        const float4 ci = light_data[i * 3 + 2];
        if (dk.w > 0.5) continue;
        LightTerm t;
        if (light_term(s, lv, pr, ci, t)) {
            const float w = max(lum(t.value), 1e-5);
            dl_scan_add(c, i, t.value);
            if (kx > 0u) {
                uint ei; float ew;
                if (fast4) {
                    float3 ev;
                    if (dl_top4_insert_evict_val(top4, top4v, kx, i, w, t.value, ei, ew, ev)) {
                        w_rest += ew;
                        if (rnd(seed) * w_rest < ew) { sel = ei; wsel = ew; sel_v = ev; have_sel_v = true; }
                    }
                } else {
                    if (dl_top_insert_evict(top, kx, i, w, ei, ew)) {
                        w_rest += ew;
                        if (rnd(seed) * w_rest < ew) { sel = ei; wsel = ew; have_sel_v = (ei == i); if (have_sel_v) sel_v = t.value; }
                    }
                }
            } else {
                w_rest += w;
                if (rnd(seed) * w_rest < w) { sel = i; wsel = w; sel_v = t.value; have_sel_v = true; }
            }
        }
    }
    RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x];
    if (c.n == 0) { if (atmosphere.x > 0.0) current_reservoir[px] = 0.0; return 0.0; }
    float3 direct = 0.0;
    uint shown = 0u;
    LightTerm t;
    const uint nx = min(kx, c.n);
    if (c.n > nx && w_rest > 0.0) {
        if (have_sel_v) {
            const float3 delta = light_data[sel * 3].xyz - s.p;
            const float d2 = max(dot(delta, delta), 1e-8);
            const float inv_d = rsqrt(d2);
            direct = sel_v * (w_rest / wsel) * trace_visibility(ray_origin, delta * inv_d, shadow_reach(sel, d2 * inv_d), 0xFF);
            shown = sel;
        } else if (light_term(s, lv, light_data[sel * 3], light_data[sel * 3 + 2], t)) {
            direct = t.value * (w_rest / wsel) * trace_visibility(ray_origin, t.dir, shadow_reach(sel, t.distance), 0xFF);
            shown = sel;
        }
    }
    const bool exact = rt_exact_lights();
    if (fast4) {
        // Clustered top-4 exact lights with register-cached LightTerm values and dim-light early-outs. With rt_exact_lights
        // (High / Ultra) every light keeps its own deterministic shadow ray: no cluster sharing, no dropped or half-visible lights.
        float4 lw = exact ? top4.w : select(top4.w > 3e-4, top4.w, 0.0);
        float4 qx = 0.0, qy = 0.0, qz = 0.0, qr = 1.0;
        [unroll] for (uint j0 = 0; j0 < 4u; ++j0) {
            if (j0 >= nx) { lw[j0] = 0.0; continue; }
            if (lw[j0] > 0.0) {
                const float4 pr0 = light_data[dl_top4_idx(top4, j0) * 3];
                qx[j0] = pr0.x; qy[j0] = pr0.y; qz[j0] = pr0.z;
                qr[j0] = pr0.w > 0.0 ? pr0.w : lv.scene_range;
            }
        }
        uint4 grp = uint4(0u, 1u, 2u, 3u);
        uint4 gsize = uint4(1u, 1u, 1u, 1u);
        [unroll] for (uint jg = 1; jg < 4u; ++jg) {
            [unroll] for (uint ig = 0; ig < jg; ++ig) {
                const float3 dq = float3(qx[jg] - qx[ig], qy[jg] - qy[ig], qz[jg] - qz[ig]);
                const float rm = 0.35 * min(qr[jg], qr[ig]);
                if (!exact && grp[jg] == jg && grp[ig] == ig && gsize[ig] < 4u && lw[jg] > 0.0 && lw[ig] > 0.0 && dot(dq, dq) < rm * rm) {
                    grp[jg] = ig; gsize[ig] += 1u;
                }
            }
        }
        const float u_pick = frac((float)(hash(px.x * 1973u + px.y * 9277u + 0x68E31DA4u) >> 8) * (1.0 / 16777216.0) +
                                  (float)((uint)screen.w & 0xFFFFu) * 0.5497004779);
        [loop] for (uint j = 0; j < nx; ++j) {
            if (lw[j] <= 0.0 || grp[j] != j) continue;
            const float4 mw = select(grp == j.xxxx, lw, 0.0);
            const float wsum = mw.x + mw.y + mw.z + mw.w;
            const float4 gmask = select(grp == j.xxxx, 1.0, 0.0);
            const float3 gsum = float3(dot(top4v.vr, gmask), dot(top4v.vg, gmask), dot(top4v.vb, gmask));
            if (!exact && j > 0u && wsum < lum(direct) * 0.004) { direct += gsum * 0.5; continue; }
            const float target = frac(u_pick + 0.754878 * (float)j) * wsum;
            // a group of one (always with exact) picks its own light
            const uint pick = exact ? j : target < mw.x ? 0u : target < mw.x + mw.y ? 1u : target < mw.x + mw.y + mw.z ? 2u : (mw.w > 0.0 ? 3u : (mw.z > 0.0 ? 2u : (mw.y > 0.0 ? 1u : 0u)));
            const uint li = dl_top4_idx(top4, pick);
            const float3 delta = light_data[li * 3].xyz - s.p;
            const float d2 = max(dot(delta, delta), 1e-8);
            const float inv_d = rsqrt(d2);
            direct += gsum * trace_visibility(ray_origin, delta * inv_d, shadow_reach(li, d2 * inv_d), 0xFF);
        }
    } else {
        // the brightest lights, each with its own shadow ray (loop, not unrolled 16x RayQuery!)
        [loop] for (uint j = 0; j < nx; ++j) {
            const uint li = top.idx[j];
            if (light_term(s, lv, light_data[li * 3], light_data[li * 3 + 2], t)) {
                const float ltl = lum(t.value);
                if (!exact && ltl <= 3e-4) continue;
                if (!exact && j > 0u && ltl < lum(direct) * 0.004) { direct += t.value * 0.5; continue; }
                direct += t.value * trace_visibility(ray_origin, t.dir, shadow_reach(li, t.distance), 0xFF);
            }
        }
    }
    if (nx > 0u) shown = fast4 ? top4.idx.x : top.idx[0];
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
#ifdef GDL_TRACE_SPLIT
    // Lean shadow + AO + zn pass used when ReSTIR DI owns dynamic lighting, CSTraceGi owns diffuse GI, CSTraceRefl owns
    // reflections, and neither DLSS-RR guides nor legacy atmosphere scatter are active: drops all dead RayQueries & DlTop arrays.
    int2 px = int2(id.xy) + int2(window.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    Surface s = surface_trace(px);
    RWTexture2D<float4> out_sa = ResourceDescriptorHeap[u0.x];
    RWTexture2D<uint> out_zn = ResourceDescriptorHeap[u1.z];
    if (!s.valid) {
        out_sa[px] = float4(1, 1, 0, 0); out_zn[px] = 0u;
        return;
    }
    uint ngi = (uint)counts.y;
    const bool is_refl = rt_refl_level() == 0u && (s.material == 7u || s.material == 8u) && quality.z >= 3.0 && ngi > 0u;
    out_zn[px] = pack_zn(s.p.z, oct_encode(s.n), is_refl);
#else
    // the dispatch covers the whole target when the Ray Reconstruction guides are written, else the 3D window
    int2 px = int2(id.xy) + (u3.z != 0 ? int2(0, 0) : int2(window.xy));
    if (px.x >= (int)rtsize.x || px.y >= (int)rtsize.y) return;
    bool inwin = px.x >= (int)window.x && px.y >= (int)window.y && px.x < (int)window.z && px.y < (int)window.w;
    Surface s = surface_trace(px);
    if (u3.z != 0) {
        RWTexture2D<float4> g_n = ResourceDescriptorHeap[u3.x];
        RWTexture2D<float4> g_s = ResourceDescriptorHeap[u3.y];
        float3 nw = float3(dot(v2w0.xyz, s.n), dot(v2w1.xyz, s.n), dot(v2w2.xyz, s.n));
        g_n[px] = (inwin && s.valid) ? float4(normalize(nw), s.roughness) : float4(0, 0, 0, 1);
        Texture2D<float4> al = ResourceDescriptorHeap[srv0.z];
        float3 alb = (inwin && s.valid) ? al.Load(int3(px, 0)).rgb : float3(0, 0, 0);
        float3 specular_f0 = s.material == 8u ? (0.018).xxx :
                             lerp((0.04).xxx, alb, s.metallic);
        g_s[px] = (inwin && s.valid) ? float4(specular_f0, 0) : float4(0, 0, 0, 0);
    }
    if (!inwin) return;
    RWTexture2D<float4> out_sa = ResourceDescriptorHeap[u0.x];
    RWTexture2D<float4> out_gi = ResourceDescriptorHeap[u0.y];
    RWTexture2D<uint> out_zn = ResourceDescriptorHeap[u1.z];
    if (!s.valid) {
        out_sa[px] = float4(1, 1, 0, 0); out_zn[px] = 0u;
        if ((pass_pad3 & 1u) == 0u) { RWTexture2D<float4> invalid_dl = ResourceDescriptorHeap[u5.x]; invalid_dl[px] = 0.0; }
        if (atmosphere.x > 0.0) { RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x]; current_reservoir[px] = 0.0; }
        return;
    }
    uint ngi = (uint)counts.y;
    const bool is_refl = rt_refl_level() == 0u && (s.material == 7u || s.material == 8u) && quality.z >= 3.0 && ngi > 0u;
    out_zn[px] = pack_zn(s.p.z, oct_encode(s.n), is_refl);
#endif
    uint seed = hash(px.x * 1973u + px.y * 9277u + (uint)screen.w * 26699u);
    float n0 = ign(float2(px), screen.w);
    // ray origin: pushed off the surface along the normal, by a share of the distance (depth precision) and of the scene scale
    float off = max(s.p.z * radii.w, up_dir.w * 0.01);
    float3 o = s.p + s.n * off;
    float3 world_up = up_dir.xyz;
    // Keep broad ambient occlusion off decks and slopes. Directional visibility
    // below still traces the caster silhouette on these surfaces.
    bool floor_surface = abs(dot(s.n, world_up)) > 0.55;

    // shadow: the game's directional light within a small cone. The light-mapped world bakes its static shadows, so it only
    // takes shadows from the other objects (mask 2); everything else is shadowed by all geometry.
    float vis = 1.0;
    float3 sh_tint = float3(1.0, 1.0, 1.0);
    bool lit = s.cls == 2;
    const bool enh_ao_sh = rt_enhanced_ao_sh();
    const bool unleashed = rt_unleashed();
    if (counts.z > 0.5 &&
        ((!lit && (s.cls == 1 || s.cls == 3)) ||
         (lit && s.direct > 0.0 && dot(s.n, light_dir.xyz) > -0.2))) {
        float3 t, b; basis(light_dir.xyz, t, b);
        const float cone = unleashed ? light_dir.w * 1.65 : light_dir.w;
        float a = 2.0 * PI * n0, rr = sqrt(rnd(seed)) * cone;
        float sa_l, ca_l; sincos(a, sa_l, ca_l);
        float3 d = normalize(light_dir.xyz + (t * ca_l + b * sa_l) * rr);
        float3 shadow_normal = dot(s.n, d) >= 0.0 ? s.n : -s.n;
        float3 shadow_origin = s.p + shadow_normal * min(off, up_dir.w * 0.03);
        float self_skip = s.cls == 1 ? 0.0 : (enh_ao_sh ? up_dir.w * 0.14 : up_dir.w * 0.6);
        if (enh_ao_sh && s.cls != 1) shadow_origin = s.p + shadow_normal * max(off * 1.4, up_dir.w * 0.09);
        float3 so = shadow_origin + d * self_skip;
        const float reach = radii.z - self_skip;
        if (lit) {
            vis = trace_visibility_hard(so, d, reach, 0x02u);
            if (vis > 0.0) vis = trace_visibility_hard(so, d, up_dir.w * 3.0, 0x01u);
            if (vis > 0.0 && rt_rgb_trans() && pt4.z > 0.5) {
                vis *= trace_trans_rgb_only(so, d, reach, sh_tint);
            }
            if (enh_ao_sh) {
                const float ndl_s = smoothstep(-0.08, 0.22, dot(s.n, light_dir.xyz));
                vis = lerp(1.0, vis, ndl_s);
            }
        } else {
            const float near_t = min(up_dir.w * 4.0, reach);
            const float hit_t = trace_visibility_hard_t(so, d, reach, 0x02);
            if (hit_t < near_t) {
                vis = 0.0;
            } else if (hit_t < reach) {
                if (trace_visibility_hard(so, d, near_t, 0x02) == 0.0) {
                    vis = 0.0;
                } else {
#ifdef GDL_RELIGHT
                    const float far_occlusion = min((rl_on() ? rl1.z : 0.48) / max(strength.w, 1e-3), 1.0);
#else
                    const float far_occlusion = min(0.48 / max(strength.w, 1e-3), 1.0);
#endif
                    vis = 1.0 - far_occlusion;
                }
            }
            if (vis > 0.0 && rt_rgb_trans() && pt4.z > 0.5) {
                float3 t_tint = 1.0;
                const float tv = trace_trans_rgb_only(so, d, reach, t_tint);
                vis *= tv;
                sh_tint *= t_tint;
            }
        }
    }
    if (rt_rgb_trans() && u9.x != 0u) {
        RWTexture2D<float4> out_tint = ResourceDescriptorHeap[u9.x];
        out_tint[px] = float4(saturate(sh_tint), 1.0);
    }
    // ambient occlusion: cosine-weighted rays, linear falloff over the radius.
    // Enhanced floor RTAO restores architectural grounding AO on floors/decks using an elevation-biased hemisphere
    // so flat floors never self-occlude while pillars, wall bases, archways, crates and corpses anchor cleanly to the stone.
    float ao = 1.0;
    uint nao = (floor_surface && !enh_ao_sh) ? 0u : (uint)counts.x;
    float3 nt, nb;
    bool has_basis = false;
    if (nao > 0) {
        basis(s.n, nt, nb); has_basis = true;
        float acc = 0.0;
        const float inv_nao = 1.0 / (float)nao;
        const float ao_r = floor_surface ? radii.x * 1.15 : radii.x;
        const float inv_ao_r = 1.0 / ao_r;
        const float3 ao_o = floor_surface ? (s.p + s.n * max(off, up_dir.w * 0.032)) : o;
        const float u1_cap = floor_surface ? 0.78 : 1.0;
        for (uint k = 0; k < nao; ++k) {
            float u1 = frac(n0 + (k + 0.5) * inv_nao) * u1_cap, u2 = rnd(seed);
            float3 d = cosine_dir_basis(nt, nb, s.n, u1, u2);
            float h = trace_distance(ao_o, d, ao_r);
            acc += saturate(h * inv_ao_r);
        }
        ao = acc * inv_nao;
        if (floor_surface) ao = lerp(1.0, ao, 0.72);
    }
    out_sa[px] = float4(vis, ao, 0, 1);
#ifndef GDL_TRACE_SPLIT
    RWTexture2D<float4> out_dl = ResourceDescriptorHeap[u5.x];
    RWTexture2D<float4> out_ge = ResourceDescriptorHeap[u5.y];
    // one-bounce diffuse: irradiance (cosine-weighted estimator: mean of the incoming radiance). Interleaved: only the
    // pixel of each 2x2 block selected by this frame's phase traces (with more rays); the temporal pass gathers the
    // block's samples for the others. Reflective surfaces (water, chrome) trace their reflection on every pixel.
    // raw bounce alpha: 0 = no sample here, 1 = diffuse sample, 2 = reflection sample
    float3 gi = float3(0, 0, 0), ge = float3(0, 0, 0);
    float gi_kind = 0.0;
    const bool phase_px = all(uint2(px & 1) == phase_offset());
    bool traced = emit.w < 0.5 || phase_px;
    if (is_refl) {
        float3 incident = normalize(s.p);
        float3 reflection = reflect(incident, s.n);
        float3 t, b;
        basis(reflection, t, b);
        for (uint k = 0; k < min(ngi, 2u); ++k) {
            float a = 2.0 * PI * rnd(seed);
            float r = sqrt(rnd(seed)) * s.roughness * 0.18;
            float sr, cr; sincos(a, sr, cr);
            float3 d = normalize(reflection + (t * cr + b * sr) * r);
            float3 e;
            gi += trace_radiance(o, d, radii.y, false, seed, e, true);
            gi += e * emit.z;          // a glowing surface seen in the reflection
        }
        gi /= min(ngi, 2u);
        gi_kind = 2.0;
    }
    else if (counts.w > 0.5 && ngi > 0 && traced && (pass_pad3 & 6u) == 0u) {     // bit 1: ReSTIR GI; bit 2: CSTraceGi half-res pass
        if (!has_basis) { basis(s.n, nt, nb); has_basis = true; }
        const float azimuth = frac(rnd(seed) + n0 * 0.618);
        const float inv_ngi = 1.0 / (float)ngi;
        for (uint k = 0; k < ngi; ++k) {
            float u1 = (k + rnd(seed)) * inv_ngi;
            float u2 = frac(azimuth + float(k) * 0.618034);
            float3 d = cosine_dir_basis(nt, nb, s.n, u1, u2);
            // Alternate the paths receiving the extra bounce across frames and pixels.
            bool second = quality.y > 1.5 && ((k + uint(screen.w) + uint(px.x) + uint(px.y)) & 1u) == 0u;
            float3 e;
            gi += trace_radiance(o, d, radii.y, second, seed, e, false);
            ge += e;
        }
        gi *= inv_ngi;
        // mean radiance of the emissive surfaces x PI = their irradiance, in the units of the dynamic lights
        ge *= PI * emit.z * inv_ngi;
        gi_kind = 1.0;
    }
    // Skip writing out_gi / out_ge on non-phase, non-reflective pixels in interleaved mode (CSTemporal checks phase_px / zn.w > 1.5),
    // and skip writing out_ge on reflective pixels (gi_kind == 2.0 never produces emissive-surface irradiance): saves ~100 MB/frame of 4K UAV writes.
    const bool deferred_gi = (pass_pad3 & 4u) != 0u && traced && gi_kind == 0.0;
    const bool skip_empty_gi = emit.w > 0.5 && !phase_px && gi_kind == 0.0;
    if (!deferred_gi && !skip_empty_gi) {
        out_gi[px] = float4(gi, gi_kind);
        if (gi_kind != 2.0) {
            if (gi_ref.w > 11.5 && gi_ref.w < 13.5) ge = 0.0;      // measurement views 12 / 13: the sampled lights only, no emissive-surface light
            out_ge[px] = float4(ge, gi_kind == 1.0 ? 1.0 : 0.0);
        }
    }
    // When ReSTIR DI owns dynamic lighting (pass_pad3 bit 0), CSRestirDi queries the world cache and writes out_dl
    // directly so CSTrace, CSTraceGi, and CSRestirDi touch disjoint UAVs and overlap with zero barrier between them.
    if ((pass_pad3 & 1u) == 0u) {
        float3 dl = 0.0;
        if (quality.x > 0.5) dl = pt_on() ? trace_dynamic_lighting_pt(s, o, px, seed) : trace_dynamic_lighting(s, o, px, seed);
        else if (atmosphere.x > 0.0) { RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x]; current_reservoir[px] = 0.0; }
        if (pt_on()) {
            // light that arrives indirectly (bounced, off-screen emitters, several bounces): the world cache
            // (debug views 6 / 7: the direct sampled lights only / the cache only)
            float3 cache_light;
            const uint dbg_view = (uint)gi_ref.w;
            if (dbg_view == 7u) dl = 0.0;
            if (dbg_view != 6u && dbg_view != 12u && dbg_view != 13u && pt_query_light(s.p, s.n, phase_px, seed, cache_light)) dl += cache_light * pt2.z;
        }
        out_dl[px] = float4(dl, 1.0);
    } else if (atmosphere.x > 0.0) {
        RWTexture2D<float4> current_reservoir = ResourceDescriptorHeap[u4.x]; current_reservoir[px] = 0.0;
    }
#endif
}

// Standalone reflection pass paired with CSTraceSplit: early-outs in one material-ID load on ~99% non-reflective pixels,
// allowing CSTraceSplit to keep minimal VGPRs and overlap concurrently with CSTraceGi and CSRestirDi.
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTraceRefl(uint3 id : SV_DispatchThreadID) {
    const int2 px = int2(id.xy) + int2(window.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    Texture2D<float4> mat = ResourceDescriptorHeap[u4.w];
    const float4 m = mat.Load(int3(px, 0));
    const uint mid = (uint)round(m.x * 255.0);
    if (mid != 7u && mid != 8u) return;
    const Surface s = surface_trace(px);
    if (!s.valid) return;
    const uint ngi = (uint)counts.y;
    if (ngi == 0u) return;
    uint seed = hash(px.x * 1973u + px.y * 9277u + (uint)screen.w * 26699u + 0x9E3779B9u);
    const float off = max(s.p.z * radii.w, up_dir.w * 0.01);
    const float3 o = s.p + s.n * off;
    const float3 incident = normalize(s.p);
    const float3 reflection = reflect(incident, s.n);
    float3 t, b;
    basis(reflection, t, b);
    float3 gi = 0.0;
    const uint nrefl = min(ngi, 2u);
    for (uint k = 0; k < nrefl; ++k) {
        const float a = 2.0 * PI * rnd(seed);
        const float r = sqrt(rnd(seed)) * s.roughness * 0.18;
        float sr, cr; sincos(a, sr, cr);
        const float3 d = normalize(reflection + (t * cr + b * sr) * r);
        float3 e;
        gi += trace_radiance(o, d, radii.y, false, seed, e, true);
        gi += e * emit.z;
    }
    gi /= (float)nrefl;
    RWTexture2D<float4> out_gi = ResourceDescriptorHeap[u0.y];
    out_gi[px] = float4(gi, 2.0);
}

// Half-resolution interleaved GI bounce pass: every thread in the warp maps to an active 2x2 phase pixel (32/32 warp
// occupancy instead of 8/32 inside CSTrace). Writes out_gi / out_ge for traced non-reflective pixels only.
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTraceGi(uint3 id : SV_DispatchThreadID) {
    const int2 base = (int2(window.xy) & ~1) + int2(phase_offset());
    const int2 px = base + int2(id.xy) * 2;
    if (px.x < (int)window.x || px.y < (int)window.y || px.x >= (int)window.z || px.y >= (int)window.w) return;
    const bool check_refl = rt_refl_level() == 0u && quality.z >= 3.0;
    const Surface s = surface_gi(px, check_refl);
    if (!s.valid) return;
    if (check_refl && (s.material == 7u || s.material == 8u)) return;   // reflective pixels traced in CSTrace
    const uint ngi = (uint)counts.y;
    if (ngi == 0u) return;
    uint seed = hash(px.x * 1973u + px.y * 9277u + (uint)screen.w * 26699u + 0x517CC1B7u);
    const float n0 = ign(float2(px), screen.w);
    const float off = max(s.p.z * radii.w, up_dir.w * 0.01);
    const float3 o = s.p + s.n * off;
    float3 gi = float3(0, 0, 0), ge = float3(0, 0, 0);
    float3 nt, nb; basis(s.n, nt, nb);
    const float azimuth = frac(rnd(seed) + n0 * 0.618);
    const float inv_ngi = 1.0 / (float)ngi;
    for (uint k = 0; k < ngi; ++k) {
        const float u1 = (k + rnd(seed)) * inv_ngi;
        const float u2 = frac(azimuth + float(k) * 0.618034);
        const float3 d = cosine_dir_basis(nt, nb, s.n, u1, u2);
#ifdef GDL_TRACE_GI_PT
        // Path tracing always uses 1 ray + world radiance cache (quality.y == 1): strip the second-bounce RayQuery.
        float3 e;
        gi += trace_radiance(o, d, radii.y, false, seed, e, false);
#else
        const bool second = quality.y > 1.5 && ((k + uint(screen.w) + uint(px.x) + uint(px.y)) & 1u) == 0u;
        float3 e;
        gi += trace_radiance(o, d, radii.y, second, seed, e, false);
#endif
        ge += e;
    }
    gi *= inv_ngi;
    ge *= PI * emit.z * inv_ngi;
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
groupshared uint tm_any;
groupshared float2 tm_sa[100];      // 10x10 raw_sa.xy tile for 3x3 clamp
groupshared float3 tm_dl[100];      // 10x10 raw_dl.rgb tile for 3x3 variance clip
groupshared float3 tm_gi[49];       // 7x7 phase-pixel raw_gi.rgb tile for interleaved bounce gather
groupshared float3 tm_ge[49];       // 7x7 phase-pixel raw_ge.rgb tile
groupshared float4 tm_zn[49];       // 7x7 phase-pixel decoded normal (xyz) + z (w < 0: invalid)

[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTemporal(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    const int2 win_min = int2(window.xy), win_max = int2(window.zw);
    const int2 grp_origin = win_min + int2(gid.xy) * 8;
    const int2 px = grp_origin + int2(gtid.xy);
    const bool inside = px.x < win_max.x && px.y < win_max.y;
    Texture2D<uint> zn = ResourceDescriptorHeap[pass_src_gi];
    const uint tid = gtid.y * 8u + gtid.x;
    // Early-out before loading any 10x10 / 7x7 LDS tiles when the entire 8x8 group has no valid surface (sky/HUD).
    float4 cur_zn = 0.0;
    if (inside) cur_zn = unpack_zn(zn.Load(int3(px, 0)));
    if (tid == 0u) tm_any = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (WaveActiveAnyTrue(inside && cur_zn.w >= 0.5) && WaveIsFirstLane()) tm_any = 1u;
    GroupMemoryBarrierWithGroupSync();
    if (tm_any == 0u) return;
    Texture2D<float4> raw_sa = ResourceDescriptorHeap[pass_step];
    Texture2D<float4> raw_gi = ResourceDescriptorHeap[pass_src];
    Texture2D<uint> h_sa = ResourceDescriptorHeap[u0.z];
    Texture2D<float4> h_gi = ResourceDescriptorHeap[u0.w];
    Texture2D<uint> zn_prev = ResourceDescriptorHeap[u1.w];
    Texture2D<float2> mvt = ResourceDescriptorHeap[srv0.w];
    RWTexture2D<uint> o_sa = ResourceDescriptorHeap[u1.x];
    RWTexture2D<float4> o_gi = ResourceDescriptorHeap[u1.y];
    Texture2D<float4> raw_dl = ResourceDescriptorHeap[pass_dst];
    Texture2D<float4> raw_ge = ResourceDescriptorHeap[pass_flags];
    Texture2D<float4> h_dl = ResourceDescriptorHeap[u5.z];
    RWTexture2D<float4> o_dl = ResourceDescriptorHeap[u5.w];
    Texture2D<float4> h_ge = ResourceDescriptorHeap[u7.x];
    RWTexture2D<float4> o_ge = ResourceDescriptorHeap[u7.y];
    RWTexture2D<float4> o_em = ResourceDescriptorHeap[u7.z];
    const bool gi_on = counts.w > 0.5, dl_on = quality.x > 0.5;
    // conservative bounce rest frame: no pixel has a new diffuse bounce sample (the raw target still holds an older frame's),
    // so the bounce keeps its reprojected history; reflective pixels still trace theirs every frame
    const bool gi_rest = rt_gi_rest();
    const bool gather_gi = emit.w > 0.5 && gi_on && !gi_rest;
    for (uint e = tid; e < 100u; e += 64u) {
        const int2 q = clamp(grp_origin + int2(int(e % 10u) - 1, int(e / 10u) - 1), win_min, win_max - 1);
        tm_sa[e] = raw_sa.Load(int3(q, 0)).xy;
        if (dl_on) tm_dl[e] = fin3(raw_dl.Load(int3(q, 0)).rgb);
    }
    const int2 ph = int2(phase_offset());
    const int2 grp_even = grp_origin & ~1;
    if (gather_gi && tid < 49u) {
        const int2 q = grp_even - 2 + ph + int2(int(tid % 7u), int(tid / 7u)) * 2;
        float3 g_rgb = 0.0, e_rgb = 0.0;
        float4 z_val = float4(0.0, 0.0, 0.0, -1.0);
        if (all(q >= win_min) && all(q < win_max)) {
            const float4 zq = unpack_zn(zn.Load(int3(q, 0)));
            if (zq.w >= 0.5 && zq.w < 1.5) {
                const float4 sq = raw_gi.Load(int3(q, 0));
                if (abs(sq.w - 1.0) <= 0.25) {
                    g_rgb = fin3(sq.rgb);
                    e_rgb = fin3(raw_ge.Load(int3(q, 0)).rgb);
                    z_val = float4(oct_decode(zq.yz), zq.x);
                }
            }
        }
        tm_gi[tid] = g_rgb;
        tm_ge[tid] = e_rgb;
        tm_zn[tid] = z_val;
    }
    GroupMemoryBarrierWithGroupSync();
    if (!inside || cur_zn.w < 0.5) return;
    const uint c_idx = (gtid.y + 1u) * 10u + (gtid.x + 1u);
    float2 sa = tm_sa[c_idx];
    float3 n = oct_decode(cur_zn.yz);
    // ---- this frame's bounce and emissive-surface light at px
    // idle channels (RTGI off, non-phase non-reflective pixels in interleaved mode) skip their reads
    const bool is_refl = cur_zn.w > 1.5;
    const bool is_phase = all((px & 1) == ph);
    const bool read_own_gi = gi_on && (is_refl || (!gi_rest && (!gather_gi || is_phase)));
    float4 own = read_own_gi ? raw_gi.Load(int3(px, 0)) : float4(0, 0, 0, 0);
    bool has_gi = own.w > 0.5;
    float3 gi = fin3(own.rgb), ge = (read_own_gi && has_gi && !is_refl && own.w < 1.5) ? fin3(raw_ge.Load(int3(px, 0)).rgb) : float3(0, 0, 0);
    if (!has_gi && gather_gi) {
        const int2 base = (px & ~1) + ph;
        const int2 blk = ((px & ~1) - grp_even) >> 1;
        const float inv_z = 1.0 / max(cur_zn.x, 1e-3);
        float3 sg = 0.0, se = 0.0;
        float sw = 0.0;
        [unroll] for (int by = -1; by <= 1; ++by)
            [unroll] for (int bx = -1; bx <= 1; ++bx) {
                const int idx = (blk.y + 1 + by) * 7 + (blk.x + 1 + bx);
                const float4 zq = tm_zn[idx];
                if (zq.w < 0.0) continue;
                const float dz = abs(zq.w - cur_zn.x) * inv_z;
                if (dz > 0.15) continue;
                float wn = saturate(dot(zq.xyz, n));
                if (wn <= 0.25) continue;
                wn *= wn; wn *= wn; wn *= wn;                         // ^8
                const float2 dd = float2(base + int2(bx, by) * 2 - px);
                const float w = exp2(-(dz * 40.0 + dot(dd, dd) * 0.22) * 1.44269504) * wn;
                sg += tm_gi[idx] * w; se += tm_ge[idx] * w; sw += w;
            }
        if (sw > 1e-4) { gi = sg / sw; ge = se / sw; has_gi = true; }
    }
    float3 dl = dl_on ? tm_dl[c_idx] : float3(0, 0, 0);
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
        const float inv_z = 1.0 / max(cur_zn.x, 1e-3);
        [unroll] for (int k = 0; k < 4; ++k) {
            const float w = bw[k];
            if (w < 1e-4) continue;
            int2 q = b + offs[k];
            if (any(q < win_min) || any(q >= win_max)) continue;
            float4 pz = unpack_zn(zn_prev.Load(int3(q, 0)));
            if (pz.w < 0.5) continue;
            float dz = abs(pz.x - cur_zn.x) * inv_z;
            if (dz > temporal.z) continue;
            float nd = dot(oct_decode(pz.yz), n);
            if (nd < 0.8) continue;
            acc_sa += unpack_sa(h_sa.Load(int3(q, 0))) * w;
            if (dl_on) acc_dl += fin4(h_dl.Load(int3(q, 0))) * w;
            if (gi_on) {
                float4 hg = fin4(h_gi.Load(int3(q, 0)));
                if (hg.w > 0.0) { acc_gi += hg * w; acc_ge += fin4(h_ge.Load(int3(q, 0))) * w; wsum_gi += w; }
            }   // a history without any bounce sample yet is skipped
            wsum += w;
        }
    }
    float3 dl_in = dl;
    float4 out_dl, out_ge;
    if (wsum > 0.05) {
        const float inv_wsum = 1.0 / wsum;
        acc_sa *= inv_wsum; acc_dl *= inv_wsum;
        float len_shadow = min(acc_sa.z + 1.0, temporal.x);
        float len_ao = min(acc_sa.w + 1.0, temporal.x);
        // shadows of moving objects: the history may not move further than the 3x3 neighbourhood of the new samples allows
        float2 mn = sa, mx = sa;
        [unroll] for (int y = -1; y <= 1; ++y)
            [unroll] for (int x = -1; x <= 1; ++x) {
                float2 v = tm_sa[(int(gtid.y) + 1 + y) * 10 + (int(gtid.x) + 1 + x)];
                mn = min(mn, v); mx = max(mx, v);
            }
        float2 hs = clamp(acc_sa.xy, mn - 0.15, mx + 0.15);
        float2 rsa = float2(lerp(hs.x, sa.x, 1.0 / len_shadow),
                            lerp(hs.y, sa.y, 1.0 / len_ao));
        o_sa[px] = pack_sa(rsa.x, rsa.y, len_shadow, len_ao);
        if (dl_on) {
            float len_dl = min(acc_dl.w + 1.0, emit.y);
            // variance clipping window of the emitted light (dynamic part: full rate, so the 3x3 neighbourhood is fresh)
            float3 m1 = 0.0, m2 = 0.0;
            [unroll] for (int y = -1; y <= 1; ++y)
                [unroll] for (int x = -1; x <= 1; ++x) {
                    float3 v = tm_dl[(int(gtid.y) + 1 + y) * 10 + (int(gtid.x) + 1 + x)];
                    m1 += v; m2 += v * v;
                }
            m1 *= (1.0 / 9.0); m2 *= (1.0 / 9.0);
            float3 sigma = sqrt(max(m2 - m1 * m1, 0.0));
            float3 dl_lo = m1 - 2.5 * sigma - 0.02, dl_hi = m1 + 2.5 * sigma + 0.02;
            float3 hdl = clamp(acc_dl.rgb, dl_lo, dl_hi);
            out_dl = float4(lerp(hdl, dl_in, 1.0 / len_dl), len_dl);
        } else {
            out_dl = float4(0.0, 0.0, 0.0, 1.0);
        }
    } else {
        o_sa[px] = pack_sa(sa.x, sa.y, 1.0, 1.0);
        out_dl = float4(dl_in, 1);
    }
    // the emissive-surface light shares the bounce's sampling and history length (16 frames at most: lava moves)
    if (gi_on) {
        if (wsum_gi > 0.05) {
            const float inv_wgi = 1.0 / wsum_gi;
            acc_gi *= inv_wgi; acc_ge *= inv_wgi;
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
        o_ge[px] = out_ge;
    } else {
        out_ge = 0.0;
    }
    if (dl_on) o_dl[px] = out_dl;
    // both emitted parts are filtered together (one channel in the a-trous passes)
    if (dl_on || gi_on) o_em[px] = float4(out_dl.rgb + out_ge.rgb, out_dl.w);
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
#if AT_STEP >= 4
#define AT_NO_DL 1              // step 4 never filters emitted light: drop at_b and pack into 16 B/texel (16 KB LDS -> 2x occupancy)
#else
#define AT_NO_DL 0
#endif
#define AT_T (AT_G + 4 * AT_STEP)
// Packed LDS tile:
//   at_n: 10-10-10 unorm normal in bits 0..29, bit 30 = valid surface, bit 31 = bounce sample present (g.w > 0); 0 = invalid
//   at_a: half-precision z | sa.x, sa.y | g.r, g.g | g.b (and d.r | d.g when !AT_NO_DL)
//   at_b: d.b (only when !AT_NO_DL; step 4 drops at_b -> 16 B/texel = 16 KB LDS -> 2x occupancy)
groupshared uint at_n[AT_T * AT_T];
groupshared uint at_tile_flags;           // tile-uniform variation bits: 1 = shadow < 1, 2 = ao < 1, 4 = dl != 0
#if AT_NO_DL
groupshared uint3 at_a[AT_T * AT_T];     // z, shadow | ao, bounce r | bounce g, b
#else
groupshared uint4 at_a[AT_T * AT_T];     // z, shadow | ao, bounce r | bounce g, b | emitted r, g
groupshared uint at_b[AT_T * AT_T];      // emitted b
#endif
uint pack_at_n(float3 n, bool gi_valid) {
    const uint3 q = (uint3)round(saturate(n * 0.5 + 0.5) * 1023.0);
    return q.x | (q.y << 10) | (q.z << 20) | 0x40000000u | (gi_valid ? 0x80000000u : 0u);
}
float3 unpack_at_n(uint u) {
    return float3(u & 1023u, (u >> 10) & 1023u, (u >> 20) & 1023u) * (2.0 / 1023.0) - 1.0;
}
[RootSignature(RS)]
[numthreads(AT_G, AT_G, 1)]
void CSAtrous(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    // shadow/ao, bounce and emitted light in one pass: SRV reads (L1 texture cache), UAV writes
    Texture2D<uint> src = ResourceDescriptorHeap[pass_src];
    RWTexture2D<uint> dst = ResourceDescriptorHeap[pass_dst];
    Texture2D<float4> src_gi = ResourceDescriptorHeap[pass_src_gi];
    RWTexture2D<float4> dst_gi = ResourceDescriptorHeap[pass_dst_gi];
#if !AT_NO_DL
    Texture2D<float4> src_dl = ResourceDescriptorHeap[pass_src_dl];
    RWTexture2D<float4> dst_dl = ResourceDescriptorHeap[pass_dst_dl];
#endif
    Texture2D<uint> zn = ResourceDescriptorHeap[pass_pad0];
    const bool filter_direct = (pass_flags & 1u) != 0u;
#if AT_NO_DL
    const bool filter_dl = false;
#else
    const bool filter_dl = (pass_flags & 2u) != 0u;
#endif
    const bool filter_gi = (pass_flags & 4u) != 0u;
    const int step = AT_STEP;      // pass_step of the root constants names the same step
    const int apron = 2 * step, tw = AT_T;
    const int2 px = int2(window.xy) + int2(gid.xy) * AT_G + int2(gtid.xy);
    const bool inside = px.x < (int)window.z && px.y < (int)window.w;
    // Centre first. When the whole output tile has no surface the apron and the 20 taps are skipped.
    // The unused top-left corner holds the tile vote. No apron store can race a late vote reader.
    float4 z0 = 0.0;
    if (inside) z0 = unpack_zn(zn.Load(int3(px, 0)));
    if (gtid.x == 0 && gtid.y == 0) { at_n[0] = 0u; at_tile_flags = 0u; }
    GroupMemoryBarrierWithGroupSync();
    if (WaveActiveAnyTrue(inside && z0.w >= 0.5) && WaveIsFirstLane()) InterlockedOr(at_n[0], 1u);
    GroupMemoryBarrierWithGroupSync();
    if (at_n[0] == 0u) return;
    // Interior 16x16 loaded directly by each thread (reuses z0 and keeps c/cg/cd/n0 in registers: zero redundant post-barrier reads)
    float4 c = 0.0, cg = 0.0, cd = 0.0;
    bool gi_valid_c = false;
    float3 n0 = float3(0, 0, 1);
    uint pn_c = 0u;
    float z_c = -1.0;
    uint tflags = 0u;
    if (inside && z0.w >= 0.5) {
        n0 = oct_decode(z0.yz);
        z_c = z0.x;
        if (filter_direct) {
            const uint raw_sa = src.Load(int3(px, 0));
            c = unpack_sa(raw_sa);
            if ((raw_sa & 2047u) < 2047u) tflags |= 1u;
            if (((raw_sa >> 11) & 2047u) < 2047u) tflags |= 2u;
        }
        if (filter_gi) {
            cg = src_gi.Load(int3(px, 0));
#if AT_STEP == 1
            gi_valid_c = cg.w > 0.0;
#else
            gi_valid_c = (cg.r + cg.g + cg.b) > 0.0;
#endif
        }
#if !AT_NO_DL
        if (filter_dl) {
            cd = src_dl.Load(int3(px, 0));
            if (any(cd.rgb != 0.0)) tflags |= 4u;
        }
#endif
        pn_c = pack_at_n(n0, gi_valid_c);
    }
    const int centre = (int(gtid.y) + apron) * tw + int(gtid.x) + apron;
    at_n[centre] = pn_c;
#if AT_NO_DL
    at_a[centre] = uint3(pack_h2(z_c, c.x), pack_h2(c.y, cg.x), pack_h2(cg.y, cg.z));
#else
    at_a[centre] = uint4(pack_h2(z_c, c.x), pack_h2(c.y, cg.x), pack_h2(cg.y, cg.z), pack_h2(cd.x, cd.y));
    if (filter_dl) at_b[centre] = f32tof16(cd.z);
#endif
    // No tap reaches two steps on both axes. Skip the four step x step corners
    // before loading any textures (140 / 304 / 704 apron texels for steps 1 / 2 / 4).
    const int2 origin = int2(window.xy) + int2(gid.xy) * AT_G - apron;
    const uint top_n = (uint)(apron * tw);
    const uint side_w = (uint)(2 * apron);
    const uint border_n = (uint)(tw * tw - AT_G * AT_G);
    for (uint b = gtid.y * AT_G + gtid.x; b < border_n; b += AT_G * AT_G) {
        uint bx, by;
        if (b < top_n) {
            bx = b % (uint)tw; by = b / (uint)tw;
        } else if (b < 2u * top_n) {
            const uint b2 = b - top_n;
            bx = b2 % (uint)tw; by = (uint)(apron + AT_G) + b2 / (uint)tw;
        } else {
            const uint b3 = b - 2u * top_n;
            const uint sx = b3 % side_w;
            bx = sx < (uint)apron ? sx : sx + AT_G;
            by = (uint)apron + b3 / side_w;
        }
        if ((bx < AT_STEP || bx >= AT_T - AT_STEP) && (by < AT_STEP || by >= AT_T - AT_STEP)) continue;
        const uint e = by * (uint)tw + bx;
        const int2 q = origin + int2(bx, by);
        uint pn = 0u;
        float z = -1.0;
        float2 sa = 0.0;
        float4 g = 0.0;
#if !AT_NO_DL
        float3 d = 0.0;
#endif
        if (all(q >= int2(window.xy)) && all(q < int2(window.zw))) {
            const float4 zq = unpack_zn(zn.Load(int3(q, 0)));
            if (zq.w >= 0.5) {
                const float3 n = oct_decode(zq.yz); z = zq.x;
                if (filter_direct) {
                    const uint raw_sa = src.Load(int3(q, 0));
                    sa = unpack_sa(raw_sa).xy;
                    if ((raw_sa & 2047u) < 2047u) tflags |= 1u;
                    if (((raw_sa >> 11) & 2047u) < 2047u) tflags |= 2u;
                }
                bool gv = false;
                if (filter_gi) {
                    g = src_gi.Load(int3(q, 0));
#if AT_STEP == 1
                    gv = g.w > 0.0;
#else
                    gv = (g.r + g.g + g.b) > 0.0;
#endif
                }
#if !AT_NO_DL
                if (filter_dl) {
                    d = src_dl.Load(int3(q, 0)).rgb;
                    if (any(d != 0.0)) tflags |= 4u;
                }
#endif
                pn = pack_at_n(n, gv);
            }
        }
        at_n[e] = pn;
#if AT_NO_DL
        at_a[e] = uint3(pack_h2(z, sa.x), pack_h2(sa.y, g.x), pack_h2(g.y, g.z));
#else
        at_a[e] = uint4(pack_h2(z, sa.x), pack_h2(sa.y, g.x), pack_h2(g.y, g.z), pack_h2(d.x, d.y));
        if (filter_dl) at_b[e] = f32tof16(d.z);
#endif
    }
    const uint wf = WaveActiveBitOr(tflags);
    if (wf != 0u && WaveIsFirstLane()) InterlockedOr(at_tile_flags, wf);
    GroupMemoryBarrierWithGroupSync();
    if (!inside || z0.w < 0.5) return;      // no surface (or outside the window): the target keeps its contents
    const uint tf = at_tile_flags;
    const bool do_sh = filter_direct && ((tf & 1u) != 0u);
    const bool do_ao = filter_direct && ((tf & 2u) != 0u);
#if AT_NO_DL
    const bool do_dl = false;
#else
    const bool do_dl = filter_dl && ((tf & 4u) != 0u);
#endif
    static const float16_t k[3] = {float16_t(3.0 / 8.0), float16_t(1.0 / 4.0), float16_t(1.0 / 16.0)};
    // Centre tap (0, 0): wz = 1, wn = 1, value edge-stops = 1 (weight = k[0]*k[0] = 9/64)
    const float16_t w0 = k[0] * k[0];
    const float16_t cx_h = float16_t(c.x), cy_h = float16_t(c.y);
    float16_t sum_shadow = do_sh ? cx_h * w0 : float16_t(0.0);
    float16_t sum_ao = do_ao ? cy_h * w0 : float16_t(0.0);
    float16_t shadow_wsum = do_sh ? w0 : float16_t(0.0);
    float16_t ao_wsum = do_ao ? w0 : float16_t(0.0);
    float16_t3 sum_gi = (filter_gi && gi_valid_c) ? float16_t3(cg.rgb) * w0 : float16_t3(0.0, 0.0, 0.0);
    float16_t wsum_gi = (filter_gi && gi_valid_c) ? w0 : float16_t(0.0);
#if !AT_NO_DL
    float16_t3 sum_dl = do_dl ? float16_t3(cd.rgb) * w0 : float16_t3(0.0, 0.0, 0.0);
    float16_t wsum_dl = do_dl ? w0 : float16_t(0.0);
#endif
    if (do_sh || do_ao || filter_gi || do_dl) {
        static const float kNegLog2E = -1.44269504;
        const float16_t shadow_history = float16_t(max(c.z, 1.0) * (0.5 * kNegLog2E));
        const float16_t ao_history = float16_t(max(c.w, 1.0) * (0.5 * kNegLog2E));
        const float zs = kNegLog2E / (z0.x * 0.02 * step + 1e-3);      // depth kept in FP32
        const float16_t3 n0_h = float16_t3(n0);
#if !AT_NO_DL
        const float l0 = lum(cd.rgb);
        const float dl_sharp = (0.25 * kNegLog2E) / (0.35 * l0 + 0.04) * sqrt(max(cd.w, 1.0));
#endif
        [unroll] for (int y = -2; y <= 2; ++y)
            [unroll] for (int x = -2; x <= 2; ++x) {
                // Centre tap already accumulated; the 4 corners have B3 weight 1/256 (0.39%) and are skipped (20 taps vs 25)
                if ((x == 0 && y == 0) || (abs(x) == 2 && abs(y) == 2)) continue;
                const int e = centre + (y * tw + x) * step;
                const uint pn = at_n[e];
                if (pn == 0u) continue;                                // no surface, or outside the window (skips at_a load)
                float16_t wn = dot(float16_t3(unpack_at_n(pn)), n0_h);
                if (wn <= float16_t(0.72)) continue;                   // 0.72^32 = 2.7e-5: skips at_a load + all exp2() on normal edges
                wn *= wn; wn *= wn; wn *= wn; wn *= wn; wn *= wn;     // ^32
#if AT_NO_DL
                const uint3 pa = at_a[e];
#else
                const uint4 pa = at_a[e];
#endif
                const float zq = f16tof32(pa.x);
                const float16_t wz = exp2(float16_t(max(abs(zq - z0.x) * zs, -20.0)));
                const float16_t wg = k[abs(x)] * k[abs(y)] * wz * wn;
                if (wg < float16_t(1e-4)) continue;                    // skips exp2() + unpacks on depth edges
                if (do_sh) {
                    const float16_t vx = float16_t(f16tof32(pa.x >> 16));
                    const float16_t shadow_w = wg * exp2(max(abs(vx - cx_h) * shadow_history, float16_t(-20.0)));
                    sum_shadow += vx * shadow_w; shadow_wsum += shadow_w;
                }
                if (do_ao) {
                    const float16_t vy = float16_t(f16tof32(pa.y));
                    const float16_t ao_w = wg * exp2(max(abs(vy - cy_h) * ao_history, float16_t(-20.0)));
                    sum_ao += vy * ao_w; ao_wsum += ao_w;
                }
                // bounce: low frequency, geometry edges only
                if (filter_gi && (pn & 0x80000000u) != 0u) {
                    const float16_t3 g_rgb = float16_t3(f16tof32(pa.y >> 16), f16tof32(pa.z), f16tof32(pa.z >> 16));
                    sum_gi += g_rgb * wg; wsum_gi += wg;
                }
#if !AT_NO_DL
                if (do_dl) {
                    const float3 ev = float3(unpack_h2(pa.w), f16tof32(at_b[e]));
                    const float16_t wl = wg * exp2(float16_t(max(abs(lum(ev) - l0) * dl_sharp, -20.0)));
                    sum_dl += float16_t3(ev) * wl; wsum_dl += wl;
                }
#endif
            }
    }
    if (filter_direct) dst[px] = pack_sa(do_sh ? (float(sum_shadow) / max(float(shadow_wsum), 1e-5)) : 1.0,
                                         do_ao ? (float(sum_ao) / max(float(ao_wsum), 1e-5)) : 1.0, c.z, c.w);
    if (filter_gi) {
        // kFiltGiA/B use R11G11B10_FLOAT: 0.0 encodes "no bounce sample yet", valid samples clamp >= 1e-4 (below PSComposite's 1e-3 lum floor).
        const float3 og = float(wsum_gi) > 1e-5 ? max(float3(sum_gi) / float(wsum_gi), 1e-4) : (gi_valid_c ? max(cg.rgb, 1e-4) : float3(0.0, 0.0, 0.0));
        dst_gi[px] = float4(og, 1.0);
    }
#if !AT_NO_DL
    if (filter_dl) dst_dl[px] = do_dl ? (float(wsum_dl) > 1e-5 ? float4(float3(sum_dl) / float(wsum_dl), cd.w) : cd) : float4(0.0, 0.0, 0.0, cd.w);
#endif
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
    const bool path = pt_on();
    uint n = min((uint)quality.x, kMaxCands), base = 0u;
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    if (path) { base = pt_grid_cell(px, s.p.z) * 17u; n = min(min(grid.Load(base * 4u), (uint)pt1.x), kMaxCands); }
    if (n == 0u) return 0.0;
    const float3 v = normalize(-s.p);
    const float ndotv = max(dot(s.n, v), 1e-3);
    const float rough = clamp(rl3.y > 0.0 ? rl3.y : s.roughness, 0.08, 1.0);
    const float3 f0 = lerp((0.04).xxx, s.albedo, s.metallic);
    const float3 f_grazing = max((1.0 - rough).xxx, f0) - f0;
    const float scene_range = max(up_dir.w, 1.0) * 12.0;
    float3 spec = 0.0, unshadowed = 0.0;
    uint4 cached_ids = 0;
    for (uint k = 0; k < n; ++k) {
        float4 pr, ci;
        float radius;
        if (path) {
            if ((k & 3u) == 0u) cached_ids = grid.Load4((base + 1u + k) * 4u);
            const uint li = (k & 3u) == 0u ? cached_ids.x : (k & 3u) == 1u ? cached_ids.y : (k & 3u) == 2u ? cached_ids.z : cached_ids.w;
            PtLight l = pt_lights[li]; pr = l.pos_range; ci = l.color_intensity; radius = l.radius.x;
        }
        else {
            if (light_data[k * 3 + 1].w > 0.5) continue;
            pr = light_data[k * 3]; ci = light_data[k * 3 + 2]; radius = pr.w * 0.08;
        }
        if (ci.w <= 0.0) continue;
        const float3 delta = pr.xyz - s.p;
        const float nd = dot(s.n, delta);
        if (nd <= 0.0) continue;
        const float range = pr.w > 0.0 ? pr.w : scene_range;
        const float d2 = dot(delta, delta);
        if (d2 <= 1e-6 || d2 >= range * range) continue;
        const float inv_dist = rsqrt(d2);
        const float distance = d2 * inv_dist;
        const float3 ldir = delta * inv_dist;
        const float ndotl = nd * inv_dist;
        float falloff = saturate(1.0 - distance / range);
        falloff *= falloff;
        const float3 incoming = ci.rgb * (ci.w * falloff) * ndotl;
        unshadowed += incoming;
        const float wide = saturate(rough + rl2.w * radius * inv_dist * (s.material == 24u ? 0.22 : 1.0));   // a pool mirrors the flame, not its glow
        const float3 h = normalize(v + ldir);
        const float ndoth = max(dot(s.n, h), 0.0), vdoth = max(dot(v, h), 0.0);
        // Fresnel with a grazing limit that falls with the roughness: the plain Schlick term gave every rough wall seen at a
        // grazing angle a broad white sheen (battle-h2: +9 mean luminance from stone at roughness 0.93)
        const float3 fr = f0 + f_grazing * pow5_1m(vdoth);
        const float3 ms_comp = 1.0 + f0 * (0.45 * wide * wide * s.metallic);
        const float d = ggx_distribution(ndoth, wide);       // the widened distribution is normalised itself: the energy is kept
        const float k_r = max(wide + 1.0, 0.02);
        const float kk = k_r * k_r * 0.125;
        const float one_m_k = 1.0 - kk;
        const float g_vis = (PI * 0.25) / (max(ndotv * one_m_k + kk, 1e-5) * max(ndotl * one_m_k + kk, 1e-5));
        spec += incoming * fr * ms_comp * min(d * g_vis, rl2.z);
    }
    if (s.material == 24u) spec *= 0.45 * saturate(1.25 - 1.7 * rough);      // spilt blood keeps its colour under a lamp, and dried it has no shine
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
    float2 sa;
    if (u3.z != 0u) {
        Texture2D<float4> fsa_raw = ResourceDescriptorHeap[u2.x];
        sa = fsa_raw.Load(int3(px, 0)).xy;
    } else {
        Texture2D<uint> fsa = ResourceDescriptorHeap[u2.x];
        sa = unpack_sa(fsa.Load(int3(px, 0))).xy;
    }
    Texture2D<float4> fgi = ResourceDescriptorHeap[u2.y];
    const bool need_gi = counts.w > 0.5 || (rt_refl_level() == 0u && (s.material == 7u || s.material == 8u) && quality.z >= 3.0) || (uint)gi_ref.w == 3u;
    float3 gi = need_gi ? fgi.Load(int3(px, 0)).rgb : float3(0, 0, 0);
    float vis = sa.x, ao = sa.y;
    const bool unleashed = rt_unleashed();
    float3 sh_tint = float3(1.0, 1.0, 1.0);
    if (rt_rgb_trans() && u9.z != 0u) {
        Texture2D<float4> ftint = ResourceDescriptorHeap[u9.z];
        sh_tint = ftint.Load(int3(px, 0)).rgb;
    }
    // colour bleeding: the hue of the bounced light, and a bounded change of its level against the reference
    float gl = lum(gi);
    float3 raw_tint = gi / max(gl, 1e-3);
    float tint_saturation = unleashed ? 1.48 : (quality.w > 0.5 ? 1.15 : 1.0);
    float3 tint = clamp(lerp((1.0).xxx, raw_tint, tint_saturation), unleashed ? 0.42 : 0.6, unleashed ? 2.15 : 1.5);
    float level = clamp(sqrt(gl / max(gi_ref.x, 1e-3)), unleashed ? min(gi_ref.y, 0.52) : gi_ref.y, unleashed ? 1.45 : gi_ref.z);
    float3 bounce = counts.w > 0.5 ? lerp(float3(1, 1, 1), tint * level, unleashed ? min(strength.z * 1.18, 0.96) : strength.z) : float3(1, 1, 1);
    // conservative bounce: under the enhanced moods the bounce's lower bound (0.56) took the ambient of whole rooms down by
    // 7 to 14 of 255 levels against bounce off; conservative keeps its shading and colour but darkens by 10 % at most
    if (rt_gi_soft_floor()) bounce = max(bounce, 0.9);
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
        float3 new_sh = min(s.direct * (s.cw > 0.0 ? skin_visibility(vis, s.cw) : vis.xxx) * sh_tint + amb, 1.0);   // character skin: softer terminator
#else
        float3 new_sh = min(s.direct * vis * sh_tint + amb, 1.0);
#endif
        f = new_sh / max(old_sh, 1e-3);
    } else if (s.cls == 1) {
        // light-mapped world: its static light, shadows and bounce are baked. Contact occlusion, the shadows of the
        // other objects (characters, props) and a weaker bounce tint are added.
        float3 sh = lerp((1.0).xxx, vis * sh_tint, strength.w);
#ifdef GDL_RELIGHT
        // lighting mood: the compressed baked light leaves the bounce a larger share of the fill (rl2.x; 0.5 in arcade)
        const float bw = unleashed ? max(rl2.x, 0.90) : (rl_on() ? rl2.x : 0.5);
        f = sh * lerp(1.0, ao, strength.y) * lerp(float3(1, 1, 1), bounce, bw);
        // lightfix: traced shadows and occlusion keep at least rl3.w of the compressed baked light (its floor is the lowest
        // level a room may show; without this a shadowed, occluded corner fell to a tenth of it: pitch black with path tracing)
        if (rl_on()) f = max(f, rl3.w);
#else
        f = sh * lerp(1.0, ao, strength.y) * lerp(float3(1, 1, 1), bounce, unleashed ? 0.85 : 0.5);
#endif
    } else {
        // pre-lit (vertex-shaded) objects; their own low-poly mesh shadows them like the lit class (see there): soft floor
#ifdef GDL_RELIGHT
        vis = rl_on() ? lerp(rl1.w, 1.0, vis) : lerp(0.45, 1.0, vis);
#else
        vis = lerp(0.45, 1.0, vis);
#endif
#ifdef GDL_CHAR_COMPOSITE
        float3 sh = lerp((1.0).xxx, (s.cw > 0.0 ? skin_visibility(vis, s.cw) : vis.xxx) * sh_tint, strength.w);      // character skin
#else
        float3 sh = lerp((1.0).xxx, vis * sh_tint, strength.w);
#endif
        f = sh * lerp(1.0, ao, strength.x) * bounce;
#ifdef GDL_RELIGHT
        if (rl_props()) f = max(f, rl3.w);      // drawn at the level of its place now: the same floor as the world round it
#endif
    }
    f = lerp(float3(1, 1, 1), f, s.vis);            // fogged surfaces keep their fog colour
    float3 reflected = 0.0;
    const uint rlvl = rt_refl_level();
    if (rlvl > 0u) {
        // Full-scene ray-traced glossy reflections (dedicated GGX VNDF specular buffer): works on ALL smooth/wet/metallic surfaces
        // (puddles, damp stone, marble, ice, blood pools, gold, armor, weapons) completely decoupled from diffuse GI.
        const float r_cut = rlvl >= 2u ? 0.64 : 0.46;
        const bool eligible = (s.roughness <= r_cut || s.metallic >= 0.35 || s.material == 7u || s.material == 8u) &&
                              s.material != 4u && s.material != 6u && s.emission < 0.75;
        if (eligible && u8.w != 0u) {
            Texture2D<float4> frefl = ResourceDescriptorHeap[u8.w];
            const float4 rf = frefl.Load(int3(px, 0));
            if (rf.a > 0.0 && (rf.r + rf.g + rf.b) > 0.0) {
                const float3 v = normalize(-s.p);
                const float ndotv = saturate(dot(s.n, v));
                const float rough = clamp(s.roughness, 0.04, 1.0);
                const float3 f0 = s.material == 8u ? (0.024).xxx : lerp((0.04).xxx, s.albedo, s.metallic);
                const float3 f_max = max((1.0 - rough).xxx, f0);
                float3 fresnel = f0 + (f_max - f0) * pow5_1m(ndotv);
                // spilt blood and other liquid (material 24, gore_gpu_shaders.h): a puddle while it is fresh, dull once it has dried
                const float spilt = s.material == 24u ? saturate((0.46 - rough) * 3.0) : 0.0;
                const bool puddle_like = s.cls == 1 && s.metallic < 0.15 && rough <= 0.14 && s.material != 24u;
                if (puddle_like) fresnel = max(fresnel, float3(0.26, 0.26, 0.26));
                fresnel = max(fresnel, (spilt * (s.cls == 1 ? 0.05 : 0.07)).xxx);      // dark from above, a mirror at a low angle
                const float smooth_k = saturate(1.0 - rough);
                const float rough_fade = (1.0 - smoothstep(r_cut * 0.45, r_cut, rough)) * (smooth_k * smooth_k);
                float refl_scale = lerp(0.45, 0.96, smooth_k) * max(puddle_like ? 1.0 : lerp(rough_fade * 1.15, 1.0, spilt), s.metallic * 0.90);
#ifdef GDL_CHAR_COMPOSITE
                if (s.cw > 0.0 && s.material == 7u) refl_scale *= s.cw * 0.72;
#endif
                const float3 weight = saturate(fresnel * refl_scale) * s.vis * (1.0 - saturate(s.emission));
                reflected = rf.rgb * weight;
                f *= saturate(1.0 - weight * (puddle_like ? 0.68 : lerp(0.42, 0.68, spilt)));
            }
        }
    } else if ((s.material == 7u || s.material == 8u) && quality.z >= 3.0) {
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
#ifndef GDL_COMPOSITE_FAST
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
                    float fd = saturate(dot(to_light, -ray)); float fd2 = fd * fd;
                    float forward = 0.55 + 0.45 * (fd2 * fd2);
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
#endif
    // emitted light (dynamic lights + emissive surfaces): added on the base texel, a soft knee keeps bright spots from
    // clipping to white; fog and the surface's own emission (it is the light) take it back
    float3 emitted = 0.0;
    if (quality.x > 0.5 || counts.w > 0.5) {
        Texture2D<float4> fdl = ResourceDescriptorHeap[u6.x];
        float3 e = fdl.Load(int3(px, 0)).rgb;
        if (u6.w != 0u) { Texture2D<float4> raw_emissive = ResourceDescriptorHeap[u6.z]; e += raw_emissive.Load(int3(px, 0)).rgb; }
        e = max(e, 0.0);
#ifdef GDL_RELIGHT
        // dark world (rl3.z > 0): the wide, low tail of the traced light (bounce of bounce, the far skirt of every source: the same
        // grey in every corner of every room, measured 21 of 255 at the 5th percentile of castle-a3) is taken down below the
        // level rl3.z; the pools round the sources keep theirs. Hue kept. This is what lets a dark room be dark with path tracing on.
        if (rl_on() && rl3.z > 0.0) { const float el = lum(e); e *= el * el / (el * el + rl3.z * rl3.z); }
#endif
        if (max(e.r, max(e.g, e.b)) > 1e-5) {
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
                // the level the surface is drawn at. A pre-lit prop under the mood has the light of its place, not its full texture:
                // the darker it stands, the nearer its share of the traced light comes to that of the world round it
                const bool prelit = s.cls == 3 && rl_props();
                const float own = s.cls == 2 || prelit ? min(s.direct + s.amb, 1.0) : 1.0;
                const float3 cur = saturate(s.albedo * own * f);
                emitted *= (prelit ? lerp(1.0, 0.55, smoothstep(0.10, 0.70, own)) : 0.55) * (1.0 - cur) * (1.0 - cur);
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
    }
#ifndef GDL_COMPOSITE_FAST
    uint dbg = (uint)gi_ref.w;
    if (dbg == 12u || dbg == 13u) {
        // 12: the estimator's filtered direct-light irradiance; 13: the brute-force reference (both encoded, no albedo / gain)
        float3 r = 0.0;
        if (dbg == 12u) { Texture2D<float4> fdl12 = ResourceDescriptorHeap[u6.x]; r = fdl12.Load(int3(px, 0)).rgb; }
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
#endif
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
    // Exact conservative view-space AABB of the 8 froxel corners: eliminates the huge false over-inclusion of a
    // bounding sphere on elongated deep froxels, keeping n_total exact and preventing false grid truncation.
    float3 bmin = pos_at(p0, z0);
    float3 bmax = bmin;
    [unroll] for (uint k = 1; k < 8; ++k) {
        const float3 corner = pos_at(float2((k & 1) ? p1.x : p0.x, (k & 2) ? p1.y : p0.y), (k & 4) ? z1 : z0);
        bmin = min(bmin, corner);
        bmax = max(bmax, corner);
    }
    const uint count = (uint)pt1.w;
    const float scene_range = max(up_dir.w, 1.0) * 12.0;
    float score[16];
    uint index[16];
    uint n = 0;
    uint n_total = 0;
    for (uint i = 0; i < count; ++i) {
        PtLight l = pt_lights[i];
        if (l.color_intensity.w <= 0.0) continue;
        const float range = l.pos_range.w > 0.0 ? l.pos_range.w : scene_range;
        const float3 closest = clamp(l.pos_range.xyz, bmin, bmax);
        const float3 delta = l.pos_range.xyz - closest;
        const float d2 = dot(delta, delta);
        if (d2 >= range * range) continue;
        const float d = sqrt(d2);
        const float f = saturate(1.0 - d / range);
        const float sc = lum(l.color_intensity.rgb) * l.color_intensity.w * f * f;
        if (sc <= 0.0) continue;
        ++n_total;
        uint pos;
        if (n < 16u) pos = n++;
        else if (sc > score[15]) pos = 15u;
        else continue;
        // Keep the candidate in registers and shift each displaced light once.
        // Strict comparison preserves the original order of equal scores.
        while (pos > 0u && sc > score[pos - 1u]) {
            score[pos] = score[pos - 1u];
            index[pos] = index[pos - 1u];
            --pos;
        }
        score[pos] = sc; index[pos] = i;
    }
    if (id.x == 0) grid.Store(pt_new_counter((uint)pt0.w & 1u) * 4u, 0u);    // the list the trace pass appends to this frame
    const uint base = id.x * 17u;
    grid.Store(base * 4u, n_total);
    for (uint j = 0; j < n; ++j) grid.Store((base + 1u + j) * 4u, index[j]);
}

// Empties the radiance cache (camera cut, new cell size, tier change): key 0 = free slot
[RootSignature(RS)]
[numthreads(64, 1, 1)]
void CSCacheClear(uint3 id : SV_DispatchThreadID) {
    if (id.x > pu0.z) return;
    RWByteAddressBuffer cache = ResourceDescriptorHeap[pu0.x];
    cache.Store(id.x * 4u, 0u);
    cache.Store(PT_KEY_BYTES + id.x * PT_CELL + 8u, 0u);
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
    if (cache.Load(slot * 4u) == 0u) return;
    const uint base = PT_KEY_BYTES + slot * PT_CELL;
    const uint4 hdr = cache.Load4(base);
    if (frame - hdr.y > 30u) return;
    const uint count = hdr.z;
    const float3 wp = asfloat(cache.Load3(base + 16u));
    const float3 wn = unpack_oct(hdr.w);
    uint seed = hash(slot * 747796405u + frame * 2891336453u + 17u);
    const float3 vn = normalize(world_to_view_dir(wn));
    const float off = max(up_dir.w * 0.02, 0.02);
    const float3 o = world_to_view(wp) + vn * off;
    const uint nrays = max((uint)pt1.y, 1u);
    const float inv_nrays = 1.0 / (float)nrays;
    const float reach = radii.y * 1.5;
    const float inv_reach = 1.0 / reach;
    const uint extra = (uint)max(pt4.y, 1.0) - 1u;
    float3 vt, vb; basis(vn, vt, vb);
    float3 acc_l = 0.0, acc_g = 0.0;
    for (uint k = 0; k < nrays; ++k) {
        // Unified multi-bounce loop (single RayQuery state machine cuts VGPRs vs separate primary/extra queries):
        // b == 0 traces the cosine hemisphere ray; b > 0 follows the surface BSDF for up to extra bounces.
        float3 ro = o;
        float3 rd = cosine_dir_basis(vt, vb, vn, (k + rnd(seed)) * inv_nrays, rnd(seed));
        float3 rn = vn, a_c = 1.0;
        float3 thr_l = 1.0, thr_g = 1.0;
        bool tail = false;
        [loop] for (uint b = 0; b <= extra; ++b) {
            RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
            RayDesc r; r.Origin = ro; r.Direction = rd; r.TMin = 0.0; r.TMax = reach;
            q.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r);
            while (q.Proceed()) {
                if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
                    alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
                    q.CommitNonOpaqueTriangleHit();
            }
            if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
                acc_g += thr_g * sky.rgb;
                tail = false;
                break;
            }
            GeoRecord g = geos[q.CommittedInstanceID() + q.CommittedGeometryIndex()];
            const float t = q.CommittedRayT();
            const float3 hit_p = ro + rd * t;
            float3 albedo, hit_n, emitted;
            const float3 radiance = shade_hit(g, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(),
                                              rd, hit_p, false, true, albedo, hit_n, emitted);
            const float3 hp = hit_p + hit_n * max(up_dir.w * 0.02, 0.01);
            const float3 direct = pt_light_at(hp, hit_n, seed);
            acc_g += thr_g * radiance;
            acc_l += thr_l * (albedo * direct * pt3.y + emitted * (PI * saturate(1.0 - t * inv_reach)));
            ro = hp; rn = hit_n; a_c = albedo;
            tail = true;
            if (b == extra || (b > 0u && lum(thr_l * a_c) < 0.02)) break;
            const float rough = saturate(g.material.y);
            const float metal = saturate(g.material.z);
            const float spec_p = saturate(metal + (1.0 - rough) * 0.5);
            const bool spec = rnd(seed) < spec_p;
            rd = spec ? ggx_dir(rn, rough, rnd(seed), rnd(seed)) : cosine_dir(rn, rnd(seed), rnd(seed));
            const float3 w = spec ? lerp(a_c, float3(1.0, 1.0, 1.0), metal) : a_c;   // BSDF weight of this vertex
            thr_l *= w * pt3.y; thr_g *= w * pt1.z;
        }
        // Only the path's final vertex queries the cache (skipping intermediate hash probes and inserts).
        if (tail) {
            float3 e_c, g_c;
            if (pt_hit(ro, rn, true, e_c, g_c)) {
                acc_l += thr_l * a_c * e_c * pt3.y;
                acc_g += thr_g * a_c * g_c * pt1.z;
            }
        }
    }
    // a non-finite sample or stored value would stay in the cell for ever (the cache is only cleared on a cut): dropped to 0
    acc_l = fin3(acc_l * inv_nrays); acc_g = fin3(acc_g * inv_nrays);
    const float3 old_l = fin3(asfloat(cache.Load3(base + 32u))), old_g = fin3(asfloat(cache.Load3(base + 48u)));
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
    cache.Store3(base + 32u, asuint(new_l));
    cache.Store3(base + 48u, asuint(new_g));
    cache.Store(base + 8u, min(count + 1u, 1023u));
}

// ================================================================ Full-scene ray-traced glossy reflections (SDR next-gen)
float3 refl_dynamic_lights(float3 hp, float3 hn, inout uint seed) {
    if (pt_on()) return pt_light_at(hp, hn, seed);
    const uint nl = min((uint)quality.x, 12u);
    const float def_range = max(up_dir.w, 1.0) * 12.0;
    float3 sum = 0.0;
    for (uint i = 0; i < nl; ++i) {
        const float4 pr = light_data[i * 3];
        const float4 dk = light_data[i * 3 + 1];
        const float4 ci = light_data[i * 3 + 2];
        if (dk.w > 0.5 || ci.w <= 0.0) continue;
        const float3 delta = pr.xyz - hp;
        const float nd = dot(hn, delta);
        if (nd <= 0.0) continue;
        const float range = pr.w > 0.0 ? pr.w : def_range;
        const float d2 = dot(delta, delta);
        if (d2 <= 1e-6 || d2 >= range * range) continue;
        const float inv_d = rsqrt(d2);
        const float f = saturate(1.0 - d2 * inv_d / range);
        sum += ci.rgb * (ci.w * f * f * (nd * inv_d));
    }
    return sum;
}

float3 trace_refl_ray(float3 o, float3 d, float tmax, inout uint seed, out float hit_t) {
    hit_t = tmax;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        // Keep open-sky reflection moody and slightly desaturated so twilight/dusk clear colors don't wash wet cobbles neon purple
        const float up_c = saturate(dot(d, normalize(up_dir.xyz)) * 0.5 + 0.5);
        const float3 sc = lerp(lum(sky.rgb).xxx, sky.rgb, 0.72);
        return lerp(sc * 0.28, sc * 0.62 + float3(0.008, 0.010, 0.014), up_c);
    }
    hit_t = q.CommittedRayT();
    GeoRecord g = geos[q.CommittedInstanceID() + q.CommittedGeometryIndex()];
    const float3 hit_p = o + d * hit_t;
    float3 albedo, hit_n, emitted;
    float3 rad = shade_hit(g, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(),
                           q.CommittedObjectToWorld3x4(), d, hit_p, false, true, albedo, hit_n, emitted) * 1.15;
    const float3 off_p = hit_p + hit_n * max(up_dir.w * 0.02, 0.01);
    float3 dyn = refl_dynamic_lights(off_p, hit_n, seed);
    if (pt_on()) {
        float3 hit_e, hit_g;
        if (pt_hit(off_p, hit_n, false, hit_e, hit_g)) {
            rad += albedo * hit_g * pt1.z;
            dyn += hit_e;
        }
    }
    const float3 dl_add = albedo * dyn * (emit.x * 0.58);
    rad += dl_add / (1.0 + lum(dl_add) * 0.85);
    rad += emitted * (emit.z * 1.05);
    const float dist_fade = 1.0 - smoothstep(tmax * 0.72, tmax, hit_t);
    const float3 sc_far = lerp(lum(sky.rgb).xxx, sky.rgb, 0.72) * 0.45;
    return lerp(sc_far, min(rad, float3(3.0, 3.0, 3.0)), dist_fade);
}

[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTraceGlossy(uint3 id : SV_DispatchThreadID) {
    const int2 px = int2(window.xy) + int2(id.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    RWTexture2D<float4> out_refl = ResourceDescriptorHeap[u8.x];
    const uint rlvl = rt_refl_level();
    if (rlvl == 0u) { out_refl[px] = float4(0, 0, 0, -1.0); return; }
    // Pre-check 4-byte material buffer before loading 4-byte depth + 8-byte G-buffer + decoding view position/normal (~85% early-out on rough surfaces).
    Texture2D<float4> mat_pre = ResourceDescriptorHeap[u4.w];
    const float4 mp = mat_pre.Load(int3(px, 0));
    const uint mp_id = (uint)round(mp.x * 255.0);
    const float r_cut = rlvl >= 2u ? 0.63 : 0.46;
    const bool mat_ok = (mp.y <= r_cut || mp.z >= 0.35 || mp_id == 7u || mp_id == 8u) &&
                        mp_id != 4u && mp_id != 6u && mp.w < 0.75;
    if (!mat_ok) { out_refl[px] = float4(0, 0, 0, -1.0); return; }
    const Surface s = surface_trace(px);
    if (!s.valid) { out_refl[px] = float4(0, 0, 0, -1.0); return; }
    const float half_rate_rough = rlvl >= 2u ? 0.34 : 0.22;
    if (u3.z == 0u && s.roughness > half_rate_rough && s.metallic < 0.35 && s.material != 7u && s.material != 8u && !all(uint2(px & 1) == phase_offset())) {
        out_refl[px] = float4(0, 0, 0, -2.0);
        return;
    }
    uint seed = hash(px.x * 2654435761u ^ px.y * 2246822519u ^ ((uint)screen.w * 3266489917u + 0x9E3779B9u));
    const float n0 = ign(float2(px), screen.w);
    const float3 v = normalize(-s.p);
    const float rough = clamp(s.roughness, 0.04, 0.75);
    const float3 h = rough < 0.06 ? s.n : ggx_vndf_dir(v, s.n, rough, frac(n0 + rnd(seed) * 0.5), rnd(seed));
    float3 refl_dir = reflect(-v, h);
    if (dot(refl_dir, s.n) <= 0.02) refl_dir = reflect(-v, s.n);
    const float3 world_up = normalize(up_dir.xyz);
    const float flat_floor = smoothstep(0.82, 0.96, abs(dot(s.n, world_up)));
    if (flat_floor > 0.0 && s.cls == 1 && rough < 0.40) {
        const float up_c = dot(refl_dir, world_up);
        const float tilt = flat_floor * (0.24 * (1.0 - smoothstep(0.08, 0.40, rough)));
        if (up_c > 0.05) refl_dir = normalize(refl_dir - world_up * (up_c * tilt));
    }
    const float off = max(s.p.z * radii.w * 1.35, up_dir.w * 0.02);
    const float3 o = s.p + s.n * off;
    const float tmax = radii.y * 1.4;
    float hit_t;
    const float3 rad = trace_refl_ray(o, refl_dir, tmax, seed, hit_t);
    out_refl[px] = float4(rad, max(hit_t, 0.01));
}

float2 refl_project_prev(float3 p) {
    const float gx = p.x / max(p.z, 1e-4) * viewp_prev.x + viewp_prev.z;
    const float gy = p.y / max(p.z, 1e-4) * viewp_prev.y + viewp_prev.w;
    return float2(gx * rtsize.x / screen.x, (screen.y - gy) * rtsize.y / screen.y) - 0.5 + jit.zw;
}

groupshared uint tr_refl_any;
groupshared float4 tr_refl_raw[100];
groupshared uint tr_refl_zn[100];

[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSTemporalRefl(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
    const int2 win_min = int2(window.xy), win_max = int2(window.zw);
    const int2 base_px = win_min + int2(gid.xy) * 8;
    const int2 px = base_px + int2(gtid.xy);
    const bool inside = px.x < win_max.x && px.y < win_max.y;
    Texture2D<float4> raw_r = ResourceDescriptorHeap[pass_src];
    Texture2D<float4> prev_r = ResourceDescriptorHeap[u8.y];
    RWTexture2D<float4> cur_r = ResourceDescriptorHeap[u8.z];
    Texture2D<uint> zn = ResourceDescriptorHeap[pass_pad0];
    Texture2D<uint> zn_prev = ResourceDescriptorHeap[u1.w];
    Texture2D<float2> mvt = ResourceDescriptorHeap[srv0.w];
    Texture2D<float4> mat = ResourceDescriptorHeap[u4.w];
    uint zraw = 0u;
    float4 zc = 0.0;
    float4 own = float4(0, 0, 0, -1.0);
    if (inside) {
        zraw = zn.Load(int3(px, 0));
        zc = unpack_zn(zraw);
        if (zc.w >= 0.5) own = fin4(raw_r.Load(int3(px, 0)));
    }
    const bool active = inside && zc.w >= 0.5 && !(own.a < -0.5 && own.a > -1.5);
    if (gi == 0u) tr_refl_any = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (WaveActiveAnyTrue(active) && WaveIsFirstLane()) tr_refl_any = 1u;
    GroupMemoryBarrierWithGroupSync();
    if (tr_refl_any == 0u) {
        if (inside) cur_r[px] = float4(0, 0, 0, 0);
        return;
    }
    // Load 10x10 tile (8x8 interior + 1px clamped border) once into LDS; reuse already-loaded own for interior
    tr_refl_raw[(gtid.y + 1) * 10 + (gtid.x + 1)] = own;
    tr_refl_zn[(gtid.y + 1) * 10 + (gtid.x + 1)] = zraw;
    if (gi < 36u) {
        uint bx, by;
        if (gi < 10u) { bx = gi; by = 0u; }
        else if (gi < 20u) { bx = gi - 10u; by = 9u; }
        else { const uint s = gi - 20u; bx = (s & 1u) != 0u ? 9u : 0u; by = 1u + (s >> 1u); }
        const int2 q = clamp(base_px + int2(bx, by) - 1, win_min, win_max - 1);
        tr_refl_raw[by * 10u + bx] = fin4(raw_r.Load(int3(q, 0)));
        tr_refl_zn[by * 10u + bx] = zn.Load(int3(q, 0));
    }
    GroupMemoryBarrierWithGroupSync();
    if (!inside) return;
    if (!active) { cur_r[px] = float4(0, 0, 0, 0); return; }
    const float3 n0 = oct_decode(zc.yz);
    const float rough = mat.Load(int3(px, 0)).g;
    const int cx = int(gtid.x) + 1, cy = int(gtid.y) + 1;
    if (own.a < -1.5) {
        float3 sg = 0.0; float st = 0.0, sw = 0.0;
        [unroll] for (int dy = -1; dy <= 1; ++dy)
            [unroll] for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) continue;
                const int idx = (cy + dy) * 10 + (cx + dx);
                const float4 rq = tr_refl_raw[idx];
                if (rq.a <= 0.0) continue;
                const float4 zq = unpack_zn(tr_refl_zn[idx]);
                if (zq.w < 0.5) continue;
                const float dz = abs(zq.x - zc.x) / max(zc.x, 1e-3);
                const float wn = saturate(dot(oct_decode(zq.yz), n0));
                if (dz > 0.08 || wn < 0.80) continue;
                const float w = exp2(-dz * 35.0) * wn * wn;
                sg += rq.rgb * w; st += rq.a * w; sw += w;
            }
        if (sw > 1e-4) own = float4(sg / sw, st / sw);
        else { cur_r[px] = float4(0, 0, 0, 0); return; }
    }
    float3 m1 = own.rgb, m2 = own.rgb * own.rgb;
    float cnt = 1.0;
    [unroll] for (int dy = -1; dy <= 1; ++dy)
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            const float4 rq = tr_refl_raw[(cy + dy) * 10 + (cx + dx)];
            if (rq.a > 0.0) { m1 += rq.rgb; m2 += rq.rgb * rq.rgb; cnt += 1.0; }
        }
    m1 /= cnt; m2 /= cnt;
    const float3 sigma = sqrt(max(m2 - m1 * m1, 0.0));
    const float clip_k = lerp(1.6, 2.6, saturate(rough * 2.0));
    const float3 lo = max(m1 - clip_k * sigma - 0.02, 0.0), hi = m1 + clip_k * sigma + 0.03;

    const float2 surf_prev = float2(px) + mvt.Load(int3(px, 0)) - jit.xy + jit.zw;
    float2 prevp = surf_prev;
    if (rough < 0.30 && own.a > 0.1) {
        const float3 p_cur = pos_at(float2(px) + 0.5, zc.x);    // zc.x is the linear view depth (view_pos takes the reverse-Z depth)
        const float3 virt_p = p_cur + normalize(p_cur) * min(own.a, zc.x * 2.5);
        const float3 vp_prev = float3(dot(c2p0.xyz, virt_p) + c2p0.w, dot(c2p1.xyz, virt_p) + c2p1.w, dot(c2p2.xyz, virt_p) + c2p2.w);
        if (vp_prev.z > screen.z) {
            const float2 virt_px = refl_project_prev(vp_prev);
            prevp = lerp(virt_px, surf_prev, smoothstep(0.08, 0.30, rough));
        }
    }
    float4 acc = 0.0; float wsum = 0.0;
    if (temporal.w > 0.5) {
        const int2 b = int2(floor(prevp));
        const float2 f = prevp - b;
        const float bw[4] = {(1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y};
        const int2 offs[4] = {int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1)};
        const float inv_z = 1.0 / max(zc.x, 1e-3);
        [unroll] for (int k = 0; k < 4; ++k) {
            if (bw[k] < 1e-4) continue;
            const int2 q = b + offs[k];
            if (any(q < win_min) || any(q >= win_max)) continue;
            const float4 pz = unpack_zn(zn_prev.Load(int3(q, 0)));
            if (pz.w < 0.5) continue;
            if (abs(pz.x - zc.x) * inv_z > 0.06) continue;
            if (dot(oct_decode(pz.yz), n0) < 0.85) continue;
            const float4 hr = fin4(prev_r.Load(int3(q, 0)));
            if (hr.a <= 0.0) continue;
            acc += hr * bw[k];
            wsum += bw[k];
        }
    }
    if (wsum > 0.05) {
        acc /= wsum;
        const float max_hist = lerp(10.0, 22.0, saturate(rough * 2.0));
        const float len = min(acc.a + 1.0, max_hist);
        const float3 clamped = clamp(acc.rgb, lo, hi);
        cur_r[px] = float4(lerp(clamped, own.rgb, 1.0 / len), len);
    } else {
        cur_r[px] = float4(own.rgb, 1.0);
    }
}

#define AR_G 16
#ifndef AR_STEP
#define AR_STEP 2
#endif
#define AR_T (AR_G + 4 * AR_STEP)
// 16x16 reflection a-trous (step 1 or 2): decoded 10-10-10 normals in ar_n (ar_n[0] unused corner = tile vote),
// packed half4(r, g, b, rough) in ar_d, FP32 depth in ar_z. Output targets kFiltReflA/B use R11G11B10_FLOAT
// (0.0 = invalid, valid pixels clamped >= 1e-4).
groupshared uint ar_n[AR_T * AR_T];
groupshared uint2 ar_d[AR_T * AR_T];
groupshared float ar_z[AR_T * AR_T];

[RootSignature(RS)]
[numthreads(AR_G, AR_G, 1)]
void CSAtrousRefl(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
    const int2 win_min = int2(window.xy), win_max = int2(window.zw);
    const int2 base_px = win_min + int2(gid.xy) * AR_G;
    const int2 px = base_px + int2(gtid.xy);
    const bool inside = px.x < win_max.x && px.y < win_max.y;
    Texture2D<float4> src = ResourceDescriptorHeap[pass_src];
    RWTexture2D<float4> dst = ResourceDescriptorHeap[pass_dst];
    Texture2D<uint> zn = ResourceDescriptorHeap[pass_pad0];
    Texture2D<float4> mat = ResourceDescriptorHeap[u4.w];
    const int step = AR_STEP;
    const int apron = 2 * step, tw = AR_T;
    float4 c = 0.0;
    float4 z0 = 0.0;
    float3 n0 = float3(0, 0, 1);
    float r0 = 1.0;
    bool c_valid = false;
    if (inside) {
        c = src.Load(int3(px, 0));
#if AR_STEP == 1
        const bool has_c = c.a > 0.0;
#else
        const bool has_c = (c.r + c.g + c.b) > 0.0;
#endif
        if (has_c) {
            z0 = unpack_zn(zn.Load(int3(px, 0)));
            if (z0.w >= 0.5) {
                n0 = oct_decode(z0.yz);
                r0 = mat.Load(int3(px, 0)).g;
                c_valid = true;
            }
        }
    }
    const bool need_filter = c_valid && !(AR_STEP > 1 && r0 < 0.11);
    if (gi == 0u) ar_n[0] = 0u;
    GroupMemoryBarrierWithGroupSync();
    if (WaveActiveAnyTrue(need_filter) && WaveIsFirstLane()) InterlockedOr(ar_n[0], 1u);
    GroupMemoryBarrierWithGroupSync();
    if (ar_n[0] == 0u) {
        if (inside) dst[px] = c_valid ? float4(max(c.rgb, 1e-4), 1.0) : float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    // Store interior 16x16 directly from registers (zero redundant interior loads)
    const int centre = (int(gtid.y) + apron) * tw + int(gtid.x) + apron;
    ar_n[centre] = c_valid ? pack_at_n(n0, false) : 0u;
    ar_d[centre] = c_valid ? uint2(pack_h2(c.r, c.g), pack_h2(c.b, r0)) : uint2(0u, 0u);
    ar_z[centre] = c_valid ? z0.x : -1.0;
    // Load apron border skipping the 4 dead step x step corners
    const int2 origin = base_px - apron;
    const uint top_n = (uint)(apron * tw);
    const uint side_w = (uint)(2 * apron);
    const uint border_n = (uint)(tw * tw - AR_G * AR_G);
    for (uint b = gi; b < border_n; b += AR_G * AR_G) {
        uint bx, by;
        if (b < top_n) {
            bx = b % (uint)tw; by = b / (uint)tw;
        } else if (b < 2u * top_n) {
            const uint b2 = b - top_n;
            bx = b2 % (uint)tw; by = (uint)(apron + AR_G) + b2 / (uint)tw;
        } else {
            const uint b3 = b - 2u * top_n;
            const uint sx = b3 % side_w;
            bx = sx < (uint)apron ? sx : sx + AR_G;
            by = (uint)apron + b3 / side_w;
        }
        if ((bx < AR_STEP || bx >= AR_T - AR_STEP) && (by < AR_STEP || by >= AR_T - AR_STEP)) continue;
        const uint e = by * (uint)tw + bx;
        const int2 q = origin + int2(bx, by);
        uint pn = 0u;
        uint2 pd = uint2(0u, 0u);
        float pz = -1.0;
        if (all(q >= win_min) && all(q < win_max)) {
            const float4 rq = src.Load(int3(q, 0));
#if AR_STEP == 1
            const bool rq_ok = rq.a > 0.0;
#else
            const bool rq_ok = (rq.r + rq.g + rq.b) > 0.0;
#endif
            if (rq_ok) {
                const float4 zq = unpack_zn(zn.Load(int3(q, 0)));
                if (zq.w >= 0.5) {
                    const float rq_r = mat.Load(int3(q, 0)).g;
                    pn = pack_at_n(oct_decode(zq.yz), false);
                    pd = uint2(pack_h2(rq.r, rq.g), pack_h2(rq.b, rq_r));
                    pz = zq.x;
                }
            }
        }
        ar_n[e] = pn;
        ar_d[e] = pd;
        ar_z[e] = pz;
    }
    GroupMemoryBarrierWithGroupSync();
    if (!inside) return;
    if (!need_filter) {
        dst[px] = c_valid ? float4(max(c.rgb, 1e-4), 1.0) : float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    static const float kNegLog2E = -1.44269504;
    const float l0 = lum(c.rgb);
    const float inv_z_e = kNegLog2E / max(z0.x * 0.02 * step + 1e-3, 1e-4);
    const float l_phi = lerp(0.18, 0.55, saturate(r0 * 1.8)) * (l0 + 0.06);
    const float inv_l_e = kNegLog2E / max(l_phi, 1e-3);
    static const float16_t kw[3] = {float16_t(3.0 / 8.0), float16_t(1.0 / 4.0), float16_t(1.0 / 16.0)};
    const float16_t w0 = kw[0] * kw[0];
    const float16_t3 n0_h = float16_t3(n0);
    float16_t3 sum = float16_t3(c.rgb) * w0;
    float16_t wsum = w0;
    [unroll] for (int dy = -2; dy <= 2; ++dy)
        [unroll] for (int dx = -2; dx <= 2; ++dx) {
            if ((dx == 0 && dy == 0) || (abs(dx) == 2 && abs(dy) == 2)) continue;
            const int e = centre + (dy * tw + dx) * step;
            const uint pn = ar_n[e];
            if (pn == 0u) continue;
            float16_t wn = dot(float16_t3(unpack_at_n(pn)), n0_h);
            if (wn <= float16_t(0.80)) continue;
            const uint2 pd = ar_d[e];
            const float2 rg = unpack_h2(pd.x), br = unpack_h2(pd.y);
            const float3 rq_rgb = float3(rg, br.x);
            const float zq = ar_z[e];
            // Combine all 3 edge-stopping exponentials (roughness, FP32 depth, luminance) into a single exp2()
            const float exp_arg = abs(br.y - r0) * (-14.0) + abs(zq - z0.x) * inv_z_e + abs(lum(rq_rgb) - l0) * inv_l_e;
            const float16_t w_exp = exp2(float16_t(max(exp_arg, -20.0)));
            wn *= wn; wn *= wn; wn *= wn; wn *= wn; wn *= wn;     // ^32
            const float16_t w = kw[abs(dx)] * kw[abs(dy)] * wn * w_exp;
            sum += float16_t3(rq_rgb) * w;
            wsum += w;
        }
    dst[px] = float4(max(float3(sum) / max(float(wsum), 1e-5), 1e-4), 1.0);
}
