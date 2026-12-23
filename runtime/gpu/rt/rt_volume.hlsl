// Ray-traced volumetric fog (froxel grid) and contact shadows / contact occlusion (docs/raytracing.md, "Volumetric fog and contact shadows").
// Compiled offline to DXIL (shader model 6.6) by tools/gpu/rt/build_rt_volume.py into rt_volume_dxil.h.
//
// This file is self-contained on purpose: rt_shaders.hlsl is owned by the ray-traced lighting work, so the helpers
// that both need (GeoRecord, ray queries with alpha-tested geometry, G-buffer decoding) are copied here and
// build_rt_volume.py checks that the GeoRecord layout is still the same as in rt_shaders.hlsl.
//
// Space: the game's view space of the current frame (x right, y up, z forward, game units), like rt_shaders.hlsl.
//
// Volume (CSVolInject, CSVolIntegrate, PSApply):
//   a froxel grid (W x H x D, depth slices exponential between the volume's near and far plane) over the 3D window.
//   CSVolInject: one jittered sample per froxel; the density is the authored table fog (its optical depth per slice,
//   so the volume lives inside the authored fog domain), a thin clear-air haze, dust noise in world space and a
//   ground bank; the in-scattered light is the key light and a bounded set of dynamic lights, each chosen by
//   importance and shadowed by a ray query (so geometry shadows the volume: shafts, torch halos); blended with the
//   reprojected history of the previous frame (trilinear in the froxel grid, exponential, adaptive).
//   CSVolIntegrate: front-to-back integration per column into (scattered light, transmittance).
//   PSApply: reads the integrated volume at the depth of every pixel (trilinear in the grid with a depth-aware
//   weight per column) and writes it with the contact term through the dual-source blend: dst * mul + add.
// Contact (CSContactRaw, CSContactTemporal, PSApply, PSContactSS):
//   short rays against the objects (receivers: the light-mapped world) or against the level (receivers: characters
//   and props) so a traced mesh never shadows its own drawn skin; a key-light contact shadow plus short-range
//   ambient occlusion; temporal accumulation along the motion vectors, 3x3 depth-aware filter on apply.
//   PSContactSS is the screen-space version for frames without ray tracing (depth buffer only).

#define RSV "RootFlags(CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED), CBV(b0), SRV(t0), SRV(t1), SRV(t2), SRV(t3), " \
            "StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_WRAP, addressV=TEXTURE_ADDRESS_WRAP, addressW=TEXTURE_ADDRESS_WRAP), " \
            "StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP, addressW=TEXTURE_ADDRESS_CLAMP)"
#define RSS "RootFlags(CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED), CBV(b0)"

cbuffer VolFrame : register(b0) {
    float4 viewp;        // xscale, yscale, xcenter (incl. widescreen offset), ycenter: game pixels, y up
    float4 viewp_prev;   // the same for the previous frame
    float4 screen;       // game width, game height (384), near, frame index
    float4 rtsize;       // target width, height, 1 / width, 1 / height
    float4 window;       // 3D window in target pixels: x0, y0, x1, y1
    float4 jit;          // projection jitter of this frame in pixels (x right, y down), zw = previous frame
    float4 light_dir;    // view-space direction towards the key light (unit), w = tan of the soft cone half angle
    float4 up_dir;       // view-space world up (unit), w = scene scale (game units)
    float4 key;          // key light scatter colour (rgb, already scaled), w = shadow reach
    float4 fogc;         // authored fog colour rgb, w = 1 when the authored fog is on
    float4 vol;          // volume level (0 off, 1..3), slices D, near, far
    float4 grid;         // W, H, 1 / W, 1 / H
    float4 tune;         // density scale, scatter gain, anisotropy g, clear-air optical depth over the range
    float4 look;         // tint rgb of the scattered light, extinction scale
    float4 bank;         // ground bank: amount, height (units), floor y (world), time (s)
    float4 misc;         // dynamic light count, history valid (bit 0 volume, bit 1 contact), rays per froxel, debug view
    float4 contact;      // contact level (0 off, 1 low, 2 high), shadow length, occlusion length, strength
    float4 cstr;         // strengths: shadow on world, shadow on characters/props, occlusion on world, occlusion on characters/props
    float4 ext;          // reference view depth of the scene (median object depth), screen-space ambient occlusion reach (units), -, -
    float4 c2p0, c2p1, c2p2;     // current view -> previous view, 3 rows (xyz | translation)
    float4 v2w0, v2w1, v2w2;     // current view -> world, 3 rows (xyz | translation)
    uint4 srv0;          // heap SRV indices: depth, gbuffer, albedo, motion
    uint4 u0;            // heap UAV indices: volume history (previous), volume history (this frame), integrated, column depth
    uint4 u1;            // contact raw, contact history (previous), contact history (this frame), material SRV
    float4 fogt[16];     // authored fog table, 64 entries 0..255
    float4 light_data[72];   // 24 lights: position / range, direction / kind, colour / intensity
    float4 gr_dir;       // sun/moon god rays: view-space unit direction toward light, w = level (0 off, 1 standard, 2 high)
    float4 gr_col;       // sun/moon god rays: rgb = shaft colour * strength, w = anisotropy g
};

RaytracingAccelerationStructure scene : register(t0);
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
SamplerState s_wrap : register(s0);
SamplerState s_clamp : register(s1);

static const float PI = 3.14159265;
static const uint kVolSrvOff = 24u;           // SRV descriptor = UAV descriptor + kVolSrvOff (rt_volume.h)
static const float3 kVolInvMax = float3(1.0 / 200.0, 1.0 / 120.0, 1.0 / 64.0);   // 1 / (kMaxGridX, kMaxGridY, kMaxSlices)

