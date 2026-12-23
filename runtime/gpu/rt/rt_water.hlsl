// Ray-traced water: reflection and refraction rays from the water surface (docs/scene_render.md "Surface relief and water").
// Compiled offline to DXIL (shader model 6.6, inline ray queries) by tools/gpu/rt/build_rt_water.py into rt_water_dxil.h.
//
// Input: the water surface target of the scene renderer (wave normal, view depth, coverage per pixel) and the acceleration
// structure of the frame (built by the ray-traced lighting before the translucent draws: the opaque scene, never the water).
// Output, per water pixel, two targets the water resolve reads:
//   reflection  rgb = the surface the mirrored eye ray hits, as the game lights it; a = 1 on a hit, 0 on a miss (the resolve
//               then uses the sky of the level)
//   refraction  rgb = the surface under the water the refracted eye ray hits; a = 1 on a hit, 0 on a miss (the resolve then
//               keeps the screen-space refraction of the picture behind the water)
// Everything is in the view space of the current frame, like the lighting passes.

#define RS "RootFlags(CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED), CBV(b0), SRV(t0), SRV(t1), SRV(t2), SRV(t3), " \
           "StaticSampler(s0, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_WRAP, addressV=TEXTURE_ADDRESS_WRAP), " \
           "StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, addressV=TEXTURE_ADDRESS_CLAMP)"

cbuffer WaterCb : register(b0) {
    float4 viewp;        // xscale, yscale, xcenter (incl. widescreen offset), ycenter: game pixels, y up
    float4 screen;       // game width, game height (384), near, tier
    float4 rtsize;       // target width, height, 1 / width, 1 / height
    float4 jit;          // projection jitter of this frame in pixels (x right, y down)
    float4 window;       // 3D window in target pixels: x0, y0, x1, y1
    float4 light;        // light vector as captured (the direction the light travels), intensity
    float4 shadeg;       // lit scale, lit offset, pre-lit scale, pre-lit offset
    float4 rays;         // maximum ray length, origin offset along the normal, refraction index ratio, relight_emit
    uint4 idx0;          // heap indices: water surface (SRV), relight_on, light_count, reflection (UAV)
    uint4 idx1;          // heap indices: refraction (UAV), 1 = trace refraction ray
    float4 rl0;          // relight s, p, floor, pre_scale
    float4 lpos[16];     // xyz = view-space position, w = range
    float4 lcol[16];     // rgb = color, w = intensity
};

static const uint RT_MASK_NO_TRANSLUCENT = 0xF7u;   // not a shadow ray: skip the shadow-only translucent instances (mask bit 8)
RaytracingAccelerationStructure scene : register(t0);
struct GeoRecord {
    uint vbase; uint ibase; uint tex; uint lm;
    float2 uvs; float2 lms; float4 uvx; float4 c0; float4 tint; float4 material;
};
StructuredBuffer<GeoRecord> geos : register(t1);
ByteAddressBuffer vbuf : register(t2);
ByteAddressBuffer ibuf : register(t3);
SamplerState s_wrap : register(s0);
SamplerState s_clamp : register(s1);

float2 oct_wrap(float2 v) { return (1.0 - abs(v.yx)) * select(v.xy >= 0.0, 1.0, -1.0); }
float3 oct_decode(float2 f) {
    float3 n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    float t = saturate(-n.z);
    n.xy += select(n.xy >= 0.0, -t, t);
    return normalize(n);
}
float3 view_pos(int2 px, float z) {
    float2 p = float2(px) + 0.5 - jit.xy;
    float gx = p.x * screen.x * rtsize.z, gy = screen.y - p.y * screen.y * rtsize.w;
    return float3((gx - viewp.z) * z / viewp.x, (gy - viewp.w) * z / viewp.y, z);
}

