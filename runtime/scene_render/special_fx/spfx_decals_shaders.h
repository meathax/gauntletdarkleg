#pragma once
// HLSL of the special_fx L6 element decals (owned by fxlayers_a): one oriented box per decal, the surface under it found
// from the scene depth (the gpu_fx projected-decal approach), the element atlas (assets/fx/decals.png) multiplied into the
// colour with an emissive glow (dual-source blending: result = glow + dst * mult). Only upward-facing surfaces take a
// decal (floors), so walls and characters stay clean. Macro SP_SAMPLES = MSAA sample count of the scene depth.
//
// Atlas encoding: straight packed masks, R = shade (albedo multiplier), G = emissive mask, B = tint mask, A = coverage.

namespace gdl::spfx {

inline const char* const kSpfxDecalShader = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer DecalCB : register(b0) {
    float4 vproj;      // xscale, yscale, xcenter, ycenter
    float4 scr;        // game width, game height, near, count
    float4 tgt;        // width, height, 1 / width, 1 / height
    float4 tm;         // jitter ndc xy, effect time, -
    float4 upv;        // world up in view space, -
};
struct Decal {
    float4 c;      // view centre xyz, atlas cell
    float4 ax;     // view axis x (horizontal), half extent
    float4 ay;     // view axis y (world up), half height of the projection box
    float4 az;     // view axis z (horizontal), half extent
    float4 col;    // tint rgb, opacity
    float4 prm;    // glow strength, rotation (rad), shade strength, -
    float4 gc;     // glow rgb, -
};
StructuredBuffer<Decal> decals : register(t0);
Texture2D<float4> atlas : register(t1);
#if SP_SAMPLES > 1
Texture2DMS<float> depth_tex : register(t2);
#else
Texture2D<float> depth_tex : register(t2);
#endif
SamplerState lin : register(s0);

float4 project(float3 v) {
    float sxz = v.x * vproj.x + vproj.z * v.z, syz = v.y * vproj.y + vproj.w * v.z;
    float4 p = float4(sxz * 2.0 / scr.x - v.z, syz * 2.0 / scr.y - v.z, scr.z, v.z);
    p.xy += tm.xy * p.w;
    return p;
}
struct DVs { float4 pos : SV_Position; nointerpolation uint id : TEXCOORD0; };
static const uint cube_idx[36] = {
    0, 2, 1, 1, 2, 3,  4, 5, 6, 5, 7, 6,  0, 1, 4, 1, 5, 4,  2, 6, 3, 3, 6, 7,  0, 4, 2, 2, 4, 6,  1, 3, 5, 3, 7, 5 };
DVs VSDecal(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    DVs o;
    Decal d = decals[iid];
    uint ci = cube_idx[vid];
    float3 s = float3((ci & 1u) ? 1.0 : -1.0, (ci & 4u) ? 1.0 : -1.0, (ci & 2u) ? 1.0 : -1.0);
    float3 v = d.c.xyz + d.ax.xyz * (s.x * d.ax.w) + d.ay.xyz * (s.y * d.ay.w) + d.az.xyz * (s.z * d.az.w);
    o.id = iid;
    o.pos = project(float3(v.xy, max(v.z, scr.z * 0.5)));
    return o;
}
struct DPs { float4 glow : SV_Target0; float4 mult : SV_Target1; };
// nearest surface of the pixel (per-pixel shading: with MSAA a silhouette pixel keeps the foreground, no tinted edges)
float zs_at(uint2 p) {
    float d = 0.0;
#if SP_SAMPLES > 1
    [unroll] for (uint s = 0; s < SP_SAMPLES; ++s) d = max(d, depth_tex.Load(int2(p), s));
#else
    d = depth_tex.Load(int3(p, 0));
#endif
    return d > 1e-9 ? scr.z / d : 1e30;
}
DPs PSDecal(DVs i) {
    DPs o;
    o.glow = float4(0, 0, 0, 0);
    o.mult = float4(1, 1, 1, 1);
    Decal d = decals[i.id];
    float zs = zs_at(uint2(i.pos.xy));
    bool sky = zs > 1e29;
    zs = min(zs, 1.0e6);
    float2 ndc = float2(i.pos.x * tgt.z * 2.0 - 1.0, 1.0 - i.pos.y * tgt.w * 2.0) - tm.xy;
    float3 vpos = float3(((ndc.x + 1.0) * scr.x * 0.5 - vproj.z) * zs / vproj.x, ((ndc.y + 1.0) * scr.y * 0.5 - vproj.w) * zs / vproj.y, zs);
    float3 rel = vpos - d.c.xyz;
    float3 loc = float3(dot(rel, d.ax.xyz) / d.ax.w, dot(rel, d.ay.xyz) / d.ay.w, dot(rel, d.az.xyz) / d.az.w);
    float3 n = normalize(cross(ddy(vpos), ddx(vpos)) + 1e-9);
    float2 cs = float2(cos(d.prm.y), sin(d.prm.y));
    float2 pl = float2(cs.x * loc.x - cs.y * loc.z, cs.y * loc.x + cs.x * loc.z);
    uint cell = (uint)(d.c.w + 0.5);
    float2 cell0 = float2(cell & 3u, cell >> 2) * 0.25;
    float2 uv = cell0 + (float2(pl.x, -pl.y) * 0.5 + 0.5) * 0.25;
    float2 gx = ddx(uv), gy = ddy(uv);
    if (sky || any(abs(loc) > 1.0)) discard;
    float up = dot(n, upv.xyz);
    up = (up < 0.0 ? -up : up);                 // the sign of the derivative cross product follows the screen axes
    float face = smoothstep(0.55, 0.85, up);
    float vert = 1.0 - smoothstep(0.55, 1.0, abs(loc.y));
    float edge = 1.0 - smoothstep(0.9, 1.0, max(abs(pl.x), abs(pl.y)));
    float w = face * vert * edge * d.col.a;
    if (w <= 0.003) discard;
    float2 uvc = clamp(uv, cell0 + 0.004, cell0 + 0.246);
    float4 t = atlas.SampleGrad(lin, uvc, gx, gy);
    float a = t.a * w;
    float grey = t.r;
    float3 shade = lerp(grey.xxx, d.col.rgb * t.r, t.b);
    o.mult = float4(lerp(float3(1, 1, 1), shade, a * d.prm.z), 1.0);
    o.glow = float4(d.gc.rgb * t.g * a * d.prm.x, 0.0);
    return o;
}
)HLSL";

} // namespace gdl::spfx
