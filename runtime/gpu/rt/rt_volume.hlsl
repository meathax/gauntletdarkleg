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
            "StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_WRAP, addressV=TEXTURE_ADDRESS_WRAP), " \
            "StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"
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
float3 cosine_dir(float3 n, float u1, float u2) {
    float r = sqrt(u1), phi = 2.0 * PI * u2;
    float3 t, b; basis(n, t, b);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(0.0, 1.0 - u1)));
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
    Texture2D t = ResourceDescriptorHeap[g.tex];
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
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * c, 1e-3), 1.5)) * 4.0 * PI;   // normalised to 1 at g = 0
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
    RWTexture3D<float4> hist_prev = ResourceDescriptorHeap[u0.x];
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

    // lights: importance-sampled shadow rays
    float3 cand_c[25];
    float cand_w[25];
    float3 cand_dir[25];
    float cand_reach[25];
    float wsum = 0.0;
    uint n = 0;
    {
        // the key light: phase from the view direction
        float3 c = key.rgb * henyey(dot(ray, light_dir.xyz), tune.z);
        cand_c[n] = c; cand_w[n] = lum(c); cand_dir[n] = light_dir.xyz; cand_reach[n] = key.w;
        wsum += cand_w[n]; ++n;
    }
    const uint nl = min((uint)misc.x, 24u);
    for (uint i = 0; i < nl; ++i) {
        float4 pr = light_data[i * 3];
        float4 dk = light_data[i * 3 + 1];
        float4 ci = light_data[i * 3 + 2];
        if (dk.w > 0.5 || ci.w <= 0.0) continue;
        float3 delta = pr.xyz - p;
        float dist = length(delta);
        // the haze round an emitter is tighter than its surface light, and never wider than a share of the scene: the game's own
        // lights have ranges of the whole room and would otherwise veil it
        float range = min((pr.w > 0.0 ? pr.w : max(up_dir.w, 1.0) * 12.0) * 0.8, ext.x * 0.28);
        if (dist <= 1e-3 || dist >= range) continue;
        float3 l = delta / dist;
        float fall = saturate(1.0 - dist / range);
        fall = fall * fall * fall;                       // a halo round the emitter, not a veil over the room
        float3 c = ci.rgb * ci.w * fall * henyey(dot(ray, l), tune.z);
        float reach = max(dist - min(range * 0.25, dist * 0.6), 1e-3);     // stop at the emitter
        cand_c[n] = c; cand_w[n] = lum(c); cand_dir[n] = l; cand_reach[n] = reach;
        wsum += cand_w[n]; ++n;
    }
    float3 scatter = 0.0;
    if (wsum > 1e-5 && sigma > 0.0) {
        uint seed = hash(cell ^ ((uint)frame * 2654435761u));
        const uint rays = (uint)misc.z;
        for (uint r = 0; r < rays; ++r) {
            // stratified pick over the candidate weights
            float u = (r + rnd(seed)) / rays * wsum;
            uint pick = 0;
            float acc = 0.0;
            for (uint k = 0; k < n; ++k) { acc += cand_w[k]; if (u <= acc) { pick = k; break; } pick = k; }
            if (cand_w[pick] <= 1e-6) continue;
            float3 d = cand_dir[pick];
            float3 o = p;
            if (pick == 0) {         // key light: a small cone
                float3 t, b; basis(d, t, b);
                float a = 2.0 * PI * rnd(seed), rr = sqrt(rnd(seed)) * light_dir.w;
                d = normalize(d + (t * cos(a) + b * sin(a)) * rr);
            }
            float vis = trace_visibility(o, d, cand_reach[pick], 0xFF);
            scatter += cand_c[pick] * (wsum / cand_w[pick]) * vis / rays;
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
                int3 b = (int3)floor(g);
                float3 f = g - b;
                float4 h = 0.0;
                [unroll] for (int c = 0; c < 8; ++c) {
                    int3 o = int3(c & 1, (c >> 1) & 1, (c >> 2) & 1);
                    float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y) * (o.z ? f.z : 1.0 - f.z);
                    int3 q = clamp(b + o, int3(0, 0, 0), int3((int)W - 1, (int)H - 1, (int)D - 1));
                    h += hist_prev[uint3(q)] * w;
                }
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
    RWTexture3D<float4> hist_cur = ResourceDescriptorHeap[u0.y];
    RWTexture3D<float4> integ = ResourceDescriptorHeap[u0.z];
    RWTexture2D<float> coldepth = ResourceDescriptorHeap[u0.w];
    float2 uvc = (float2(id.xy) + 0.5) * grid.zw;
    float2 pix = lerp(window.xy, window.zw, uvc);
    float3 pr = pos_at(pix, 1.0);
    float rl = length(pr);                            // ray length per unit of view depth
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
    RWTexture3D<float4> integ = ResourceDescriptorHeap[u0.z];
    RWTexture2D<float> coldepth = ResourceDescriptorHeap[u0.w];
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
    [unroll] for (int c = 0; c < 4; ++c) {
        int2 o = int2(c & 1, c >> 1);
        float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
        int2 q = clamp(b + o, int2(0, 0), int2(W - 1, H - 1));
        // columns whose footprint holds something nearer than this pixel count less: exp(-8*max(log(zq/cd),0)) == min(cd/zq, 1)^8
        float r = saturate(max(coldepth[q], 1e-3) * inv_zq);
        r *= r; r *= r; r *= r;
        w *= max(r, 0.02);
        float4 v0 = m0 == 0 ? float4(0, 0, 0, 1) : integ[uint3(q, m0 - 1)];
        float4 v1 = integ[uint3(q, m0)];
        acc += lerp(v0, v1, fz) * w;
        wsum += w;
    }
    return acc / max(wsum, 1e-4);
}