float3 vtx_pos(uint i) { return asfloat(vbuf.Load3(i * 44)); }
float2 vtx_uv(uint i) { return asfloat(vbuf.Load2(i * 44 + 12)); }
float2 vtx_uv2(uint i) { return asfloat(vbuf.Load2(i * 44 + 20)); }
float3 vtx_nrm(uint i) { return asfloat(vbuf.Load3(i * 44 + 28)); }
float vtx_shade(uint i) { return asfloat(vbuf.Load(i * 44 + 40)); }
uint3 tri_indices(GeoRecord g, uint prim) { return ibuf.Load3((g.ibase + prim * 3) * 4) + g.vbase; }
float2 bary_uv(GeoRecord g, uint3 k, float2 b) {
    float2 uv = vtx_uv(k.x) * (1.0 - b.x - b.y) + vtx_uv(k.y) * b.x + vtx_uv(k.z) * b.y;
    return (uv * g.uvx.xy + g.uvx.zw) * g.uvs;
}
bool alpha_pass(uint inst_id, uint geo, uint prim, float2 b) {
    GeoRecord g = geos[inst_id + geo];
    if (g.tex == 0) return true;
    uint3 k = tri_indices(g, prim);
    Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
    return t.SampleLevel(s_wrap, bary_uv(g, k, b), 0).a > g.c0.y;
}

// closest opaque hit along a ray (alpha-tested geometry honours its texture); false on a miss
bool closest_hit(float3 o, float3 d, float tmax, out float3 radiance) {
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = tmax;
    q.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    radiance = float3(0, 0, 0);
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return false;
    GeoRecord g = geos[q.CommittedInstanceID() + q.CommittedGeometryIndex()];
    uint3 k = tri_indices(g, q.CommittedPrimitiveIndex());
    float2 b2 = q.CommittedTriangleBarycentrics();
    float3 b = float3(1.0 - b2.x - b2.y, b2.x, b2.y);
    float3 albedo = g.tint.rgb;
    float2 uv2 = 0.0;
    if (g.tex != 0 && g.lm != 0) {
        const float4 u0 = asfloat(vbuf.Load4(k.x * 44 + 12));
        const float4 u1 = asfloat(vbuf.Load4(k.y * 44 + 12));
        const float4 u2 = asfloat(vbuf.Load4(k.z * 44 + 12));
        const float4 uv_all = u0 * b.x + u1 * b.y + u2 * b.z;
        Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
        albedo = t.SampleLevel(s_wrap, (uv_all.xy * g.uvx.xy + g.uvx.zw) * g.uvs, 2).rgb;
        uv2 = uv_all.zw * g.lms;
    } else if (g.tex != 0) {
        Texture2D t = ResourceDescriptorHeap[NonUniformResourceIndex(g.tex)];
        albedo = t.SampleLevel(s_wrap, bary_uv(g, k, b2), 2).rgb;
    } else if (g.lm != 0) {
        uv2 = (vtx_uv2(k.x) * b.x + vtx_uv2(k.y) * b.y + vtx_uv2(k.z) * b.z) * g.lms;
    }
    float3x4 xf = q.CommittedObjectToWorld3x4();
    float3 nh = vtx_nrm(k.x) * b.x + vtx_nrm(k.y) * b.y + vtx_nrm(k.z) * b.z;
    nh = dot(nh, nh) > 1e-8 ? normalize(mul((float3x3)xf, nh)) : -d;
    if (dot(nh, d) > 0.0) nh = -nh;
    float3 light_term;
    uint mode = (uint)g.c0.z;
    if (g.lm != 0) {
        Texture2D l = ResourceDescriptorHeap[NonUniformResourceIndex(g.lm)];
        light_term = l.SampleLevel(s_clamp, uv2, 0).rgb;
        if (idx0.y != 0) {
            float y = max(max(light_term.r, light_term.g), light_term.b);
            if (y > 1e-4) {
                float c = rl0.x * pow(y, rl0.y);
                float fl = y * rl0.z;
                float y2 = min(y, max(c, fl));
                light_term *= y2 / y;
            }
        }
    } else if (mode == 2 || mode == 4) {
        float sh = vtx_shade(k.x) * b.x + vtx_shade(k.y) * b.y + vtx_shade(k.z) * b.z;
        float v = mode == 4 ? sh * shadeg.z / 255.0 + shadeg.w + g.c0.x : shadeg.w + g.c0.x + shadeg.z * (1.0 - sh / 255.0);
        float lv = saturate(v / 255.0);
        if (idx0.y != 0 && g.material.w < 0.05) lv = min(lv, max(lv * rl0.w, lv * rl0.z));
        light_term = lv.xxx;
    } else if (mode == 1 || mode == 3) {
        // the directional light as the vertex shader of the scene renderer applies it (modes 1 and 3), unshadowed
        float d_l = mode == 1 ? dot(nh, float3(light.x, light.y, -light.z)) : -dot(nh, light.xyz);
        float direct = max(0.0, d_l) * shadeg.x * light.w / 255.0;
        float amb = (shadeg.y + g.c0.x) / 255.0;
        if (idx0.y != 0) amb *= max(0.35, rl0.z * 1.4);
        light_term = saturate(direct + amb).xxx;
    } else {
        light_term = (idx0.y != 0 && g.material.w < 0.05 ? 0.50 : 0.75).xxx;
    }
    // Live dynamic lights (torches, lava, fireballs, spells) illuminating reflected geometry
    if (idx0.z > 0) {
        float3 hit_p = o + d * q.CommittedRayT();
        float3 dyn = float3(0, 0, 0);
        uint lc = min(idx0.z, 16u);
        float emit_gain = rays.w > 0.0 ? rays.w : 1.0;
        for (uint li = 0; li < lc; ++li) {
            float3 to_l = lpos[li].xyz - hit_p;
            float dist2 = dot(to_l, to_l);
            float rng = lpos[li].w;
            if (dist2 < rng * rng && rng > 1e-3) {
                float dist = sqrt(max(dist2, 1e-4));
                float att = saturate(1.0 - dist / rng);
                att *= att;
                float ndl = saturate(dot(nh, to_l / dist) * 0.8 + 0.2);
                dyn += lcol[li].rgb * (lcol[li].w * att * ndl * 0.55 * emit_gain);
            }
        }
        light_term += dyn;
    }
    radiance = albedo * light_term + albedo * (g.material.w * 0.85);
    return true;
}