// ---------------------------------------------------------------- helpers
uint hash(uint x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
float rnd(inout uint s) { s = hash(s); return (s & 0xFFFFFF) / 16777216.0; }
float ign(float2 p, float frame) { p += frame * 5.588238; return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
float lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

float2 oct_wrap(float2 v) { return (1.0 - abs(v.yx)) * select(v.xy >= 0.0, 1.0, -1.0); }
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

// view position of a (continuous) target pixel position at view depth z; the unjittered projection
float3 pos_at(float2 p, float z) {
    float gx = p.x * screen.x * rtsize.z, gy = screen.y - p.y * screen.y * rtsize.w;
    return float3((gx - viewp.z) * z / viewp.x, (gy - viewp.w) * z / viewp.y, z);
}
// view position of a target pixel centre from the reverse-Z depth (depth = near / z)
float3 view_pos(float2 pix, float depth) { return pos_at(pix + 0.5 - jit.xy, screen.z / max(depth, 1e-7)); }
// target pixel position (continuous) of a view position under the given projection
float2 project_to(float3 p, float4 vp) {
    float gx = p.x / max(p.z, 1e-4) * vp.x + vp.z, gy = p.y / max(p.z, 1e-4) * vp.y + vp.w;
    return float2(gx * rtsize.x / screen.x, (screen.y - gy) * rtsize.y / screen.y);
}

// authored table fog (the scene shader's fog_factor): 4.12 float of the view depth, index = top six bits
float fog_f(float z) {
    z = clamp(z, 1.0, 65535.0);
    float e = floor(log2(z));
    float m = z / exp2(e);
    float pos = (e + (2.0 - 2.0 / m)) * 4.0;
    int i = clamp((int)floor(pos), 0, 63);
    float t = saturate(pos - i);
    int j = min(i + 1, 63);
    float a = fogt[i >> 2][i & 3], b = fogt[j >> 2][j & 3];
    return (a * (1.0 - t) + b * t) / 255.0;
}

// ---------------------------------------------------------------- ray queries with alpha-tested geometry
float2 vtx_uv(uint i) { return asfloat(vbuf.Load2(i * 44 + 12)); }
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
// 1 = unobstructed. mask selects instance groups (1 = light-mapped world, 2 = other)
float trace_visibility(float3 o, float3 d, float tmax, uint mask) {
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
// closest hit distance (or tmax)
float trace_distance(float3 o, float3 d, float tmax, uint mask) {
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? q.CommittedRayT() : tmax;
}

// ---------------------------------------------------------------- volume
float slice_z(float k) { return vol.z * pow(vol.w / vol.z, k / vol.y); }
float3 view_to_world(float3 p) { return float3(dot(v2w0.xyz, p) + v2w0.w, dot(v2w1.xyz, p) + v2w1.w, dot(v2w2.xyz, p) + v2w2.w); }

float hash3(int3 p) {
    uint h = hash(asuint(p.x) * 1597334677u ^ asuint(p.y) * 3812015801u ^ asuint(p.z) * 2798796415u);
    return (h & 0xFFFFFF) / 16777216.0;
}
float vnoise(float3 p) {
    int3 i = (int3)floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = lerp(lerp(hash3(i), hash3(i + int3(1, 0, 0)), f.x), lerp(hash3(i + int3(0, 1, 0)), hash3(i + int3(1, 1, 0)), f.x), f.y);
    float b = lerp(lerp(hash3(i + int3(0, 0, 1)), hash3(i + int3(1, 0, 1)), f.x), lerp(hash3(i + int3(0, 1, 1)), hash3(i + int3(1, 1, 1)), f.x), f.y);
    return lerp(a, b, f.z);
}
float henyey(float c, float g) {
    const float g2 = g * g;
    const float inv_x = rsqrt(max(1.0 + g2 - 2.0 * g * c, 1e-3));
    return (1.0 - g2) * (inv_x * inv_x * inv_x);   // normalised to 1 at g = 0
}

// extinction per game unit at a sample (z0..z1 = its slice, for the authored fog's optical depth)
float density_at(float3 pw, float z0, float z1) {
    float sigma = 0.0;
    // the authored fog domain: its optical depth over the slice
    if (fogc.w > 0.5) {
        float f0 = min(fog_f(z0), 0.93), f1 = min(fog_f(z1), 0.93);
        // the game already applies this fog to every surface: only a quarter of it scatters light again here, or the fog is
        // counted twice and veils the whole picture (washed-out water and wood in the forest realm, 2026-11-26)
        sigma += 0.25 * max(0.0, -log((1.0 - f1) / (1.0 - f0))) / max(z1 - z0, 1e-3);
    }
    // clear-air haze: a small optical depth over the scene's reference depth, so lights have something to shine through
    sigma += tune.w / ext.x;
    // dust and haze banks drifting slowly in world space
    float t = bank.w;
    float n = 0.62 * vnoise(pw * (5.0 / ext.x) + float3(0.0, 0.0, t * 0.05))
            + 0.38 * vnoise(pw * (13.0 / ext.x) + float3(t * 0.04, 0.0, -t * 0.07));
    sigma *= 0.45 + 1.1 * n;
    // ground bank: dense low to the floor, thinning with height
    if (bank.x > 0.0) {
        float h = max(pw.y - bank.z, 0.0);
        float bn = 0.55 + 0.9 * vnoise(float3(pw.x, 0.0, pw.z) * (3.5 / ext.x) + float3(t * 0.03, 0.0, t * 0.02));
        sigma += bank.x * exp(-h / max(bank.y, 0.5)) * bn / ext.x;
    }
    return sigma * tune.x;
}

// Inject and accumulate: one jittered sample per froxel
[RootSignature(RSV)]
[numthreads(4, 4, 4)]
void CSVolInject(uint3 id : SV_DispatchThreadID) {
    const uint W = (uint)grid.x, H = (uint)grid.y, D = (uint)vol.y;
    if (id.x >= W || id.y >= H || id.z >= D) return;
    Texture3D<float4> hist_prev = ResourceDescriptorHeap[u0.x + kVolSrvOff];
    RWTexture3D<float4> hist_cur = ResourceDescriptorHeap[u0.y];
    const float frame = screen.w;
    // low-discrepancy jitter inside the froxel (R3 sequence), scrambled per cell
    uint cell = hash(id.x * 73856093u ^ id.y * 19349663u ^ id.z * 83492791u);
    float3 j = frac(float3((cell & 255) / 256.0, ((cell >> 8) & 255) / 256.0, ((cell >> 16) & 255) / 256.0) +
                    frame * float3(0.8191725, 0.6710436, 0.5497004));
    float2 uv = (float2(id.xy) + j.xy) * grid.zw;
    float2 pix = lerp(window.xy, window.zw, uv);
    float z0 = slice_z(id.z), z1 = slice_z(id.z + 1.0);
    float z = z0 * pow(z1 / z0, j.z);
    float3 p = pos_at(pix, z);
    float3 pw = view_to_world(p);
    float3 ray = normalize(p);
    float sigma = density_at(pw, z0, z1);

    // lights: zero-array single-pass weighted reservoir sampling (1 or 2 rays, eliminates 800 B/thread local arrays)
    const uint rays = clamp((uint)misc.z, 1u, 2u);
    uint seed = hash(cell ^ ((uint)frame * 2654435761u));
    float3 sel_c0 = 0.0, sel_d0 = light_dir.xyz; float sel_w0 = 0.0, sel_r0 = key.w; bool sel_k0 = true;
    float3 sel_c1 = 0.0, sel_d1 = light_dir.xyz; float sel_w1 = 0.0, sel_r1 = key.w; bool sel_k1 = true;
    float wsum = 0.0;
    {
        float3 c = key.rgb * henyey(dot(ray, light_dir.xyz), tune.z);
        float w = lum(c);
        if (w > 1e-6) {
            wsum = w;
            sel_c0 = c; sel_w0 = w; sel_d0 = light_dir.xyz; sel_r0 = key.w; sel_k0 = true;
            sel_c1 = c; sel_w1 = w; sel_d1 = light_dir.xyz; sel_r1 = key.w; sel_k1 = true;
        }
    }
    const uint nl = min((uint)misc.x, 24u);
    const float max_range = ext.x * 0.28;
    const float def_range = max(up_dir.w, 1.0) * 12.0;
    for (uint i = 0; i < nl; ++i) {
        float4 pr = light_data[i * 3];
        float4 dk = light_data[i * 3 + 1];
        float4 ci = light_data[i * 3 + 2];
        if (dk.w > 0.5 || ci.w <= 0.0) continue;
        float3 delta = pr.xyz - p;
        float range = min((pr.w > 0.0 ? pr.w : def_range) * 0.8, max_range);
        float d2 = dot(delta, delta);
        if (d2 <= 1e-6 || d2 >= range * range) continue;
        float inv_d = rsqrt(d2);
        float dist = d2 * inv_d;
        float3 l = delta * inv_d;
        float fall = saturate(1.0 - dist / range);
        fall = fall * fall * fall;
        float3 c = ci.rgb * (ci.w * fall * henyey(dot(ray, l), tune.z));
        float w = lum(c);
        if (w <= 1e-6) continue;
        wsum += w;
        float reach = max(dist - min(range * 0.25, dist * 0.6), 1e-3);
        if (rnd(seed) * wsum < w) { sel_c0 = c; sel_w0 = w; sel_d0 = l; sel_r0 = reach; sel_k0 = false; }
        if (rays > 1u && rnd(seed) * wsum < w) { sel_c1 = c; sel_w1 = w; sel_d1 = l; sel_r1 = reach; sel_k1 = false; }
    }
    float3 scatter = 0.0;
    if (wsum > 1e-5 && sigma > 0.0) {
        const float inv_rays = 1.0 / (float)rays;
        [loop] for (uint r = 0; r < rays; ++r) {
            float3 sc = r == 0u ? sel_c0 : sel_c1;
            float sw = r == 0u ? sel_w0 : sel_w1;
            float3 d = r == 0u ? sel_d0 : sel_d1;
            float sr = r == 0u ? sel_r0 : sel_r1;
            bool is_key = r == 0u ? sel_k0 : sel_k1;
            if (sw <= 1e-6) continue;
            if (is_key) {
                float3 t, b; basis(d, t, b);
                float a = 2.0 * PI * rnd(seed), rr = sqrt(rnd(seed)) * light_dir.w;
                float sa, ca; sincos(a, sa, ca);
                d = normalize(d + (t * ca + b * sa) * rr);
            }
            float vis = trace_visibility(p, d, sr, 0xFF);
            scatter += sc * ((wsum / sw) * vis * inv_rays);
        }
    }
    if (gr_dir.w > 0.5) {
        float3 gd = gr_dir.xyz;
        float3 gt, gb; basis(gd, gt, gb);
        float ga = 2.0 * PI * rnd(seed), gr = sqrt(rnd(seed)) * 0.035;
        float sga, cga; sincos(ga, sga, cga);
        gd = normalize(gd + (gt * cga + gb * sga) * gr);
        float gvis = trace_visibility(p, gd, key.w, 0xFF);
        if (gvis > 0.01) {
            float alt = bank.x > 0.0 ? smoothstep(-1.0, 3.5, pw.y - bank.z) : 1.0;
            float phase = lerp(henyey(dot(ray, gr_dir.xyz), gr_col.w), 0.45, 0.28);
            float dust = 0.55 + 0.75 * vnoise(pw * (7.0 / max(ext.x, 10.0)) + float3(bank.w * 0.04, -bank.w * 0.02, bank.w * 0.03));
            float shaft_sigma = max(sigma, 0.35 / max(ext.x, 10.0));
            scatter += gr_col.rgb * (phase * gvis * alt * dust * (shaft_sigma / max(sigma, 1e-4)));
        }
    }
    // in-scattered radiance per unit length and extinction
    float3 tint = look.rgb;
    float4 now = float4(scatter * tint * sigma * tune.y, sigma * look.w);
    // history: the same point in the previous frame's froxel grid
    float4 outv = now;
    if (((uint)misc.y & 1u) != 0u) {
        float3 pp = float3(dot(c2p0.xyz, p) + c2p0.w, dot(c2p1.xyz, p) + c2p1.w, dot(c2p2.xyz, p) + c2p2.w);
        if (pp.z > vol.z) {
            float2 pxp = project_to(pp, viewp_prev) + jit.zw * 0.0;
            float2 uvp = (pxp - window.xy) / (window.zw - window.xy);
            float kp = vol.y * log(pp.z / vol.z) / log(vol.w / vol.z);
            float3 g = float3(uvp * grid.xy - 0.5, kp - 0.5);
            if (all(g > -0.5) && g.x < grid.x - 0.5 && g.y < grid.y - 0.5 && g.z < vol.y - 0.5) {
                const float3 sc = clamp(g, 0.0, float3((float)(W - 1u), (float)(H - 1u), (float)(D - 1u))) + 0.5;
                float4 h = hist_prev.SampleLevel(s_clamp, sc * kVolInvMax, 0);
                if (!all(isfinite(h))) h = now;       // a non-finite history texel would be blended into every later frame
                // blend: ~12 frames of history, faster where the new sample differs a lot (a moving light)
                float dl = abs(lum(now.rgb) - lum(h.rgb)) / (lum(now.rgb) + lum(h.rgb) + 0.01);
                float alpha = clamp(0.08 + 0.5 * saturate(dl * 1.5 - 0.3), 0.08, 0.6);
                outv = lerp(h, now, alpha);
            }
        }
    }
    hist_cur[id] = outv;
}

// Integrate every column front to back: (scattered light up to the slice end, transmittance), and the closest depth
// of the column's footprint for the depth-aware lookup
[RootSignature(RSV)]
[numthreads(8, 8, 1)]
void CSVolIntegrate(uint3 id : SV_DispatchThreadID) {
    const uint W = (uint)grid.x, H = (uint)grid.y, D = (uint)vol.y;
    if (id.x >= W || id.y >= H) return;
    Texture3D<float4> hist_cur = ResourceDescriptorHeap[u0.y + kVolSrvOff];
    RWTexture3D<float4> integ = ResourceDescriptorHeap[u0.z];
    RWTexture2D<float> coldepth = ResourceDescriptorHeap[u0.w];
    float2 uvc = (float2(id.xy) + 0.5) * grid.zw;
    float2 pix = lerp(window.xy, window.zw, uvc);
    float3 pr = pos_at(pix, 1.0);
    float rl = length(pr);                            // ray length per unit of view depth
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
    // footprint depth: the nearest surface of the corner and centre pixels of this column
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    float cell_w = (window.z - window.x) * grid.z, cell_h = (window.w - window.y) * grid.w;
    float nearest = 1e9;
    [unroll] for (int s = 0; s < 5; ++s) {
        float2 o = s == 4 ? float2(0, 0) : float2(s & 1 ? 0.5 : -0.5, s & 2 ? 0.5 : -0.5);
        int2 q = clamp(int2(pix + o * float2(cell_w, cell_h)), int2(window.xy), int2(window.zw) - 1);
        float d = dep.Load(int3(q, 0));
        nearest = min(nearest, d > 0.0 ? screen.z / d : 1e9);
    }
    coldepth[id.xy] = min(nearest, 1e6);
}

// integrated volume at a view depth zq for a pixel: (scattered light, transmittance)
float4 volume_lookup(float2 pix, float zq) {
    Texture3D<float4> integ = ResourceDescriptorHeap[u0.z + kVolSrvOff];
    Texture2D<float> coldepth = ResourceDescriptorHeap[u0.w + kVolSrvOff];
    const int W = (int)grid.x, H = (int)grid.y, D = (int)vol.y;
    zq = clamp(zq, vol.z, vol.w);
    float t = vol.y * log2(zq / vol.z) / log2(vol.w / vol.z);        // node coordinate, 0 = the camera
    int m0 = min((int)floor(t), D - 1);
    float fz = t - m0;
    float2 g = (pix - window.xy) / (window.zw - window.xy) * grid.xy - 0.5;
    int2 b = (int2)floor(g);
    float2 f = g - b;
    float4 acc = 0.0;
    float wsum = 0.0;
    const float inv_zq = 1.0 / max(zq, 1e-3);
    const float tz = min(t - 0.5, (float)D - 0.5) * kVolInvMax.z;
    float4 cd;
    const bool in_interior = b.x >= 0 && b.y >= 0 && b.x + 1 < W && b.y + 1 < H;
    if (in_interior) {
        const float4 gd = coldepth.GatherRed(s_clamp, (float2(b) + 1.0) * kVolInvMax.xy);
        cd = float4(gd.w, gd.z, gd.x, gd.y);
    } else {
        cd = float4(
            coldepth.Load(int3(clamp(b + int2(0, 0), int2(0, 0), int2(W - 1, H - 1)), 0)),
            coldepth.Load(int3(clamp(b + int2(1, 0), int2(0, 0), int2(W - 1, H - 1)), 0)),
            coldepth.Load(int3(clamp(b + int2(0, 1), int2(0, 0), int2(W - 1, H - 1)), 0)),
            coldepth.Load(int3(clamp(b + int2(1, 1), int2(0, 0), int2(W - 1, H - 1)), 0)));
    }
    const bool all_clear = m0 > 0 && in_interior && all(cd >= zq);
    if (all_clear) {
        return integ.SampleLevel(s_clamp, float3((g + 0.5) * kVolInvMax.xy, tz), 0);
    }
    [unroll] for (int c = 0; c < 4; ++c) {
        int2 o = int2(c & 1, c >> 1);
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        int2 q = clamp(b + o, int2(0, 0), int2(W - 1, H - 1));
        // columns whose footprint holds something nearer than this pixel count less: exp(-8*max(log(zq/cd),0)) == min(cd/zq, 1)^8
        float r = saturate(max(cd[c], 1e-3) * inv_zq);
        r *= r; r *= r; r *= r;
        w *= max(r, 0.02);
        float4 v = m0 == 0 ? lerp(float4(0, 0, 0, 1), integ.Load(int4(q, 0, 0)), fz)
                           : integ.SampleLevel(s_clamp, float3((float2(q) + 0.5) * kVolInvMax.xy, tz), 0);
        acc += v * w;
        wsum += w;
    }
    return acc / max(wsum, 1e-4);
}

// ---------------------------------------------------------------- contact: raw (R16G16_UNORM: x = 0 invalid else (1 + vis*65534)/65535, y = ao)
[RootSignature(RSV)]
[numthreads(8, 8, 1)]
void CSContactRaw(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(id.xy) + int2(window.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    RWTexture2D<float2> raw = ResourceDescriptorHeap[u1.x];
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    Texture2D<float4> gb = ResourceDescriptorHeap[srv0.y];
    Texture2D<float4> mat = ResourceDescriptorHeap[u1.w];
    float d = dep.Load(int3(px, 0));
    if (d <= 0.0) { raw[px] = float2(0.0, 0.0); return; }
    float4 g = gb.Load(int3(px, 0));
    uint cls = (uint)floor(g.z * 0.25 + 1e-3);
    if (cls == 0) { raw[px] = float2(0.0, 0.0); return; }
    uint material = (uint)round(mat.Load(int3(px, 0)).x * 255.0);
    if (material == 7u || material == 8u) { raw[px] = float2(0.0, 0.0); return; }
    float3 n = oct_decode(g.xy);
    float3 p = view_pos(px, d);
    const float scale = max(up_dir.w, 1.0);
    float3 o = p + n * max(p.z * 0.004, scale * 0.02);
    uint seed = hash(px.x * 1973u + px.y * 9277u + (uint)screen.w * 26699u);
    float n0 = ign(float2(px), screen.w);
    // the light-mapped world takes contact from the objects; characters and props from the level, so the traced
    // low-poly mesh of an object never occludes its own drawn skin
    const uint mask = cls == 1 ? 2u : 1u;
    float vis = 1.0;
    if (contact.x > 0.5 && dot(n, light_dir.xyz) > -0.15) {
        float3 t, b; basis(light_dir.xyz, t, b);
        float a = 2.0 * PI * n0, rr = sqrt(rnd(seed)) * light_dir.w * 2.0;
        float sa, ca; sincos(a, sa, ca);
        float3 dl = normalize(light_dir.xyz + (t * ca + b * sa) * rr);
        vis = trace_visibility(o, dl, contact.y, mask);
    }
    float ao = 1.0;
    {
        uint rays = contact.x > 1.5 ? 2u : 1u;
        float3 nt, nb; basis(n, nt, nb);
        const float inv_rays = 1.0 / (float)rays;
        const float inv_cz = 1.0 / contact.z;
        float acc = 0.0;
        for (uint k = 0; k < rays; ++k) {
            float3 dr = cosine_dir_basis(nt, nb, n, frac(n0 + (k + 0.5) * inv_rays), rnd(seed));
            float h = trace_distance(o, dr, contact.z, mask);
            float x = saturate(h * inv_cz);
            acc += x * (2.0 - x);                    // quadratic: nearby hits darken, grazing ones barely
        }
        ao = acc * inv_rays;
    }
    raw[px] = float2((1.0 + saturate(vis) * 65534.0) / 65535.0, saturate(ao));
}

// ---------------------------------------------------------------- contact: temporal accumulation
// Compact 32-bit contact history (R32_UINT): 8-bit vis, 8-bit ao, 4-bit len (0 = invalid, 1..14), 12-bit log2 depth
// (0.34% relative precision vs 4-5% edge threshold). Halves VRAM bandwidth in CSContactTemporal and 9-tap PSApply.
uint pack_ct(float2 va, float z, float len) {
    const uint lv = min((uint)round(max(len, 0.0)), 15u);
    if (lv == 0u) return 0u;
    const uint vx = (uint)round(saturate(va.x) * 255.0);
    const uint vy = (uint)round(saturate(va.y) * 255.0);
    const float lz = clamp((log2(clamp(z, 0.0625, 65536.0)) + 4.0) * (4095.0 / 20.0), 0.0, 4095.0);
    return vx | (vy << 8) | (lv << 16) | ((uint)round(lz) << 20);
}
float4 unpack_ct(uint p) {
    const uint lv = (p >> 16) & 15u;
    if (lv == 0u) return float4(1.0, 1.0, 0.0, 0.0);
    return float4(float(p & 255u) * (1.0 / 255.0),
                  float((p >> 8) & 255u) * (1.0 / 255.0),
                  exp2(float(p >> 20) * (20.0 / 4095.0) - 4.0),
                  (float)lv);
}

groupshared float2 ct_raw[100];    // 10x10 tile of raw contact (encoded valid/vis, ao)
[RootSignature(RSV)]
[numthreads(8, 8, 1)]
void CSContactTemporal(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    const int2 win_min = int2(window.xy), win_max = int2(window.zw);
    const int2 grp_origin = win_min + int2(gid.xy) * 8;
    const int2 px = grp_origin + int2(gtid.xy);
    Texture2D<float2> raw = ResourceDescriptorHeap[u1.x + kVolSrvOff];
    Texture2D<uint> hp = ResourceDescriptorHeap[u1.y + kVolSrvOff];
    RWTexture2D<uint> hc = ResourceDescriptorHeap[u1.z];
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    Texture2D<float2> mvt = ResourceDescriptorHeap[srv0.w];
    const uint tid = gtid.y * 8u + gtid.x;
    for (uint e = tid; e < 100u; e += 64u) {
        const int2 q = clamp(grp_origin + int2(int(e % 10u) - 1, int(e / 10u) - 1), win_min, win_max - 1);
        ct_raw[e] = raw.Load(int3(q, 0));
    }
    GroupMemoryBarrierWithGroupSync();
    if (px.x >= win_max.x || px.y >= win_max.y) return;
    const float2 raw_cur = ct_raw[(gtid.y + 1u) * 10u + (gtid.x + 1u)];
    if (raw_cur.x <= 0.0) { hc[px] = 0u; return; }
    const float2 cur_va = float2(saturate((raw_cur.x * 65535.0 - 1.0) / 65534.0), raw_cur.y);
    const float cur_z = screen.z / max(dep.Load(int3(px, 0)), 1e-7);
    float2 mn = cur_va, mx = cur_va;
    [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
        float2 v = ct_raw[(int(gtid.y) + 1 + y) * 10 + (int(gtid.x) + 1 + x)];
        if (v.x > 0.0) {
            float2 va = float2(saturate((v.x * 65535.0 - 1.0) / 65534.0), v.y);
            mn = min(mn, va); mx = max(mx, va);
        }
    }
    float4 acc = 0.0;
    float wsum = 0.0;
    if (((uint)misc.y & 2u) != 0u) {
        float2 prevp = float2(px) + mvt.Load(int3(px, 0)) - jit.xy + jit.zw;
        int2 b = int2(floor(prevp));
        float2 f = prevp - b;
        float bw[4] = {(1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y};
        int2 offs[4] = {int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1)};
        const float inv_z = 1.0 / max(cur_z, 1e-3);
        [unroll] for (int k = 0; k < 4; ++k) {
            if (bw[k] < 1e-4) continue;
            int2 q = b + offs[k];
            if (any(q < win_min) || any(q >= win_max)) continue;
            const uint hraw = hp.Load(int3(q, 0));
            if (hraw == 0u) continue;
            const float4 h = unpack_ct(hraw);
            if (abs(h.z - cur_z) * inv_z > 0.05) continue;
            acc += h * bw[k]; wsum += bw[k];
        }
    }
    float2 out_va = cur_va;
    float out_len = 1.0;
    if (wsum > 0.05) {
        acc /= wsum;
        out_len = min(acc.w + 1.0, 14.0);
        float2 hs = clamp(acc.xy, mn - 0.12, mx + 0.12);
        out_va = lerp(hs, cur_va, 1.0 / out_len);
    }
    hc[px] = pack_ct(out_va, cur_z, out_len);
}

// ---------------------------------------------------------------- apply (dual-source blend: dst * mul + add)
struct CompOut { float4 add : SV_Target0; float4 mul : SV_Target1; };
[RootSignature(RSV)]
float4 VSApply(uint vid : SV_VertexID) : SV_Position { return float4(vid == 1 ? 3.0 : -1.0, vid == 2 ? -3.0 : 1.0, 0.0, 1.0); }

[RootSignature(RSV)]
CompOut PSApply(float4 pos : SV_Position) {
    CompOut o;
    int2 px = int2(pos.xy);
    o.add = float4(0, 0, 0, 0); o.mul = float4(1, 1, 1, 1);
    if (any(px < int2(window.xy)) || any(px >= int2(window.zw))) return o;
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    float d = dep.Load(int3(px, 0));
    float3 mul = 1.0, add = 0.0;
    uint dbg = (uint)misc.w;
    // ---- contact term
    float cf = 1.0;
    if (contact.x > 0.5 && d > 0.0) {
        Texture2D<uint> hc = ResourceDescriptorHeap[u1.z + kVolSrvOff];
        const uint c0_raw = hc.Load(int3(px, 0));
        if (c0_raw != 0u) {
            const int2 win_lo = int2(window.xy), win_hi = int2(window.zw);
            static const int2 kOff8[8] = {
                int2(-1, -1), int2(0, -1), int2(1, -1),
                int2(-1,  0),              int2(1,  0),
                int2(-1,  1), int2(0,  1), int2(1,  1)
            };
            uint hn[8];
            bool all_one = (c0_raw & 0xFFFFu) == 0xFFFFu;
            [unroll] for (int k = 0; k < 8; ++k) {
                int2 q = px + kOff8[k];
                uint hr = (all(q >= win_lo) && all(q < win_hi)) ? hc.Load(int3(q, 0)) : 0u;
                hn[k] = hr;
                all_one = all_one && (hr == 0u || (hr & 0xFFFFu) == 0xFFFFu);
            }
            float2 va = float2(1.0, 1.0);
            if (!all_one) {
                const float4 c0 = unpack_ct(c0_raw);
                float2 sum = c0.xy * 2.0; float wsum = 2.0;
                const float inv_dz = -1.44269504 / max(c0.z * 0.025, 0.05);
                [unroll] for (int k = 0; k < 8; ++k) {
                    const uint hraw = hn[k];
                    if (hraw == 0u) continue;
                    const float4 h = unpack_ct(hraw);
                    float w = exp2(abs(h.z - c0.z) * inv_dz);
                    sum += h.xy * w; wsum += w;
                }
                va = sum / wsum;
            }
            // Skip G-buffer / material / albedo texture reads on fully unoccluded pixels (~75% of 4K screen) when not in debug view.
            if (va.x < 0.999 || va.y < 0.999 || dbg == 6 || dbg == 7) {
                Texture2D<float4> gb = ResourceDescriptorHeap[srv0.y];
                Texture2D<float4> al = ResourceDescriptorHeap[srv0.z];
                Texture2D<float4> mat = ResourceDescriptorHeap[u1.w];
                const float4 g = gb.Load(int3(px, 0));
                const uint cls = (uint)floor(g.z * 0.25 + 1e-3);
                const float4 m = mat.Load(int3(px, 0));
                const bool world = cls == 1;
                const float s_sh = world ? cstr.x : cstr.y, s_ao = world ? cstr.z : cstr.w;
                cf = lerp(1.0, va.x, s_sh * contact.w) * lerp(1.0, va.y, s_ao * contact.w);
                cf = max(cf, world ? 0.35 : 0.62);                    // enemy readability: characters never go dark
                const float fogvis = al.Load(int3(px, 0)).a;
                cf = lerp(1.0, cf, fogvis);
                cf = lerp(cf, 1.0, saturate(m.w));                    // a glowing surface is the light
                if (dbg == 6) { o.mul = 0; o.add = float4(cf.xxx, 1); return o; }
                if (dbg == 7) { o.mul = 0; o.add = float4(world ? 1 : 0, cls == 2 ? 1 : 0, cls == 3 ? 1 : 0, 1); return o; }
            }
        } else if (dbg == 6) { o.mul = 0; o.add = float4(1, 1, 1, 1); return o; }
    }
    mul *= cf;
    // ---- volume
    if (vol.x > 0.5) {
        float zq = d > 0.0 ? screen.z / d : vol.w;
        float4 v = volume_lookup(float2(px) + 0.5 - jit.xy, zq);
        float T = max(v.a, 0.92);                                 // never hides what is behind it (0.74 dimmed and flattened the scene)
        float3 s = v.rgb;
        {   // soft limit of the added light, whatever the number of lights: the haze never adds more than about 0.025 of full scale
            // (before the DAC gamma of about 1.7: 0.025 still lifts a pure black by about 28 levels)
            // (0.20 lifted every black by up to 50 levels: a milky veil over the whole picture)
            const float M = 0.025;
            float L = lum(s);
            s *= L > 1e-4 ? M * (1.0 - exp(-L / M)) / L : 1.0;
        }
        s += (ign(float2(px), 0.0) - 0.5) / 255.0 * saturate(lum(s) * 40.0);   // dither against banding (fixed pattern: adds no temporal noise)
        if (dbg == 8) { o.mul = 0; o.add = float4(s * 4.0, 1); return o; }
        if (dbg == 9) { o.mul = 0; o.add = float4(T.xxx, 1); return o; }
        mul *= T;
        add += max(s, 0.0);
    }
    o.mul = float4(mul, 1);
    o.add = float4(add, 0);
    return o;
}

// ---------------------------------------------------------------- screen-space contact (no ray tracing: depth only)
[RootSignature(RSS)]
float4 VSApplySS(uint vid : SV_VertexID) : SV_Position { return float4(vid == 1 ? 3.0 : -1.0, vid == 2 ? -3.0 : 1.0, 0.0, 1.0); }

[RootSignature(RSS)]
CompOut PSContactSS(float4 pos : SV_Position) {
    CompOut o;
    int2 px = int2(pos.xy);
    o.add = float4(0, 0, 0, 0); o.mul = float4(1, 1, 1, 1);
    if (any(px < int2(window.xy)) || any(px >= int2(window.zw))) return o;
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    float d = dep.Load(int3(px, 0));
    if (d <= 0.0) return o;
    float3 p = view_pos(px, d);
    // normal from the depth: the neighbour with the smaller depth step on each axis
    float3 pl = view_pos(px + int2(-1, 0), dep.Load(int3(clamp(px + int2(-1, 0), int2(window.xy), int2(window.zw) - 1), 0)));
    float3 pr = view_pos(px + int2(1, 0), dep.Load(int3(clamp(px + int2(1, 0), int2(window.xy), int2(window.zw) - 1), 0)));
    float3 pu = view_pos(px + int2(0, -1), dep.Load(int3(clamp(px + int2(0, -1), int2(window.xy), int2(window.zw) - 1), 0)));
    float3 pd = view_pos(px + int2(0, 1), dep.Load(int3(clamp(px + int2(0, 1), int2(window.xy), int2(window.zw) - 1), 0)));
    float3 dx = abs(pr.z - p.z) < abs(p.z - pl.z) ? pr - p : p - pl;
    float3 dy = abs(pd.z - p.z) < abs(p.z - pu.z) ? pd - p : p - pu;
    float3 n = normalize(cross(dy, dx));
    if (dot(n, p) > 0.0) n = -n;
    const float scale = max(up_dir.w, 1.0);
    const float thickness = max(scale * 0.5, p.z * 0.03);
    float n0 = ign(float2(px), 0.0);                       // fixed per pixel: stable in motion
    float3 o3 = p + n * max(p.z * 0.003, scale * 0.015);
    const int2 win_min = int2(window.xy), win_max = int2(window.zw);
    // Precompute affine view_pos / project_to factors once per pixel (reused across up to 96 inner-loop taps)
    const float px_sx = viewp.x * rtsize.x / screen.x, px_sy = -viewp.y * rtsize.y / screen.y;
    const float px_bx = viewp.z * rtsize.x / screen.x + jit.x, px_by = (screen.y - viewp.w) * rtsize.y / screen.y + jit.y;
    const float vp_sx = screen.x * rtsize.z / viewp.x, vp_sy = -screen.y * rtsize.w / viewp.y;
    const float vp_bx = (0.5 - jit.x) * vp_sx - viewp.z / viewp.x;
    const float vp_by = (screen.y - (0.5 - jit.y) * screen.y * rtsize.w - viewp.w) / viewp.y;
    // Contact shadow towards the key light.
    float shadow = 1.0;
    if (dot(n, light_dir.xyz) > -0.1) {
        const float base = max(p.z * 0.004, scale * 0.02);
        const float bias = base + (abs(dx.z) + abs(dy.z)) * 1.25;
        const float3 sp_a = o3 + light_dir.xyz * (contact.y * 0.04);
        const float3 sp_b = o3 + light_dir.xyz * (contact.y * 0.94);
        const float2 ray_a = float2(sp_a.x / max(sp_a.z, 1e-4) * px_sx + px_bx, sp_a.y / max(sp_a.z, 1e-4) * px_sy + px_by);
        const float2 ray_b = float2(sp_b.x / max(sp_b.z, 1e-4) * px_sx + px_bx, sp_b.y / max(sp_b.z, 1e-4) * px_sy + px_by);
        const uint steps = (uint)clamp(ceil(length(ray_b - ray_a) / 1.5), 6.0, contact.x > 1.5 ? 48.0 : 24.0);
        const float inv_steps = 1.0 / (float)steps;
        const float3 dp = light_dir.xyz * (contact.y * 0.9 * inv_steps);
        float3 sp = sp_a + dp * 0.5;
        const float ramp_hi = bias + base * 3.0;
        float before = 1e9;
        bool inside = false;
        for (uint i = 0; i < steps && shadow > 0.02; ++i, sp += dp) {
            const float inv_sz = rcp(max(sp.z, 1e-4));
            const int2 q = int2(floor(float2(sp.x * inv_sz * px_sx + px_bx, sp.y * inv_sz * px_sy + px_by)));
            if (any(q < win_min) || any(q >= win_max)) break;
            float sd = dep.Load(int3(q, 0));
            if (sd <= 0.0) { before = -1e9; inside = false; continue; }
            float diff = sp.z - screen.z * rcp(sd);
            if (diff <= bias) {
                inside = false; before = diff; continue;
            }
            if (before <= bias) inside = true;
            float hit = smoothstep(bias, ramp_hi, diff);
            // A surface the ray entered hides it up to the ray's own reach. Behind something much nearer to the camera (the weapon of the
            // first-person view, a tall object's outline over the floor far below) the ray passed no surface: that is a silhouette.
            const float behind = inside ? max(contact.y, thickness) : thickness;
            hit *= 1.0 - smoothstep(behind * 0.6, behind, diff);
            before = diff;
            const float t = (i + 0.5) * inv_steps;
            shadow = min(shadow, 1.0 - hit * (1.0 - 0.6 * t * t));
        }
    }
    // Ambient occlusion from the horizons round the pixel (GTAO, Jimenez et al. 2016)
    float occ = 0.0;
    const float fog_vis = fogc.w > 0.5 ? (1.0 - saturate(fog_f(p.z))) : 1.0;
    const float reach = max(ext.y, 0.5);
    const float reach_px = min(reach * px_sx / p.z, rtsize.y * 0.12);
    if (reach_px > 2.0 && fog_vis > 0.01) {
        const uint slices = contact.x > 1.5 ? 6u : 3u;
        const uint hsteps = contact.x > 1.5 ? 4u : 3u;
        const float inv_slices = 1.0 / (float)slices;
        const float inv_hsteps = 1.0 / (float)hsteps;
        const float reach2 = reach * reach;
        const float inv_reach_fade = 1.0 / (reach * 0.6);
        const float3 V = normalize(-p);
        const float n1 = ign(float2(px) + 17.0, 0.0);
        float vis = 0.0;
        for (uint sl = 0; sl < slices; ++sl) {
            const float phi = (sl + n0) * inv_slices * PI;
            float2 om; sincos(phi, om.y, om.x);                               // target pixels (y down)
            const float3 d3 = float3(om.x, -om.y, 0.0);                       // view space (y up)
            const float3 ortho = d3 - V * dot(d3, V);
            const float3 axis = normalize(cross(d3, V));
            const float3 pn = n - axis * dot(n, axis);
            const float pnl = max(length(pn), 1e-4);
            const float cn = saturate(dot(pn, V) / pnl);
            const float na = (dot(ortho, pn) >= 0.0 ? 1.0 : -1.0) * acos(cn);
            const float sn = sin(na);
            const float low0 = -sn, low1 = sn;                                // cos(na + pi/2) = -sin(na), cos(na - pi/2) = sin(na)
            float hc0 = low0, hc1 = low1;
            const float sl_jit = frac(n1 + sl * 0.618034);
            for (uint st = 0; st < hsteps; ++st) {
                float t = (st + sl_jit) * inv_hsteps;
                t = t * t;                                                    // denser near the pixel
                const float2 off = om * max(reach_px * t, 1.5);
                [unroll] for (int side = 0; side < 2; ++side) {
                    const int2 q = int2(floor(pos.xy + (side == 0 ? off : -off)));
                    if (any(q < win_min) || any(q >= win_max)) continue;
                    const float sd = dep.Load(int3(q, 0));
                    if (sd <= 0.0) continue;                                  // open sky: no horizon
                    const float qz = screen.z * rcp(sd);
                    const float3 dv = float3((q.x * vp_sx + vp_bx) * qz, (q.y * vp_sy + vp_by) * qz, qz) - p;
                    const float d2 = dot(dv, dv);
                    if (d2 >= reach2) continue;                               // beyond reach: w == 0, skip rsqrt + dot
                    const float inv_dl = rsqrt(max(d2, 1e-8));
                    const float w = saturate((reach - d2 * inv_dl) * inv_reach_fade);
                    const float hc = dot(dv, V) * inv_dl;
                    if (side == 0) hc0 = max(hc0, lerp(low0, hc, w));
                    else hc1 = max(hc1, lerp(low1, hc, w));
                }
            }
            const float h0 = na + clamp(-acos(clamp(hc1, -1.0, 1.0)) - na, -0.5 * PI, 0.5 * PI);
            const float h1 = na + clamp(acos(clamp(hc0, -1.0, 1.0)) - na, -0.5 * PI, 0.5 * PI);
            vis += pnl * ((cn + 2.0 * h0 * sn - cos(2.0 * h0 - na)) + (cn + 2.0 * h1 * sn - cos(2.0 * h1 - na))) * 0.25;
        }
        occ = saturate(1.0 - vis * inv_slices);
        occ = saturate((occ - 0.04) * 1.6) * fog_vis;
    }
    float cf = lerp(1.0, shadow, cstr.y * contact.w) * (1.0 - cstr.w * contact.w * occ);
    cf = max(cf, 0.55);
    o.mul = float4(cf, cf, cf, 1);
    return o;
}