// ---------------------------------------------------------------- contact: raw
[RootSignature(RSV)]
[numthreads(8, 8, 1)]
void CSContactRaw(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(id.xy) + int2(window.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    RWTexture2D<float4> raw = ResourceDescriptorHeap[u1.x];
    Texture2D<float> dep = ResourceDescriptorHeap[srv0.x];
    Texture2D<float4> gb = ResourceDescriptorHeap[srv0.y];
    Texture2D<float4> mat = ResourceDescriptorHeap[u1.w];
    float d = dep.Load(int3(px, 0));
    float4 g = gb.Load(int3(px, 0));
    uint cls = (uint)floor(g.z * 0.25 + 1e-3);
    uint material = (uint)round(mat.Load(int3(px, 0)).x * 255.0);
    if (d <= 0.0 || cls == 0 || material == 7u || material == 8u) { raw[px] = float4(1, 1, 0, 0); return; }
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
    if (contact.x > 0.5) {
        float3 t, b; basis(light_dir.xyz, t, b);
        float a = 2.0 * PI * n0, rr = sqrt(rnd(seed)) * light_dir.w * 2.0;
        float3 dl = normalize(light_dir.xyz + (t * cos(a) + b * sin(a)) * rr);
        vis = dot(n, light_dir.xyz) > -0.15 ? trace_visibility(o, dl, contact.y, mask) : 1.0;
    }
    float ao = 1.0;
    {
        uint rays = contact.x > 1.5 ? 2u : 1u;
        float acc = 0.0;
        for (uint k = 0; k < rays; ++k) {
            float3 dr = cosine_dir(n, frac(n0 + (k + 0.5) / rays), rnd(seed));
            float h = trace_distance(o, dr, contact.z, mask);
            float x = saturate(h / contact.z);
            acc += x * (2.0 - x);                    // quadratic: nearby hits darken, grazing ones barely
        }
        ao = acc / rays;
    }
    raw[px] = float4(vis, ao, p.z, 1.0);
}

// ---------------------------------------------------------------- contact: temporal accumulation
[RootSignature(RSV)]
[numthreads(8, 8, 1)]
void CSContactTemporal(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(id.xy) + int2(window.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    RWTexture2D<float4> raw = ResourceDescriptorHeap[u1.x];
    RWTexture2D<float4> hp = ResourceDescriptorHeap[u1.y];
    RWTexture2D<float4> hc = ResourceDescriptorHeap[u1.z];
    Texture2D<float2> mvt = ResourceDescriptorHeap[srv0.w];
    float4 cur = raw[px];
    if (cur.w < 0.5) { hc[px] = float4(1, 1, 0, 0); return; }
    float2 mn = cur.xy, mx = cur.xy;
    [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
        float4 v = raw[clamp(px + int2(x, y), int2(window.xy), int2(window.zw) - 1)];
        if (v.w > 0.5) { mn = min(mn, v.xy); mx = max(mx, v.xy); }
    }
    float4 acc = 0.0;
    float wsum = 0.0;
    if (((uint)misc.y & 2u) != 0u) {
        float2 prevp = float2(px) + mvt.Load(int3(px, 0)) - jit.xy + jit.zw;
        int2 b = int2(floor(prevp));
        float2 f = prevp - b;
        float bw[4] = {(1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y};
        int2 offs[4] = {int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1)};
        [unroll] for (int k = 0; k < 4; ++k) {
            int2 q = b + offs[k];
            if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) continue;
            float4 h = hp[q];
            if (h.w < 0.5) continue;
            if (abs(h.z - cur.z) / max(cur.z, 1e-3) > 0.05) continue;
            acc += h * bw[k]; wsum += bw[k];
        }
    }
    float4 outv = float4(cur.xy, cur.z, 1.0);
    if (wsum > 0.05) {
        acc /= wsum;
        float len = min(acc.w + 1.0, 14.0);
        float2 hs = clamp(acc.xy, mn - 0.12, mx + 0.12);
        outv = float4(lerp(hs, cur.xy, 1.0 / len), cur.z, len);
    }
    hc[px] = outv;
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
        Texture2D<float4> gb = ResourceDescriptorHeap[srv0.y];
        Texture2D<float4> al = ResourceDescriptorHeap[srv0.z];
        Texture2D<float4> mat = ResourceDescriptorHeap[u1.w];
        RWTexture2D<float4> hc = ResourceDescriptorHeap[u1.z];
        float4 g = gb.Load(int3(px, 0));
        uint cls = (uint)floor(g.z * 0.25 + 1e-3);
        float4 m = mat.Load(int3(px, 0));
        uint material = (uint)round(m.x * 255.0);
        if (cls != 0 && material != 7u && material != 8u) {
            float4 c0 = hc[px];
            float2 sum = 0.0; float wsum = 0.0;
            if (c0.w < 0.5) c0.z = 1e9;                           // no sample here (outside the traced window): the filter finds none either
            const float inv_dz = -1.44269504 / max(c0.z * 0.025, 0.05);
            [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
                int2 q = px + int2(x, y);
                if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) continue;
                float4 h = hc[q];
                if (h.w < 0.5) continue;
                float w = exp2(abs(h.z - c0.z) * inv_dz) * (x == 0 && y == 0 ? 2.0 : 1.0);
                sum += h.xy * w; wsum += w;
            }
            float2 va = wsum > 1e-4 ? sum / wsum : float2(1, 1);
            bool world = cls == 1;
            float s_sh = world ? cstr.x : cstr.y, s_ao = world ? cstr.z : cstr.w;
            cf = lerp(1.0, va.x, s_sh * contact.w) * lerp(1.0, va.y, s_ao * contact.w);
            if (!world) cf = max(cf, 0.62);                       // enemy readability: characters never go dark
            else cf = max(cf, 0.35);
            float fogvis = al.Load(int3(px, 0)).a;
            cf = lerp(1.0, cf, fogvis);
            cf = lerp(cf, 1.0, saturate(m.w));                    // a glowing surface is the light
            if (dbg == 6) { o.mul = 0; o.add = float4(cf.xxx, 1); return o; }
            if (dbg == 7) { o.mul = 0; o.add = float4(world ? 1 : 0, cls == 2 ? 1 : 0, cls == 3 ? 1 : 0, 1); return o; }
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
    // Contact shadow towards the key light. The march is the same for every pixel (no per-pixel start offset: a hard hit
    // behind a jittered start stippled every shadow edge) and steps about 1.5 target pixels at a time, so thin occluders
    // are not straddled (wider steps hatched the floor beside them); a hit counts by how deep the point lies behind the
    // surface and less the further along the ray it is, so the edge is a ramp.
    float shadow = 1.0;
    if (dot(n, light_dir.xyz) > -0.1) {
        // the depth is read at whole pixels: on a surface seen at a slant that is up to a pixel's worth of depth off the
        // ray's own position, which hatched sloped floors with self-shadow; the bias carries that slope
        const float base = max(p.z * 0.004, scale * 0.02);
        const float bias = base + (abs(dx.z) + abs(dy.z)) * 1.25;
        const float2 ray_a = project_to(o3 + light_dir.xyz * (contact.y * 0.04), viewp), ray_b = project_to(o3 + light_dir.xyz * (contact.y * 0.94), viewp);
        const uint steps = (uint)clamp(ceil(length(ray_b - ray_a) / 1.5), 6.0, contact.x > 1.5 ? 48.0 : 24.0);
        float before = 1e9;                              // how far behind the scene the previous point lay (none yet)
        bool inside = false;                             // the ray went through a surface and has not come out
        for (uint i = 0; i < steps && shadow > 0.02; ++i) {
            float t = (i + 0.5) / steps;
            float3 sp = o3 + light_dir.xyz * (contact.y * t * 0.9 + contact.y * 0.04);
            float2 sq = project_to(sp, viewp);
            int2 q = int2(floor(sq + jit.xy));
            if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) break;
            float sd = dep.Load(int3(q, 0));
            if (sd <= 0.0) { before = -1e9; inside = false; continue; }
            float bz = screen.z / sd;
            float diff = sp.z - bz;
            float hit = smoothstep(bias, bias + base * 3.0, diff) * (1.0 - smoothstep(thickness * 0.6, thickness, diff));
            // a steep face (the side of a wall) takes the ray from in front to deeper than the thickness within one step:
            // the window above then caught it only on some pixels (streaks with the period of the step); a ray that was in
            // front one step ago and is behind now went through a surface, and stays inside it until it is in front again
            // (the step of the crossing itself may lie only just behind: the ramp alone left single lighter pixels)
            if (diff <= bias) inside = false;
            else if (before <= bias) inside = true;
            if (inside) hit = max(hit, smoothstep(bias, bias + base * 3.0, diff));
            before = diff;
            shadow = min(shadow, 1.0 - hit * (1.0 - 0.6 * t * t));
        }
    }
    // Ambient occlusion from the horizons round the pixel (GTAO, Jimenez et al. 2016): in each slice of the view the highest
    // surface within the reach on either side bounds the arc of sky a surface facing n still sees; the cosine-weighted arc
    // is integrated in closed form. Open ground comes out at exactly 1 (the horizons start on the surface's own plane).
    float occ = 0.0;
    const float reach = max(ext.y, 0.5);
    const float reach_px = min(reach * viewp.x / p.z * rtsize.x / screen.x, rtsize.y * 0.12);
    if (reach_px > 2.0) {
        const uint slices = contact.x > 1.5 ? 6u : 3u;
        const uint hsteps = contact.x > 1.5 ? 4u : 3u;
        const float3 V = normalize(-p);
        const float n1 = ign(float2(px) + 17.0, 0.0);
        float vis = 0.0;
        for (uint sl = 0; sl < slices; ++sl) {
            const float phi = (sl + n0) / slices * PI;
            const float2 om = float2(cos(phi), sin(phi));                    // target pixels (y down)
            const float3 d3 = float3(om.x, -om.y, 0.0);                     // the same direction in view space (y up)
            const float3 ortho = d3 - V * dot(d3, V);
            const float3 axis = normalize(cross(d3, V));
            const float3 pn = n - axis * dot(n, axis);
            const float pnl = max(length(pn), 1e-4);
            const float cn = saturate(dot(pn, V) / pnl);
            const float na = (dot(ortho, pn) >= 0.0 ? 1.0 : -1.0) * acos(cn);
            const float low0 = cos(na + 0.5 * PI), low1 = cos(na - 0.5 * PI);
            float hc0 = low0, hc1 = low1;
            for (uint st = 0; st < hsteps; ++st) {
                float t = (st + frac(n1 + sl * 0.618034)) / hsteps;
                t = t * t;                                                   // denser near the pixel
                const float2 off = om * max(reach_px * t, 1.5);
                for (int side = 0; side < 2; ++side) {
                    const int2 q = int2(floor(pos.xy + (side == 0 ? off : -off)));
                    if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) continue;
                    const float sd = dep.Load(int3(q, 0));
                    if (sd <= 0.0) continue;                                 // open sky: no horizon
                    const float3 dv = view_pos(q, sd) - p;
                    const float dl = length(dv);
                    const float w = saturate((reach - dl) / (reach * 0.6));  // fades out towards the reach
                    const float hc = dot(dv / max(dl, 1e-4), V);
                    if (side == 0) hc0 = max(hc0, lerp(low0, hc, w));
                    else hc1 = max(hc1, lerp(low1, hc, w));
                }
            }
            const float h0 = na + clamp(-acos(clamp(hc1, -1.0, 1.0)) - na, -0.5 * PI, 0.5 * PI);
            const float h1 = na + clamp(acos(clamp(hc0, -1.0, 1.0)) - na, -0.5 * PI, 0.5 * PI);
            const float sn = sin(na);
            vis += pnl * ((cn + 2.0 * h0 * sn - cos(2.0 * h0 - na)) + (cn + 2.0 * h1 * sn - cos(2.0 * h1 - na))) * 0.25;
        }
        occ = saturate(1.0 - vis / slices);
        occ = saturate((occ - 0.04) * 1.6);                 // depth-normal noise floor out, creases kept
        if (fogc.w > 0.5) occ *= 1.0 - saturate(fog_f(p.z));   // nothing to occlude inside the authored fog
    }
    float cf = lerp(1.0, shadow, cstr.y * contact.w) * (1.0 - cstr.w * contact.w * occ);
    cf = max(cf, 0.55);
    o.mul = float4(cf, cf, cf, 1);
    return o;
}