[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSWater(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(window.xy) + int2(id.xy);
    if (any(px >= int2(window.zw))) return;
    Texture2D<float4> surf = ResourceDescriptorHeap[idx0.x];
    RWTexture2D<float4> refl = ResourceDescriptorHeap[idx0.w];
    RWTexture2D<float4> refr = ResourceDescriptorHeap[idx1.x];
    float4 ws = surf.Load(int3(px, 0));
    if (ws.a < 0.5) return;
    const bool need_refr = idx1.y != 0u;
    if (!need_refr && ws.a < 0.5059) return;       // frosted/snow solid ice: solid_reflect returns early (w < 0.03) without reading mat_rm
    float3 n = oct_decode(ws.rg);
    float3 P = view_pos(px, ws.b);
    float3 V = normalize(-P);
    if (dot(n, V) < 0.0) n = -n;
    // the broad surface normal from the depth of the neighbouring water pixels: rays that follow every ripple hit and miss from frame to frame (flicker)
    float3 ng = n;
    {
        int2 ex = int2(1, 0), ey = int2(0, 1);
        float4 wx = surf.Load(int3(px + ex, 0)), wy = surf.Load(int3(px + ey, 0));
        if (wx.a < 0.5) { ex = -ex; wx = surf.Load(int3(px + ex, 0)); }
        if (wy.a < 0.5) { ey = -ey; wy = surf.Load(int3(px + ey, 0)); }
        if (wx.a >= 0.5 && wy.a >= 0.5) {
            float3 g = cross(view_pos(px + ey, wy.b) - P, view_pos(px + ex, wx.b) - P);
            if (dot(g, g) > 1e-12) { g = normalize(g); ng = dot(g, V) < 0.0 ? -g : g; }
        }
    }
    float3 radiance;
    // reflection: the mirrored eye ray, mostly along the broad surface (rays that go back towards the camera see nothing useful)
    float3 R = reflect(-V, normalize(lerp(ng, n, 0.30)));
    if (R.z > -0.1 && closest_hit(P + ng * rays.y, R, rays.x, radiance)) refl[px] = float4(radiance, 1.0);
    else refl[px] = float4(0, 0, 0, 0);
    // Undistorted refraction along -V already matches the rasterized, properly culled, RT-lit and fogged bed in `under`
    // (tracing closest_hit with RAY_FLAG_NONE hit unculled submerged back-faces without fog or shadows).
    if (need_refr) refr[px] = float4(0, 0, 0, 0);
}
