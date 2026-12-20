#pragma once
// Bespoke Turbo, Team Combo, Rage Aura & Power-Up 3D VFX Layer (SpfxTurboLayer, kLayerTurbo):
// Renders dark-gothic fantasy HDR 3D combat VFX in world space using two packed RGBA atlases:
//   - kStageAfterOpaque:    Depth-projected full-colour floor impact craters & etched runes (assets/fx/turbo_decals.png, 4x2, SRV 1):
//                           0 Warrior/Minotaur/Fire-Breath volcanic magma, 1 Valkyrie/Falconess glacial ice,
//                           2 Wizard/Jackal arcane pentagram, 3 Archer/Tigress sylvan vortex,
//                           4 Dwarf/Ogre/Hammer-Chop tectonic lava canyon, 5 Knight/Unicorn templar steel star,
//                           6 Sorceress/Medusa/Acid-Breath venom pool, 7 Jester/Hyena dark-carnival comic starburst.
//   - kStageAfterParticles: Up to 192 3D quads from assets/fx/turbo_vfx.png (4x4, SRV 0):
//                           directional tilted 3D weapon-slash crescents (0..3, mono 12), expanding class shockwave
//                           rings (4..8), impact supernovas & comic pops (9..11), monochrome Rage Aura floor rings (13),
//                           Team Combo dual-spiral harmonic seals (14), and crystalline power-up barrier rings (15).
// Pure renderer layer: reads SpfxFrame::turbo_sites (from TurboFxTracker); zero gameplay or guest RAM mutations;
// zero per-frame heap allocations in prepare()/record().

#include "spfx_api.h"
#include "../scene_turbo_fx.h"
#include "../scene_pso.h"
#include "spfx_particles_util.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace gdl::spfx {

namespace fxt {

inline const char* const kTurboDecalShader = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer TurboDecalCB : register(b0) {
    float4 vproj;      // xscale, yscale, xcenter, ycenter
    float4 scr;        // game width, game height, near, count
    float4 tgt;        // width, height, 1 / width, 1 / height
    float4 tm;         // jitter ndc xy, effect time, -
    float4 upv;        // world up in view space, -
};
struct TurboDecal {
    float4 c;          // view centre xyz, cell (0..7, 4x2)
    float4 ax;         // view axis x, half extent
    float4 ay;         // view axis y (world up), half height
    float4 az;         // view axis z, half extent
    float4 gc;         // glow tint rgb, opacity
    float4 prm;        // glow strength, rotation (rad), scorch strength, cool_phase
};
StructuredBuffer<TurboDecal> decals : register(t0);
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
DVs VSTurboDecal(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    DVs o;
    TurboDecal d = decals[iid];
    uint ci = cube_idx[vid];
    float3 s = float3((ci & 1u) ? 1.0 : -1.0, (ci & 4u) ? 1.0 : -1.0, (ci & 2u) ? 1.0 : -1.0);
    float3 v = d.c.xyz + d.ax.xyz * (s.x * d.ax.w) + d.ay.xyz * (s.y * d.ay.w) + d.az.xyz * (s.z * d.az.w);
    o.id = iid;
    o.pos = project(float3(v.xy, max(v.z, scr.z * 0.5)));
    return o;
}
struct DPs { float4 glow : SV_Target0; float4 mult : SV_Target1; };
float zs_at(uint2 p) {
    float d = 0.0;
#if SP_SAMPLES > 1
    [unroll] for (uint s = 0; s < SP_SAMPLES; ++s) d = max(d, depth_tex.Load(int2(p), s));
#else
    d = depth_tex.Load(int3(p, 0));
#endif
    return d > 1e-9 ? scr.z / d : 1e30;
}
DPs PSTurboDecal(DVs i) {
    DPs o;
    o.glow = float4(0, 0, 0, 0);
    o.mult = float4(1, 1, 1, 1);
    TurboDecal d = decals[i.id];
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
    uint cell = min((uint)(d.c.w + 0.5), 7u);
    float2 cell0 = float2((float)(cell & 3u) * 0.25, (float)(cell >> 2) * 0.5);
    float2 cell_sz = float2(0.25, 0.5);
    float2 uv = cell0 + (float2(pl.x, -pl.y) * 0.5 + 0.5) * cell_sz;
    float2 gx = ddx(uv), gy = ddy(uv);
    if (sky || any(abs(loc) > 1.0)) discard;
    float up = abs(dot(n, upv.xyz));
    float face = smoothstep(0.55, 0.85, up);
    float vert = 1.0 - smoothstep(0.55, 1.0, abs(loc.y));
    float r = sqrt(dot(pl, pl));
    float edge = 1.0 - smoothstep(0.82, 0.98, r);
    float w = face * vert * edge * d.gc.a;
    if (w <= 0.003) discard;
    float2 uvc = clamp(uv, cell0 + float2(0.002, 0.004), cell0 + cell_sz - float2(0.002, 0.004));
    float4 t = atlas.SampleGrad(lin, uvc, gx, gy);
    float mx = max(t.r, max(t.g, t.b));
    float mn = min(t.r, min(t.g, t.b));
    float sat = mx > 1e-4 ? (mx - mn) / mx : 0.0;
    bool bright_cell = (cell == 1u || cell == 2u || cell == 5u || cell == 7u);
    float emissive = smoothstep(0.14, 0.62, mx) * (bright_cell ? (0.64 + 0.36 * sat) : (0.45 + 0.55 * sat));
    float pulse = 1.0;
    if (cell == 0u || cell == 4u) pulse = 0.88 + 0.14 * sin(tm.z * 7.0 - r * 8.0);        // molten magma breath
    else if (cell == 1u || cell == 5u) pulse = 0.92 + 0.10 * sin(tm.z * 9.0 + r * 11.0);  // glacial / steel glint
    else if (cell == 2u || cell == 3u) pulse = 0.90 + 0.12 * sin(tm.z * 6.0 - r * 7.0);   // arcane / sylvan pulse
    else if (cell == 6u) pulse = 0.88 + 0.14 * sin(tm.z * 5.2 + r * 10.0);                // bubbling venom sheen
    else if (cell == 7u) pulse = 0.95 + 0.06 * sin(tm.z * 11.0);                          // crisp cel-pop graphic
    float scorch = saturate(t.a - emissive * 0.52) * d.prm.z * w;
    float3 dark_tint = cell == 6u ? float3(0.05, 0.13, 0.05) : cell == 3u ? float3(0.06, 0.11, 0.07) : float3(0.08, 0.06, 0.05);
    o.mult = float4(lerp(float3(1, 1, 1), dark_tint, scorch), 1.0);
    o.glow = float4(t.rgb * d.gc.rgb * (emissive * w * d.prm.x * pulse), 0.0);
    return o;
}
)HLSL";

inline const char* const kTurboQuadShader = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer TurboQuadCB : register(b0) {
    float4 vproj;      // xscale, yscale, xcenter, ycenter
    float4 scr;        // game width, game height, near, count
    float4 tgt;        // width, height, 1 / width, 1 / height
    float4 tm;         // jitter ndc xy, effect time, -
};
struct TurboQuad {
    float4 c;          // view centre xyz, atlas cell (0..15, 4x4)
    float4 u_axis;     // view space right basis xyz, half_w
    float4 v_axis;     // view space forward/up basis xyz, half_h
    float4 col;        // hdr tint rgb, opacity
    float4 prm;        // rotation (rad), soft_band (<0 ground disc, >0 3D/billboard), is_monochrome, shimmer_phase
};
StructuredBuffer<TurboQuad> quads : register(t0);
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
struct QVs {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
    float2 loc : TEXCOORD1;
    float  vz  : TEXCOORD2;
    nointerpolation uint id : TEXCOORD3;
};
static const float2 qv[6] = {
    float2(-1, -1), float2(-1, 1), float2(1, 1),
    float2(-1, -1), float2(1, 1),  float2(1, -1)
};
QVs VSTurboQuad(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    QVs o;
    TurboQuad q = quads[iid];
    float2 p = qv[vid];
    float cs = cos(q.prm.x), sn = sin(q.prm.x);
    float2 rp = float2(cs * p.x - sn * p.y, sn * p.x + cs * p.y);
    float3 v = q.c.xyz + q.u_axis.xyz * (rp.x * q.u_axis.w) + q.v_axis.xyz * (rp.y * q.v_axis.w);
    uint cell = min((uint)(q.c.w + 0.5), 15u);
    float2 cell0 = float2((float)(cell & 3u), (float)(cell >> 2)) * 0.25;
    float2 u01 = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    o.uv = cell0 + clamp(u01, 0.008, 0.992) * 0.25;
    o.loc = p;
    o.vz = max(v.z, scr.z * 0.5);
    o.id = iid;
    o.pos = project(float3(v.xy, o.vz));
    return o;
}
float zs_at(uint2 p) {
    float d = 0.0;
#if SP_SAMPLES > 1
    [unroll] for (uint s = 0; s < SP_SAMPLES; ++s) d = max(d, depth_tex.Load(int2(p), s));
#else
    d = depth_tex.Load(int3(p, 0));
#endif
    return d > 1e-9 ? scr.z / d : 1e30;
}
float3 eval_turbo_quad(QVs i, out float cov) {
    TurboQuad q = quads[i.id];
    float4 t = atlas.Sample(lin, i.uv);
    float zs = zs_at(uint2(i.pos.xy));
    float band = q.prm.y;
    float soft = 1.0;
    if (band < 0.0) {
        // Ground-aligned disc / shockwave / aura seal: gentle slope tolerance, cleanly occluded by walls
        soft = saturate((zs - (i.vz - 1.35)) / max(-band, 0.25));
    } else if (band > 0.0) {
        // Elevated 3D weapon-slash wave, upright breath cone, or camera-facing supernova flare
        soft = saturate((zs - (i.vz - 0.55)) / max(band, 0.25));
    }
    float3 rgb;
    if (q.prm.z > 0.5) {
        // Monochrome Row-3 cells (12 slash, 13 rage aura, 14 combo seal, 15 barrier): exact character / twin tint
        float lum_c = pow(saturate(max(t.r, max(t.g, t.b))), 0.85);
        float ang = atan2(i.loc.y, i.loc.x);
        float shimmer = 0.86 + 0.20 * sin(ang * 4.0 + q.prm.w * 4.5) * smoothstep(0.15, 0.88, length(i.loc));
        rgb = q.col.rgb * (lum_c * shimmer);
        cov = saturate(lum_c * q.col.a * soft);
    } else {
        // Full-colour painted slash crescents, elemental rings, core novas & dark-carnival comic bursts
        rgb = t.rgb * q.col.rgb;
        cov = saturate(t.a * q.col.a * soft);
    }
    return rgb * (q.col.a * soft);
}
float4 PSTurboQuad(QVs i) : SV_Target {
    float cov = 0.0;
    float3 c = eval_turbo_quad(i, cov);
    if (cov <= 0.002) discard;
    return float4(c, 0.0);
}
float4 PSTurboMask(QVs i) : SV_Target {
    float cov = 0.0;
    float3 c = eval_turbo_quad(i, cov);
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    float m = saturate(max(cov * 0.65, l * 0.85));
    if (m <= 0.01) discard;
    return float4(m, 0.0, 0.0, 1.0);
}
)HLSL";

struct TurboDecalGpu { float c[4], ax[4], ay[4], az[4], gc[4], prm[4]; };
static_assert(sizeof(TurboDecalGpu) == 96);
struct TurboDecalCB { float vproj[4], scr[4], tgt[4], tm[4], upv[4]; };

struct TurboQuadGpu { float c[4], u_axis[4], v_axis[4], col[4], prm[4]; };
static_assert(sizeof(TurboQuadGpu) == 80);
struct TurboQuadCB { float vproj[4], scr[4], tgt[4], tm[4]; };

class TurboLayer final : public SpfxLayer {
public:
    static constexpr size_t kMaxQuads = 192u;
    static constexpr size_t kMaxDecals = 20u;

    const char* name() const override { return "turbo"; }
    SpfxLayerId id() const override { return kLayerTurbo; }
    uint32_t stages() const override { return kStageAfterOpaque | kStageAfterParticles; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device;
        dev_->AddRef();
        quality_ = ic.quality;
        try {
            const uint32_t vfx_sz = quality_ ? 2048u : 1024u;
            const uint32_t dec_sz = quality_ ? 2048u : 1024u;
            has_vfx_ = vfx_atlas_.load(dev_, "turbo_vfx.png", vfx_sz);
            has_decals_ = decal_atlas_.load(dev_, "turbo_decals.png", dec_sz);
            if (!has_vfx_ && !has_decals_) {
                std::fprintf(stderr, "special_fx turbo: assets/fx/turbo_vfx.png and turbo_decals.png not found\n");
                release();
                return false;
            }
            D3D12_DESCRIPTOR_RANGE r[2]{};
            r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[0].NumDescriptors = 1; r[0].BaseShaderRegister = 1;
            r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[1].NumDescriptors = 1; r[1].BaseShaderRegister = 2;
            D3D12_ROOT_PARAMETER p[4]{};
            p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
            p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[1].Descriptor.ShaderRegister = 0;
            for (int k = 0; k < 2; ++k) {
                p[2 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                p[2 + k].DescriptorTable.NumDescriptorRanges = 1;
                p[2 + k].DescriptorTable.pDescriptorRanges = &r[k];
                p[2 + k].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }
            D3D12_STATIC_SAMPLER_DESC s{};
            s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = 0; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            D3D12_ROOT_SIGNATURE_DESC rd{};
            rd.NumParameters = 4; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &s;
            root_ = fxa::serialize_root(dev_, rd, "special fx turbo root signature");

            const std::string cache = ic.shader_cache_dir ? ic.shader_cache_dir : "";
            if (has_decals_) {
                ID3DBlob* vs = fxa::compile(kTurboDecalShader, "spfx_tdec", "VSTurboDecal", "vs_5_0", ic.msaa, cache);
                ID3DBlob* ps = fxa::compile(kTurboDecalShader, "spfx_tdec", "PSTurboDecal", "ps_5_0", ic.msaa, cache);
                D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
                d.pRootSignature = root_;
                d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
                d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
                D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
                b.BlendEnable = TRUE;
                b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_SRC1_COLOR;
                b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
                b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
                d.SampleMask = ~0u;
                d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                d.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT;
                d.RasterizerState.DepthClipEnable = FALSE;
                d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                d.NumRenderTargets = 1;
                d.RTVFormats[0] = ic.colour_format;
                d.SampleDesc.Count = ic.msaa;
                const HRESULT hr = gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_decal_));
                vs->Release(); ps->Release();
                fxa::check(hr, "turbo decal pipeline");
            }
            if (has_vfx_) {
                ID3DBlob* vs = fxa::compile(kTurboQuadShader, "spfx_tquad", "VSTurboQuad", "vs_5_0", ic.msaa, cache);
                ID3DBlob* ps = fxa::compile(kTurboQuadShader, "spfx_tquad", "PSTurboQuad", "ps_5_0", ic.msaa, cache);
                ID3DBlob* pm = fxa::compile(kTurboQuadShader, "spfx_tquad", "PSTurboMask", "ps_5_0", 1, cache);
                auto make_q = [&](ID3DBlob* psh, DXGI_FORMAT fmt, unsigned msaa, bool mask_blend) {
                    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
                    d.pRootSignature = root_;
                    d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
                    d.PS = {psh->GetBufferPointer(), psh->GetBufferSize()};
                    D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
                    b.BlendEnable = TRUE;
                    b.BlendOp = mask_blend ? D3D12_BLEND_OP_MAX : D3D12_BLEND_OP_ADD;
                    b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                    b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_ONE;
                    b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
                    b.RenderTargetWriteMask = mask_blend ? D3D12_COLOR_WRITE_ENABLE_RED
                        : (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE);
                    d.SampleMask = ~0u;
                    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                    d.RasterizerState.DepthClipEnable = FALSE;
                    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                    d.NumRenderTargets = 1;
                    d.RTVFormats[0] = fmt;
                    d.SampleDesc.Count = std::max(1u, msaa);
                    ID3D12PipelineState* pso = nullptr;
                    fxa::check(gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), "turbo quad pipeline");
                    return pso;
                };
                pso_quad_ = make_q(ps, ic.colour_format, ic.msaa, false);
                pso_mask_ = make_q(pm, ic.mask_format, 1u, true);
                vs->Release(); ps->Release(); pm->Release();
            }
            timer_dec_.init(dev_);
            timer_vfx_.init(dev_);
            decals_.reserve(kMaxDecals + 4u);
            decal_gpu_.reserve(kMaxDecals + 4u);
            quad_gpu_.reserve(kMaxQuads);
        } catch (...) { release(); throw; }
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        float dt = f.dt;
        if (!(dt > 0.0f) && fxa::test_dt() > 0.0f) dt = fxa::test_dt();
        if (last_gtime_ > -1e8f && (f.game_time < last_gtime_ - 0.5f || f.game_time - last_gtime_ > 2.0f)) {
            decals_.clear();
            seen_count_ = 0;
            pulse_count_ = 0;
        }
        last_gtime_ = f.game_time;
        time_ += dt;
        ++frames_;

        const uint32_t site_count = std::min<uint32_t>(f.turbo_site_count, 24u);
        decal_gpu_.clear();
        quad_gpu_.clear();
        if (site_count == 0u && decals_.empty()) return;

        using gdl::scene_render::TurboKind;
        using gdl::scene_render::turbo_char_style;

        // ---- 1. Persistent full-colour floor impact craters & etched class sigils (4x2 turbo_decals.png)
        if (has_decals_) {
            for (uint32_t i = 0; i < site_count; ++i) {
                const auto& s = f.turbo_sites[i];
                const auto kind = static_cast<TurboKind>(s.kind);
                const auto& st = turbo_char_style(s.char_kind);

                uint8_t cell = st.decal_cell & 7u;
                float half = 0.0f;
                float life = 6.5f;
                float hdr_peak = 1.15f;
                float fwd_ofs = 0.0f;

                if (kind == TurboKind::TurboA) {
                    half = std::clamp(3.8f * st.scale, 3.4f, 5.0f);
                    life = 5.0f;
                    hdr_peak = 1.18f;
                    fwd_ofs = 1.6f;
                } else if (kind == TurboKind::TurboB) {
                    half = std::clamp(6.4f * st.scale, 5.6f, 8.0f);
                    life = 7.0f;
                    hdr_peak = 1.32f;
                    fwd_ofs = 1.8f;
                } else if (kind == TurboKind::TurboC) {
                    half = std::clamp(9.4f * st.scale, 8.4f, 11.8f);
                    life = 9.5f;
                    hdr_peak = 1.44f;
                } else if (kind == TurboKind::ComboFinisher) {
                    half = std::clamp(9.0f * st.scale, 8.0f, 11.2f);
                    life = 9.0f;
                    hdr_peak = 1.42f;
                } else if (kind == TurboKind::HammerChop) {
                    cell = 4u; // Dwarf colossal tectonic lava canyon crater
                    half = 7.8f;
                    life = 8.0f;
                    hdr_peak = 1.42f;
                    fwd_ofs = 2.6f;
                } else if (kind == TurboKind::BreathFire) {
                    cell = 0u; // Volcanic magma scorch
                    half = 5.0f;
                    life = 6.5f;
                    hdr_peak = 1.26f;
                    fwd_ofs = 3.8f;
                } else if (kind == TurboKind::BreathAcid) {
                    cell = 6u; // Corrosive emerald-violet acid pool
                    half = 5.0f;
                    life = 7.5f;
                    hdr_peak = 1.28f;
                    fwd_ofs = 3.8f;
                } else if (kind == TurboKind::BreathElec) {
                    cell = 5u; // Radiant steel-blue lightning impact mark
                    half = 4.6f;
                    life = 5.5f;
                    hdr_peak = 1.28f;
                    fwd_ofs = 3.8f;
                } else {
                    continue;
                }

                const bool fresh_key = mark_seen_decal(s.key);
                if (!fresh_key && !s.onset) continue;

                const float fx = std::sin(s.heading), fz = std::cos(s.heading);
                const float dx_w = s.feet[0] + fx * fwd_ofs;
                const float dy_w = s.feet[1];
                const float dz_w = s.feet[2] + fz * fwd_ofs;

                bool dup = false;
                for (const LiveDecal& ld : decals_) {
                    if (ld.cell == cell && time_ - ld.born < 0.55f) {
                        const float ex = ld.pos[0] - dx_w, ez = ld.pos[2] - dz_w;
                        if (ex * ex + ez * ez < 12.0f) { dup = true; break; }
                    }
                }
                if (dup) continue;

                LiveDecal ld;
                ld.pos[0] = dx_w; ld.pos[1] = dy_w; ld.pos[2] = dz_w;
                ld.half = (f.adapt.decals < 1.0f) ? (half * f.adapt.decals) : half;
                ld.height = 5.6f;
                ld.cell = cell;
                ld.hdr_peak = hdr_peak;
                ld.born = time_ - std::min(s.age, 1.5f);
                ld.life = life;
                ld.rot = s.heading + static_cast<float>(fxa::hash32(s.key) % 6283u) * 0.001f;
                ld.spin = (cell == 2u) ? 0.14f : (cell == 3u) ? -0.10f : 0.0f;
                // Preserve crisp painted art for base classes; weave subtle twin signature hue for alter-ego twins
                if (st.is_twin && kind != TurboKind::HammerChop && kind != TurboKind::BreathFire &&
                    kind != TurboKind::BreathAcid && kind != TurboKind::BreathElec) {
                    for (int k = 0; k < 3; ++k) ld.tint[k] = 0.64f + 0.36f * st.primary_rgb[k];
                } else {
                    ld.tint[0] = ld.tint[1] = ld.tint[2] = 1.0f;
                }
                if (decals_.size() >= kMaxDecals) decals_.erase(decals_.begin());
                decals_.push_back(ld);
            }

            if ((frames_ & 63u) == 0u) prune_seen_decals();
            decals_.erase(std::remove_if(decals_.begin(), decals_.end(),
                                         [&](const LiveDecal& ld) { return time_ - ld.born > ld.life; }),
                          decals_.end());
        }

        // View basis of world axes
        float ax_v[3] = {v.view[0][0], v.view[1][0], v.view[2][0]};
        float ay_v[3] = {v.view[0][1], v.view[1][1], v.view[2][1]};
        float az_v[3] = {v.view[0][2], v.view[1][2], v.view[2][2]};
        normalise(ax_v); normalise(ay_v); normalise(az_v);

        // Build GPU decal instances
        for (const LiveDecal& ld : decals_) {
            const float age = std::max(0.0f, time_ - ld.born);
            const float in = std::clamp((age + 0.04f) / 0.12f, 0.0f, 1.0f);
            const float out0 = 0.56f * ld.life;
            const float out = age > out0 ? (1.0f - std::clamp((age - out0) / std::max(ld.life - out0, 0.1f), 0.0f, 1.0f)) : 1.0f;
            const float op = in * out * out;
            if (op <= 0.004f) continue;

            TurboDecalGpu g{};
            to_view(v, ld.pos, g.c);
            g.c[3] = static_cast<float>(ld.cell);
            for (int k = 0; k < 3; ++k) { g.ax[k] = ax_v[k]; g.ay[k] = ay_v[k]; g.az[k] = az_v[k]; }
            const float grow = 0.72f + 0.28f * std::clamp(age / 0.20f, 0.0f, 1.0f);
            g.ax[3] = ld.half * grow; g.ay[3] = ld.height; g.az[3] = ld.half * grow;
            g.gc[0] = ld.tint[0]; g.gc[1] = ld.tint[1]; g.gc[2] = ld.tint[2]; g.gc[3] = op;
            const float cool = std::exp(-age / 2.8f);
            g.prm[0] = std::clamp(ld.hdr_peak * (0.42f + 0.58f * cool) * (quality_ ? 1.06f : 1.0f), 0.0f, 1.52f);
            g.prm[1] = ld.rot + age * ld.spin;
            // Disable dark scorch on Valkyrie Ice (1), Wizard Arcane (2), Knight Steel (5), and Jester Comic (7)
            const bool no_scorch = (ld.cell == 1u || ld.cell == 2u || ld.cell == 5u || ld.cell == 7u);
            g.prm[2] = no_scorch ? 0.0f : (ld.cell == 3u ? 0.28f : (ld.cell == 4u ? 0.95f : 0.90f));
            g.prm[3] = cool;
            decal_gpu_.push_back(g);
        }

        decal_cb_ = TurboDecalCB{};
        std::memcpy(decal_cb_.vproj, v.vproj, 16);
        decal_cb_.scr[0] = v.game_w; decal_cb_.scr[1] = v.game_h; decal_cb_.scr[2] = v.near_z; decal_cb_.scr[3] = static_cast<float>(decal_gpu_.size());
        decal_cb_.tgt[0] = static_cast<float>(v.width); decal_cb_.tgt[1] = static_cast<float>(v.height);
        decal_cb_.tgt[2] = 1.0f / std::max(1u, v.width); decal_cb_.tgt[3] = 1.0f / std::max(1u, v.height);
        decal_cb_.tm[0] = v.jitter[0]; decal_cb_.tm[1] = v.jitter[1]; decal_cb_.tm[2] = time_;
        for (int k = 0; k < 3; ++k) decal_cb_.upv[k] = ay_v[k];

        // ---- 2. 3D World-Space Slashes, Shockwave Rings, Seals, Breath Cones & Core Novas (up to 192 quads)
        if (has_vfx_) {
            const float cam_r[3] = {1.0f, 0.0f, 0.0f};
            const float cam_u[3] = {0.0f, 1.0f, 0.0f};
            const float hdr_k = quality_ ? 1.07f : 1.0f;

            auto push_ground = [&](const float wpos[3], uint8_t cell, float rad, float rot,
                                   const float rgb[3], float op, bool mono, float shimmer) {
                if (op <= 0.005f || rad <= 0.05f || quad_gpu_.size() >= kMaxQuads) return;
                TurboQuadGpu q{};
                to_view(v, wpos, q.c);
                if (q.c[2] <= v.near_z * 1.1f) return;
                q.c[3] = static_cast<float>(cell);
                for (int k = 0; k < 3; ++k) { q.u_axis[k] = ax_v[k]; q.v_axis[k] = az_v[k]; }
                q.u_axis[3] = rad; q.v_axis[3] = rad;
                q.col[0] = rgb[0]; q.col[1] = rgb[1]; q.col[2] = rgb[2]; q.col[3] = op;
                q.prm[0] = rot; q.prm[1] = -2.2f; q.prm[2] = mono ? 1.0f : 0.0f; q.prm[3] = shimmer;
                quad_gpu_.push_back(q);
            };

            auto push_oriented = [&](const float wpos[3], const float u_w[3], const float v_w[3],
                                     float half_w, float half_h, float rot, uint8_t cell,
                                     const float rgb[3], float op, bool mono, float soft_band, float shimmer) {
                if (op <= 0.005f || half_w <= 0.05f || half_h <= 0.05f || quad_gpu_.size() >= kMaxQuads) return;
                TurboQuadGpu q{};
                to_view(v, wpos, q.c);
                if (q.c[2] <= v.near_z * 1.1f) return;
                float uv[3], vv[3];
                dir_to_view(v, u_w, uv);
                dir_to_view(v, v_w, vv);
                normalise(uv);
                normalise(vv);
                q.c[3] = static_cast<float>(cell);
                for (int k = 0; k < 3; ++k) { q.u_axis[k] = uv[k]; q.v_axis[k] = vv[k]; }
                q.u_axis[3] = half_w; q.v_axis[3] = half_h;
                q.col[0] = rgb[0]; q.col[1] = rgb[1]; q.col[2] = rgb[2]; q.col[3] = op;
                q.prm[0] = rot; q.prm[1] = soft_band; q.prm[2] = mono ? 1.0f : 0.0f; q.prm[3] = shimmer;
                quad_gpu_.push_back(q);
            };

            // Directional 3D tilted weapon-slash crescent oriented along hero heading (+v_w = crescent front arc)
            auto push_slash = [&](const float wpos[3], float heading, float roll_rad, float pitch_rad,
                                  float rad_w, float rad_h, float sweep_rot, uint8_t cell,
                                  const float rgb[3], float op, bool mono, float shimmer) {
                const float fx = std::sin(heading), fz = std::cos(heading);
                const float rx = std::cos(heading), rz = -std::sin(heading);
                const float cr = std::cos(roll_rad), sr = std::sin(roll_rad);
                const float cp = std::cos(pitch_rad), sp = std::sin(pitch_rad);
                const float u_w[3] = {rx * cr, sr, rz * cr};
                const float v_w[3] = {fx * cp, sp, fz * cp};
                push_oriented(wpos, u_w, v_w, rad_w, rad_h, sweep_rot, cell, rgb, op, mono, 1.6f, shimmer);
            };

            // Upright 3D ring perpendicular to heading (marching energy cones for Breaths, Super Shot & Gauntlets)
            auto push_upright_ring = [&](const float wpos[3], float heading, float rad_w, float rad_h, float rot,
                                         uint8_t cell, const float rgb[3], float op, bool mono, float shimmer) {
                const float rx = std::cos(heading), rz = -std::sin(heading);
                const float u_w[3] = {rx, 0.0f, rz};
                const float v_w[3] = {0.0f, 1.0f, 0.0f};
                push_oriented(wpos, u_w, v_w, rad_w, rad_h, rot, cell, rgb, op, mono, 1.4f, shimmer);
            };

            auto push_billboard = [&](const float wpos[3], uint8_t cell, float rad, float rot,
                                      const float rgb[3], float op, bool mono, float soft_band) {
                if (op <= 0.005f || rad <= 0.05f || quad_gpu_.size() >= kMaxQuads) return;
                TurboQuadGpu q{};
                to_view(v, wpos, q.c);
                if (q.c[2] <= v.near_z * 1.1f) return;
                q.c[3] = static_cast<float>(cell);
                for (int k = 0; k < 3; ++k) { q.u_axis[k] = cam_r[k]; q.v_axis[k] = cam_u[k]; }
                q.u_axis[3] = rad; q.v_axis[3] = rad;
                q.col[0] = rgb[0]; q.col[1] = rgb[1]; q.col[2] = rgb[2]; q.col[3] = op;
                q.prm[0] = rot; q.prm[1] = soft_band; q.prm[2] = mono ? 1.0f : 0.0f; q.prm[3] = time_;
                quad_gpu_.push_back(q);
            };

            // Expire finished onset pulses (Rage threshold crossings & Shield hits)
            prune_pulses();

            for (uint32_t i = 0; i < site_count; ++i) {
                const auto& s = f.turbo_sites[i];
                const auto kind = static_cast<TurboKind>(s.kind);
                const auto& st = turbo_char_style(s.char_kind);
                const float age = s.age;
                const float anim_t = (time_ > 0.0f) ? time_ : age;
                const float inten = s.intensity;
                const float fx = std::sin(s.heading), fz = std::cos(s.heading);

                const float ground_lo[3] = {s.feet[0], s.feet[1] + 0.18f, s.feet[2]};
                const float ground_mid[3] = {s.feet[0], s.feet[1] + 0.42f, s.feet[2]};
                const float torso[3] = {s.pos[0], std::max(s.pos[1], s.feet[1] + 2.2f), s.pos[2]};

                // Balanced dark-gothic HDR palettes (rich colour saturation, razor-sharp craters & rings, never flat-white clip)
                float prim_hdr[3], acc_hdr[3], twin_hdr[3], core_hdr[3], paint_hdr[3], nova_hdr[3];
                for (int k = 0; k < 3; ++k) {
                    prim_hdr[k]  = st.primary_rgb[k] * (1.34f * hdr_k);
                    acc_hdr[k]   = st.accent_rgb[k]  * (1.26f * hdr_k);
                    twin_hdr[k]  = st.twin_rgb[k]    * (1.32f * hdr_k);
                    core_hdr[k]  = st.core_rgb[k]    * (1.36f * hdr_k);
                    // Painted cells keep rich art colour; alter-ego twins blend their distinct twin hue cleanly
                    paint_hdr[k] = (st.is_twin ? (0.56f + 0.72f * st.primary_rgb[k]) : 1.30f) * hdr_k;
                    nova_hdr[k]  = (st.is_twin ? (0.60f + 0.72f * st.core_rgb[k]) : 1.36f) * hdr_k;
                }
                const bool slash_mono = (st.slash_cell >= 12u);

                switch (kind) {
                    case TurboKind::TurboA: {
                        // Forward-sweeping 3D weapon-slash crescent + monochrome razor accent + compact shockwave + hit flash
                        const float t = std::clamp(age / 0.46f, 0.0f, 1.0f);
                        const float ease = 1.0f - (1.0f - t) * (1.0f - t);
                        const float a_in = std::clamp((age + 0.02f) / 0.05f, 0.0f, 1.0f);
                        const float a_out = std::pow(1.0f - t, 1.15f);
                        const bool is_athrow = (s.radius > 7.0f);
                        const float fwd = is_athrow ? (1.8f + ease * 10.5f) : (1.5f + ease * 2.4f);
                        const float spos[3] = {torso[0] + fx * fwd, torso[1] + 0.25f, torso[2] + fz * fwd};
                        const float sweep = -0.68f + 1.36f * ease;
                        const float rad = (is_athrow ? 3.8f : 4.2f) * st.scale * (0.72f + 0.42f * ease);
                        push_slash(spos, s.heading, 0.24f, 0.08f, rad, rad * 0.92f, sweep,
                                   st.slash_cell, slash_mono ? prim_hdr : paint_hdr, a_in * a_out * 0.90f * inten, slash_mono, time_);
                        // Secondary monochrome crisp highlight slash
                        push_slash(spos, s.heading, -0.18f, 0.12f, rad * 0.94f, rad * 0.86f, sweep - 0.18f,
                                   12u, acc_hdr, a_in * a_out * 0.68f * inten, true, time_ + 0.7f);
                        // Alter-ego twin counter-tinted slash ribbon
                        if (st.is_twin) {
                            const float tw_pos[3] = {spos[0], spos[1] + 0.35f, spos[2]};
                            push_slash(tw_pos, s.heading, -0.32f, -0.06f, rad * 1.12f, rad * 0.96f, -sweep * 0.85f,
                                       12u, twin_hdr, a_in * a_out * 0.62f * inten, true, time_ + 1.6f);
                        }
                        // Compact expanding class shockwave ring
                        const float r_rad = (2.0f + 4.4f * ease) * st.scale;
                        push_ground(ground_mid, st.ring_cell, r_rad, s.heading + age * st.spin_rate * 1.4f,
                                    paint_hdr, a_in * a_out * 0.78f * inten, false, time_);
                        // Sharp initial hit-flash nova
                        if (age < 0.28f) {
                            const float nt = age / 0.28f;
                            push_billboard(spos, st.nova_cell, (2.2f + 1.8f * nt) * st.scale, age * 2.0f,
                                           nova_hdr, (1.0f - nt) * 0.76f * inten, false, 1.6f);
                        }
                        break;
                    }

                    case TurboKind::TurboB: {
                        // Wide dual-layer 3D sweeping weapon-slash wave + strong expanding class ring + glowing inner aura seal
                        const float t = std::clamp(age / 0.85f, 0.0f, 1.0f);
                        const float ease = 1.0f - (1.0f - t) * (1.0f - t);
                        const float b_in = std::clamp((age + 0.02f) / 0.06f, 0.0f, 1.0f);
                        const float b_out = std::pow(1.0f - t, 1.10f);
                        for (int w = 0; w < 2; ++w) {
                            const float wa = age - static_cast<float>(w) * 0.07f;
                            const float wlife = 0.68f;
                            if (wa < 0.0f || wa > wlife) continue;
                            const float wt = wa / wlife;
                            const float we = 1.0f - (1.0f - wt) * (1.0f - wt);
                            const float fwd = 1.6f + we * 3.8f;
                            const float spos[3] = {torso[0] + fx * fwd, torso[1] + 0.15f + 0.45f * static_cast<float>(w), torso[2] + fz * fwd};
                            const float sw = (w == 0 ? -0.82f + 1.64f * we : 0.72f - 1.44f * we);
                            const float roll = (w == 0 ? 0.28f : -0.26f);
                            const float rad = (5.4f + 3.4f * we) * st.scale;
                            const uint8_t c_use = (w == 0) ? st.slash_cell : 12u;
                            const bool mono = (c_use >= 12u);
                            const float* col = (w == 0) ? (mono ? prim_hdr : paint_hdr) : (st.is_twin ? twin_hdr : acc_hdr);
                            push_slash(spos, s.heading, roll, 0.06f, rad, rad * 0.90f, sw,
                                       c_use, col, std::clamp((wa + 0.02f) / 0.05f, 0.0f, 1.0f) * std::pow(1.0f - wt, 1.15f) * (w == 0 ? 0.92f : 0.72f) * inten,
                                       mono, time_ + static_cast<float>(w) * 1.1f);
                        }
                        // Strong expanding class shockwave ring
                        const float ring_r = (2.8f + 8.6f * ease) * st.scale;
                        push_ground(ground_mid, st.ring_cell, ring_r, s.heading + age * st.spin_rate * 1.6f,
                                    paint_hdr, b_in * b_out * 0.88f * inten, false, time_);
                        // Glowing inner rotating aura seal
                        const float seal_r = (4.2f + 1.8f * ease) * st.scale;
                        push_ground(ground_lo, 13u, seal_r, s.heading + age * st.spin_rate * 1.2f,
                                    prim_hdr, b_in * b_out * 0.78f * inten, true, time_);
                        // Twin harmonic counter-rotating outer ring (alter-ego twins 8..15)
                        if (st.is_twin) {
                            const float tw_pos[3] = {s.feet[0], s.feet[1] + 0.30f, s.feet[2]};
                            push_ground(tw_pos, 13u, seal_r * 1.28f, s.heading - age * st.spin_rate * 1.45f + 0.785f,
                                        twin_hdr, b_in * b_out * 0.68f * inten, true, time_ + 1.9f);
                        }
                        // Punchy impact nova
                        if (age < 0.42f) {
                            const float nt = age / 0.42f;
                            push_billboard(torso, st.nova_cell, (3.2f + 2.8f * std::sqrt(nt)) * st.scale, age * 1.5f,
                                           nova_hdr, (1.0f - nt) * 0.80f * inten, false, 1.8f);
                        }
                        break;
                    }

                    case TurboKind::TurboC: {
                        // ULTIMATE! Massive double 3D weapon-slash waves + twin staggered full-arena shockwave rings
                        // + rotating base/twin double harmonic ground seal + blazing supernova (or dark-carnival comic starburst!)
                        const float c_life = 1.55f;
                        const float t = std::clamp(age / c_life, 0.0f, 1.0f);
                        const float c_in = std::clamp((age + 0.02f) / 0.08f, 0.0f, 1.0f);
                        const float c_out = std::pow(1.0f - t, 1.15f);

                        // 1. Massive sweeping double 3D slash waves (or comic starburst burst arcs for Jester/Hyena)
                        if (!st.is_cartoon) {
                            for (int w = 0; w < 2; ++w) {
                                const float wa = age - static_cast<float>(w) * 0.11f;
                                const float wlife = 0.85f;
                                if (wa < 0.0f || wa > wlife) continue;
                                const float wt = wa / wlife;
                                const float we = 1.0f - (1.0f - wt) * (1.0f - wt);
                                const float fwd = 1.8f + we * 4.4f;
                                const float spos[3] = {torso[0] + fx * fwd, torso[1] + 0.35f + 0.65f * static_cast<float>(w), torso[2] + fz * fwd};
                                const float sw = (w == 0 ? -1.05f + 2.10f * we : 0.95f - 1.90f * we);
                                const float roll = (w == 0 ? 0.32f : -0.30f);
                                const float rad = (7.2f + 5.8f * we) * st.scale;
                                const uint8_t c_use = (w == 0) ? st.slash_cell : 12u;
                                const bool mono = (c_use >= 12u);
                                const float* col = (w == 0) ? (mono ? prim_hdr : paint_hdr) : (st.is_twin ? twin_hdr : acc_hdr);
                                const float w_op = std::clamp((wa + 0.02f) / 0.06f, 0.0f, 1.0f) * std::pow(1.0f - wt, 1.15f) * (w == 0 ? 0.94f : 0.76f) * inten;
                                push_slash(spos, s.heading, roll, 0.08f, rad, rad * 0.92f, sw, c_use, col, w_op, mono, time_ + static_cast<float>(w));
                            }
                        } else {
                            // Jester & Hyena: bold stylised dark-carnival comic starburst & cel-pop crescents (NO realistic fire!)
                            const float cw_life = 0.82f;
                            if (age < cw_life) {
                                const float wt = age / cw_life;
                                const float we = 1.0f - (1.0f - wt) * (1.0f - wt);
                                const float rad = (6.4f + 5.6f * we) * st.scale;
                                const float spos[3] = {torso[0] + fx * 2.2f, torso[1] + 0.45f, torso[2] + fz * 2.2f};
                                push_slash(spos, s.heading, 0.22f, 0.05f, rad, rad * 0.88f, -0.95f + 1.90f * we,
                                           12u, prim_hdr, (1.0f - wt) * 0.88f * inten, true, time_);
                                push_slash(spos, s.heading, -0.24f, 0.10f, rad * 0.92f, rad * 0.85f, 0.85f - 1.70f * we,
                                           12u, st.is_twin ? twin_hdr : acc_hdr, (1.0f - wt) * 0.80f * inten, true, time_ + 1.3f);
                            }
                        }

                        // 2. Twin staggered full-arena expanding class shockwave rings
                        for (int wave = 0; wave < 2; ++wave) {
                            const float wa = age - static_cast<float>(wave) * 0.13f;
                            const float wlife = (wave == 0) ? 0.96f : 1.16f;
                            if (wa < 0.0f || wa > wlife) continue;
                            const float wt = wa / wlife;
                            const float we = 1.0f - (1.0f - wt) * (1.0f - wt);
                            const float r_max = (wave == 0 ? 17.2f : 14.2f) * st.scale;
                            const float rad = 3.4f + (r_max - 3.4f) * we;
                            const float rpos[3] = {s.feet[0], s.feet[1] + 0.34f + 0.48f * static_cast<float>(wave), s.feet[2]};
                            const float op = std::clamp((wa + 0.02f) / 0.06f, 0.0f, 1.0f) * std::pow(1.0f - wt, 1.10f) * (wave == 0 ? 0.92f : 0.72f);
                            const float rot = (wave == 0 ? 1.0f : -1.25f) * age * st.spin_rate * 1.4f + static_cast<float>(wave) * 1.05f;
                            push_ground(rpos, st.ring_cell, rad, rot, paint_hdr, op, false, time_);
                        }

                        // 3. Rotating base-class & twin double harmonic ground seals
                        const float seal_r = (6.6f + 2.4f * std::sqrt(c_in)) * st.scale;
                        push_ground(ground_lo, 13u, seal_r, s.heading + age * st.spin_rate,
                                    prim_hdr, c_in * c_out * 0.84f, true, time_);
                        const float seal2_pos[3] = {s.feet[0], s.feet[1] + 0.30f, s.feet[2]};
                        push_ground(seal2_pos, 14u, seal_r * (st.is_twin ? 1.32f : 1.18f),
                                    s.heading - age * st.spin_rate * 1.35f + 0.785f,
                                    st.is_twin ? twin_hdr : acc_hdr, c_in * c_out * (st.is_twin ? 0.78f : 0.62f), true, time_ + 1.7f);

                        // 4. Blazing impact supernova (or Jester/Hyena comic pop starburst cell 11!)
                        if (age < 0.56f) {
                            const float nt = age / 0.56f;
                            const float n_in = std::clamp((age + 0.02f) / 0.05f, 0.0f, 1.0f);
                            const float n_rad = (4.2f + 4.4f * std::sqrt(nt)) * st.scale;
                            const float n_op = n_in * std::pow(1.0f - nt, 1.55f) * 0.84f;
                            push_billboard(torso, st.nova_cell, n_rad, age * (st.is_cartoon ? -1.8f : 1.15f),
                                           nova_hdr, n_op, false, 2.2f);
                        }
                        break;
                    }

                    case TurboKind::RageAura: {
                        // Crisp glowing floor aura ring (cell 13 monochrome, exact character/twin tint) scaling 30/60/100
                        const uint8_t tier = std::clamp<uint8_t>(s.tier, 1u, 3u);
                        const float pulse = 0.88f + 0.14f * std::sin(anim_t * (5.2f + 1.8f * static_cast<float>(tier)));
                        const float base_r = (tier == 3u ? 4.3f : tier == 2u ? 3.65f : 3.05f) * st.scale;
                        const float base_op = (tier == 3u ? 0.82f : tier == 2u ? 0.64f : 0.46f) * inten * pulse;
                        push_ground(ground_lo, 13u, base_r, s.heading + anim_t * st.spin_rate * (0.75f + 0.25f * static_cast<float>(tier)),
                                    prim_hdr, base_op, true, anim_t);
                        // Tier 2+: counter-rotating accent/twin harmonic halo; Tier 3: subtle crystalline crown ring
                        if (tier >= 2u || st.is_twin) {
                            const float tw_op = (tier == 3u ? 0.60f : tier == 2u ? 0.42f : 0.30f) * inten * pulse;
                            push_ground(ground_mid, 13u, base_r * (st.is_twin ? 1.24f : 0.82f),
                                        s.heading - anim_t * st.spin_rate * 1.25f + 0.785f,
                                        st.is_twin ? twin_hdr : acc_hdr, tw_op, true, anim_t + 1.4f);
                        }
                        if (tier >= 3u) {
                            const float hi_pos[3] = {s.feet[0], s.feet[1] + 0.95f, s.feet[2]};
                            push_ground(hi_pos, 15u, base_r * 0.92f, anim_t * st.spin_rate * 1.6f,
                                        core_hdr, 0.34f * inten * pulse, true, anim_t + 2.3f);
                        }
                        // Punchy expanding pulse ring on 30/60/100 threshold crossing (onset)
                        if (s.onset) trigger_pulse(s.key, 0.52f, (age > 0.0f && age < 0.52f) ? age : 0.0f);
                        float p_age = -1.0f;
                        if (find_pulse_age(s.key, p_age)) {
                            const float pt = std::clamp(p_age / 0.52f, 0.0f, 1.0f);
                            const float pe = 1.0f - (1.0f - pt) * (1.0f - pt);
                            const float pr = (base_r * 0.85f) + (4.2f + 1.8f * static_cast<float>(tier)) * pe;
                            const float pop = (1.0f - pt) * (1.0f - pt) * 0.88f;
                            push_ground(ground_mid, 13u, pr, s.heading + p_age * 3.0f, core_hdr, pop, true, anim_t);
                            push_ground(ground_mid, st.ring_cell, pr * 1.06f, -p_age * 2.2f, paint_hdr, pop * 0.65f, false, anim_t);
                        }
                        break;
                    }

                    case TurboKind::ComboSetup: {
                        // Dual-spiral harmonic floor seal (cell 14) uniting initiator & partner + midpoint pulse ring
                        const float pulse = 0.86f + 0.16f * std::sin(anim_t * 8.0f);
                        const float r0 = 4.6f * st.scale;
                        push_ground(ground_lo, 14u, r0, anim_t * st.spin_rate * 1.4f, prim_hdr, 0.82f * inten * pulse, true, anim_t);
                        if (st.is_twin) {
                            push_ground(ground_mid, 14u, r0 * 1.24f, -anim_t * st.spin_rate * 1.6f, twin_hdr, 0.58f * inten * pulse, true, anim_t + 1.2f);
                        }
                        if (s.partner_slot >= 0) {
                            const float pfloor[3] = {s.partner_pos[0], s.feet[1] + 0.20f, s.partner_pos[2]};
                            const float mid[3] = {0.5f * (s.feet[0] + s.partner_pos[0]), s.feet[1] + 0.32f, 0.5f * (s.feet[2] + s.partner_pos[2])};
                            push_ground(pfloor, 14u, 4.2f, -anim_t * 1.8f, acc_hdr, 0.72f * inten * pulse, true, anim_t + 0.9f);
                            const float m_rad = 3.2f + 1.4f * std::fabs(std::sin(anim_t * 4.5f));
                            push_ground(mid, 14u, m_rad, anim_t * 2.6f, core_hdr, 0.66f * inten, true, anim_t + 2.1f);
                        }
                        break;
                    }

                    case TurboKind::ComboActive: {
                        // Spinning dual-spiral seal + directional 3D combo slash wave + harmonic partner midpoint pulse
                        const float pulse = 0.88f + 0.14f * std::sin(anim_t * 9.5f);
                        const float r0 = 5.4f * st.scale;
                        push_ground(ground_lo, 14u, r0, anim_t * st.spin_rate * 2.1f, prim_hdr, 0.84f * inten * pulse, true, anim_t);
                        push_ground(ground_mid, 14u, r0 * 1.22f, -anim_t * st.spin_rate * 1.8f + 0.9f,
                                    st.is_twin ? twin_hdr : acc_hdr, 0.62f * inten * pulse, true, anim_t + 1.4f);
                        const float spos[3] = {torso[0] + fx * 1.6f, torso[1] + 0.20f, torso[2] + fz * 1.6f};
                        push_slash(spos, s.heading, 0.20f * std::sin(anim_t * 8.0f), 0.08f, 5.2f * st.scale, 4.8f * st.scale,
                                   anim_t * 5.2f, st.slash_cell, slash_mono ? prim_hdr : paint_hdr, 0.72f * inten, slash_mono, anim_t);
                        if (s.partner_slot >= 0) {
                            const float mid[3] = {0.5f * (s.feet[0] + s.partner_pos[0]), s.feet[1] + 0.36f, 0.5f * (s.feet[2] + s.partner_pos[2])};
                            push_ground(mid, 14u, 4.8f * (0.85f + 0.20f * std::sin(anim_t * 7.0f)), -anim_t * 3.0f,
                                        core_hdr, 0.58f * inten, true, anim_t + 2.0f);
                        }
                        break;
                    }

                    case TurboKind::ComboFinisher: {
                        // Huge W4 Team Combo Finisher: twin full-arena shockwaves + giant dual-spiral harmonic seal + supernova!
                        const float flife = 1.45f;
                        const float t = std::clamp(age / flife, 0.0f, 1.0f);
                        const float f_in = std::clamp((age + 0.02f) / 0.07f, 0.0f, 1.0f);
                        const float f_out = std::pow(1.0f - t, 1.15f);
                        for (int wave = 0; wave < 2; ++wave) {
                            const float wa = age - static_cast<float>(wave) * 0.12f;
                            const float wlife = (wave == 0) ? 0.94f : 1.14f;
                            if (wa < 0.0f || wa > wlife) continue;
                            const float wt = wa / wlife;
                            const float we = 1.0f - (1.0f - wt) * (1.0f - wt);
                            const float rad = 3.2f + ((wave == 0 ? 16.5f : 13.5f) * st.scale - 3.2f) * we;
                            const float rpos[3] = {s.feet[0], s.feet[1] + 0.34f + 0.45f * static_cast<float>(wave), s.feet[2]};
                            const float op = std::clamp((wa + 0.02f) / 0.06f, 0.0f, 1.0f) * std::pow(1.0f - wt, 1.10f) * (wave == 0 ? 0.92f : 0.74f);
                            push_ground(rpos, st.ring_cell, rad, (wave == 0 ? 1.0f : -1.3f) * age * 2.2f, paint_hdr, op, false, time_);
                        }
                        const float seal_r = (7.2f + 2.6f * std::sqrt(f_in)) * st.scale;
                        push_ground(ground_lo, 14u, seal_r, s.heading + age * st.spin_rate * 1.4f, prim_hdr, f_in * f_out * 0.88f, true, time_);
                        push_ground(ground_mid, 14u, seal_r * 1.26f, s.heading - age * st.spin_rate * 1.6f + 0.785f,
                                    st.is_twin ? twin_hdr : acc_hdr, f_in * f_out * 0.74f, true, time_ + 1.5f);
                        if (age < 0.56f) {
                            const float nt = age / 0.56f;
                            push_billboard(torso, st.nova_cell, (4.4f + 4.2f * std::sqrt(nt)) * st.scale, age * 1.4f,
                                           nova_hdr, std::pow(1.0f - nt, 1.45f) * 0.86f, false, 2.2f);
                        }
                        break;
                    }

                    case TurboKind::BreathFire:
                    case TurboKind::BreathElec:
                    case TurboKind::BreathAcid: {
                        // Forward-aimed layered expanding breath rings marching out along hero heading + muzzle flare!
                        const uint8_t b_ring = (kind == TurboKind::BreathFire) ? 4u : (kind == TurboKind::BreathElec) ? 5u : 8u;
                        const uint8_t b_nova = (kind == TurboKind::BreathElec) ? 10u : 9u;
                        const float b_col[3] = {
                            (kind == TurboKind::BreathFire ? 1.00f : kind == TurboKind::BreathElec ? 0.32f : 0.38f) * 1.20f * hdr_k,
                            (kind == TurboKind::BreathFire ? 0.48f : kind == TurboKind::BreathElec ? 0.82f : 1.00f) * 1.20f * hdr_k,
                            (kind == TurboKind::BreathFire ? 0.12f : kind == TurboKind::BreathElec ? 1.00f : 0.22f) * 1.20f * hdr_k
                        };
                        const float p_col[3] = {
                            (kind == TurboKind::BreathAcid ? 0.70f : 1.16f) * hdr_k,
                            (kind == TurboKind::BreathAcid ? 1.22f : 1.16f) * hdr_k,
                            (kind == TurboKind::BreathAcid ? 0.55f : 1.16f) * hdr_k
                        };
                        for (int k = 0; k < 4; ++k) {
                            const float ph = std::fmod(age * 2.5f + static_cast<float>(k) * 0.25f, 1.0f);
                            const float dist = 2.0f + ph * 10.5f;
                            const float r_cone = 1.45f + ph * 3.35f;
                            const float rpos[3] = {torso[0] + fx * dist, torso[1] + 0.15f + ph * 0.45f, torso[2] + fz * dist};
                            const float op = std::sin(ph * 3.14159265f) * 0.82f * inten;
                            const bool use_mono = (k & 1) != 0;
                            push_upright_ring(rpos, s.heading, r_cone, r_cone * 0.92f,
                                              (use_mono ? -1.0f : 1.0f) * (time_ * 3.2f + static_cast<float>(k) * 1.2f),
                                              use_mono ? 15u : b_ring, use_mono ? b_col : p_col, op, use_mono, time_);
                        }
                        // Ground-skimming elemental wash under the breath cone
                        const float wash[3] = {s.feet[0] + fx * 5.2f, s.feet[1] + 0.30f, s.feet[2] + fz * 5.2f};
                        push_ground(wash, b_ring, 4.8f + 0.8f * std::sin(time_ * 10.0f), time_ * 2.2f, p_col, 0.54f * inten, false, time_);
                        // Muzzle flare right in front of hero
                        const float muzzle[3] = {torso[0] + fx * 1.9f, torso[1] + 0.20f, torso[2] + fz * 1.9f};
                        push_billboard(muzzle, b_nova, 2.8f + 0.5f * std::sin(time_ * 16.0f), time_ * 2.4f,
                                       (kind == TurboKind::BreathAcid) ? b_col : p_col, 0.82f * inten, false, 1.4f);
                        break;
                    }

                    case TurboKind::HammerChop: {
                        // Massive double tectonic shockwave (cell 4) + downward molten chop arc + orange impact nova (cell 9)
                        const float impact_f[3] = {s.feet[0] + fx * 2.6f, s.feet[1] + 0.32f, s.feet[2] + fz * 2.6f};
                        const float impact_c[3] = {impact_f[0], s.feet[1] + 2.0f, impact_f[2]};
                        const float lava_p[3] = {1.22f * hdr_k, 1.12f * hdr_k, 0.96f * hdr_k};
                        const float lava_m[3] = {1.24f * hdr_k, 0.52f * hdr_k, 0.12f * hdr_k};
                        for (int wave = 0; wave < 2; ++wave) {
                            const float wa = age - static_cast<float>(wave) * 0.10f;
                            const float wlife = (wave == 0) ? 0.78f : 0.96f;
                            if (wa < 0.0f || wa > wlife) continue;
                            const float wt = wa / wlife;
                            const float we = 1.0f - (1.0f - wt) * (1.0f - wt);
                            const float rad = 2.6f + ((wave == 0 ? 13.5f : 10.6f) - 2.6f) * we;
                            const float rpos[3] = {impact_f[0], impact_f[1] + 0.38f * static_cast<float>(wave), impact_f[2]};
                            const float op = std::clamp((wa + 0.02f) / 0.05f, 0.0f, 1.0f) * std::pow(1.0f - wt, 1.10f) * (wave == 0 ? 0.92f : 0.74f);
                            push_ground(rpos, 4u, rad, (wave == 0 ? 1.0f : -1.2f) * age * 1.4f, lava_p, op, false, time_);
                        }
                        if (age < 0.45f) {
                            const float ct = age / 0.45f;
                            push_slash(impact_c, s.heading, 1.38f, 0.12f, 5.2f, 5.6f, -0.55f + 1.10f * ct,
                                       0u, lava_p, (1.0f - ct) * 0.86f, false, time_);
                            push_slash(impact_c, s.heading, 1.38f, 0.12f, 5.4f, 5.8f, -0.45f + 1.10f * ct,
                                       12u, lava_m, (1.0f - ct) * 0.70f, true, time_ + 0.5f);
                            push_billboard(impact_c, 9u, 3.6f + 3.4f * std::sqrt(ct), age * 1.4f,
                                           lava_p, std::pow(1.0f - ct, 1.45f) * 0.86f, false, 1.8f);
                        }
                        break;
                    }

                    case TurboKind::SuperShot:
                    case TurboKind::GauntletElec:
                    case TurboKind::GauntletAcid: {
                        // Blazing directional launch rings + forward muzzle starburst + subtle foot recoil seal
                        const uint8_t s_ring = (kind == TurboKind::SuperShot) ? 6u : (kind == TurboKind::GauntletElec) ? 5u : 8u;
                        const uint8_t s_nova = (kind == TurboKind::GauntletAcid) ? 9u : 10u;
                        float s_col[3];
                        if (kind == TurboKind::SuperShot) {
                            for (int k = 0; k < 3; ++k) s_col[k] = (0.55f * st.primary_rgb[k] + 0.45f * st.core_rgb[k]) * 1.20f * hdr_k;
                        } else if (kind == TurboKind::GauntletElec) {
                            s_col[0] = 0.36f * hdr_k; s_col[1] = 0.96f * hdr_k; s_col[2] = 1.24f * hdr_k;
                        } else {
                            s_col[0] = 0.44f * hdr_k; s_col[1] = 1.24f * hdr_k; s_col[2] = 0.28f * hdr_k;
                        }
                        const float p_col[3] = {1.16f * hdr_k, 1.16f * hdr_k, 1.16f * hdr_k};
                        const float t = std::clamp(age / 0.55f, 0.0f, 1.0f);
                        const float ease = 1.0f - (1.0f - t) * (1.0f - t);
                        const float op = (1.0f - t * 0.75f) * inten;
                        const float r1_pos[3] = {torso[0] + fx * (2.2f + ease * 1.6f), torso[1] + 0.15f, torso[2] + fz * (2.2f + ease * 1.6f)};
                        const float r2_pos[3] = {torso[0] + fx * (4.2f + ease * 3.8f), torso[1] + 0.15f, torso[2] + fz * (4.2f + ease * 3.8f)};
                        push_upright_ring(r1_pos, s.heading, 2.2f + 1.8f * ease, 2.2f + 1.8f * ease, time_ * 3.6f,
                                          15u, s_col, 0.86f * op, true, time_);
                        push_upright_ring(r2_pos, s.heading, 1.6f + 2.2f * ease, 1.6f + 2.2f * ease, -time_ * 4.2f,
                                          s_ring, (kind == TurboKind::GauntletAcid) ? s_col : p_col, 0.76f * op, false, time_);
                        push_billboard(r1_pos, s_nova, 2.6f + 1.4f * (1.0f - t), time_ * 2.4f,
                                       (kind == TurboKind::GauntletAcid) ? s_col : p_col, 0.82f * op, false, 1.5f);
                        push_ground(ground_lo, 13u, 3.4f + 1.6f * ease, s.heading + age * 2.0f,
                                    s_col, 0.52f * op, true, time_);
                        break;
                    }

                    case TurboKind::FireShield:
                    case TurboKind::LightShield:
                    case TurboKind::ReflectArmor: {
                        // Dual counter-rotating barrier rings (cell 15 + cell 4/5) + punchy hit/activation deflection pulse!
                        const bool is_fire = (kind == TurboKind::FireShield);
                        const bool is_elec = (kind == TurboKind::LightShield);
                        const float sh_prim[3] = {
                            (is_fire ? 1.00f : is_elec ? 0.30f : 0.76f) * 1.18f * hdr_k,
                            (is_fire ? 0.44f : is_elec ? 0.80f : 0.90f) * 1.18f * hdr_k,
                            (is_fire ? 0.10f : is_elec ? 1.00f : 1.00f) * 1.18f * hdr_k
                        };
                        const float sh_acc[3] = {
                            (is_fire ? 1.00f : is_elec ? 0.60f : 0.96f) * 1.16f * hdr_k,
                            (is_fire ? 0.84f : is_elec ? 0.46f : 0.98f) * 1.16f * hdr_k,
                            (is_fire ? 0.34f : is_elec ? 1.00f : 1.00f) * 1.16f * hdr_k
                        };
                        const float p_col[3] = {1.06f * hdr_k, 1.06f * hdr_k, 1.06f * hdr_k};
                        const float pulse = 0.90f + 0.12f * std::sin(anim_t * (is_elec ? 12.0f : 7.5f));
                        const float r_main = (is_fire || is_elec ? 4.8f : 4.2f) * (0.96f + 0.05f * std::sin(anim_t * 6.5f));
                        const float h1[3] = {s.feet[0], s.feet[1] + 0.52f, s.feet[2]};
                        const float h2[3] = {s.feet[0], s.feet[1] + 1.85f, s.feet[2]};
                        push_ground(h1, 15u, r_main, anim_t * 2.2f, sh_prim, 0.76f * inten * pulse, true, anim_t);
                        push_ground(h2, 15u, r_main * 0.86f, -anim_t * 2.9f + 1.0f, sh_acc, 0.60f * inten * pulse, true, anim_t + 1.4f);
                        if (is_fire || is_elec) {
                            const float h0[3] = {s.feet[0], s.feet[1] + 0.28f, s.feet[2]};
                            push_ground(h0, is_fire ? 4u : 5u, r_main * 1.08f, -anim_t * 1.8f, p_col, 0.62f * inten * pulse, false, anim_t);
                        }
                        if (s.onset) trigger_pulse(s.key, 0.42f, (age > 0.0f && age < 0.42f) ? age : 0.0f);
                        float p_age = -1.0f;
                        if (find_pulse_age(s.key, p_age)) {
                            const float pt = std::clamp(p_age / 0.42f, 0.0f, 1.0f);
                            const float pe = 1.0f - (1.0f - pt) * (1.0f - pt);
                            push_ground(h1, 15u, r_main + 4.4f * pe, anim_t * 4.0f, sh_acc, (1.0f - pt) * 0.88f, true, anim_t);
                            push_billboard(torso, is_fire ? 9u : 10u, 3.2f + 2.2f * pe, anim_t * 2.5f,
                                           p_col, (1.0f - pt) * 0.74f, false, 1.8f);
                        }
                        break;
                    }

                    case TurboKind::Invuln:
                    case TurboKind::InvulnGold: {
                        // Subtle regal chrome-silver / cathedral-gold aura halo framing hero cleanly
                        const bool gold = (kind == TurboKind::InvulnGold);
                        const float col1[3] = {
                            (gold ? 1.00f : 0.78f) * 1.15f * hdr_k,
                            (gold ? 0.84f : 0.90f) * 1.15f * hdr_k,
                            (gold ? 0.28f : 1.00f) * 1.15f * hdr_k
                        };
                        const float col2[3] = {
                            (gold ? 1.00f : 0.94f) * 1.18f * hdr_k,
                            (gold ? 0.95f : 0.97f) * 1.18f * hdr_k,
                            (gold ? 0.64f : 1.00f) * 1.18f * hdr_k
                        };
                        const float pulse = 0.88f + 0.14f * std::sin(anim_t * 6.5f);
                        const float r_h = (gold ? 4.4f : 4.0f) * st.scale;
                        push_ground(ground_lo, 15u, r_h, anim_t * 1.6f, col1, (gold ? 0.64f : 0.54f) * inten * pulse, true, anim_t);
                        const float hi[3] = {s.feet[0], s.feet[1] + 1.35f, s.feet[2]};
                        push_ground(hi, 13u, r_h * 0.84f, -anim_t * 2.2f, col2, (gold ? 0.48f : 0.40f) * inten * pulse, true, anim_t + 1.1f);
                        break;
                    }

                    case TurboKind::AntiDeathRevive: {
                        // Dramatic celestial sunburst + 3 staggered expanding golden rings!
                        const float rlife = 1.20f;
                        const float t = std::clamp(age / rlife, 0.0f, 1.0f);
                        const float r_in = std::clamp((age + 0.02f) / 0.07f, 0.0f, 1.0f);
                        const float r_out = std::pow(1.0f - t, 1.20f);
                        const float gold_c[3] = {1.26f * hdr_k, 1.12f * hdr_k, 0.52f * hdr_k};
                        const float ivory_c[3] = {1.28f * hdr_k, 1.24f * hdr_k, 0.94f * hdr_k};
                        const float paint_g[3] = {1.24f * hdr_k, 1.18f * hdr_k, 0.96f * hdr_k};
                        for (int w = 0; w < 3; ++w) {
                            const float wa = age - static_cast<float>(w) * 0.12f;
                            const float wlife = 0.95f;
                            if (wa < 0.0f || wa > wlife) continue;
                            const float wt = wa / wlife;
                            const float we = 1.0f - (1.0f - wt) * (1.0f - wt);
                            const float rad = 2.6f + (12.8f - 1.4f * static_cast<float>(w)) * we;
                            const float rpos[3] = {s.feet[0], s.feet[1] + 0.35f + 1.15f * static_cast<float>(w), s.feet[2]};
                            const float op = std::clamp((wa + 0.02f) / 0.05f, 0.0f, 1.0f) * std::pow(1.0f - wt, 1.10f) * (0.90f - 0.14f * static_cast<float>(w));
                            if (w == 0) push_ground(rpos, 6u, rad, age * 1.4f, paint_g, op, false, time_);
                            else push_ground(rpos, (w == 1) ? 15u : 13u, rad, (w == 1 ? -1.8f : 2.1f) * age, (w == 1) ? gold_c : ivory_c, op, true, time_);
                        }
                        const float sun_pos[3] = {torso[0], torso[1] + 0.8f + 1.8f * t, torso[2]};
                        push_billboard(sun_pos, 10u, 4.4f + 4.8f * std::sqrt(t), age * 0.85f,
                                       paint_g, r_in * r_out * 0.90f, false, 2.2f);
                        break;
                    }

                    case TurboKind::Phoenix: {
                        // Warm gilded familiar aura ring + orbiting fire-gold starburst flare at shoulder height
                        const float ph_col[3] = {1.20f * hdr_k, 0.82f * hdr_k, 0.26f * hdr_k};
                        const float ph_p[3] = {1.16f * hdr_k, 1.06f * hdr_k, 0.84f * hdr_k};
                        const float pulse = 0.88f + 0.14f * std::sin(anim_t * 6.0f);
                        push_ground(ground_lo, 13u, 3.9f * st.scale, anim_t * 1.4f, ph_col, 0.54f * inten * pulse, true, anim_t);
                        const float ang = anim_t * 2.4f;
                        const float orb[3] = {torso[0] + std::cos(ang) * 2.4f, torso[1] + 1.4f + 0.35f * std::sin(anim_t * 5.0f), torso[2] + std::sin(ang) * 2.4f};
                        push_billboard(orb, 9u, 1.85f, anim_t * 1.8f, ph_p, 0.66f * inten, false, 1.4f);
                        break;
                    }

                    case TurboKind::SpeedBoost: {
                        // Nimble slipstream wind-rush crescent trailing hero + crisp foot speed ring
                        const float sp_col[3] = {0.96f * hdr_k, 1.12f * hdr_k, 1.24f * hdr_k};
                        const float pulse = 0.86f + 0.16f * std::sin(anim_t * 14.0f);
                        push_ground(ground_lo, 13u, 3.4f * st.scale, -anim_t * 3.8f, sp_col, 0.56f * inten * pulse, true, anim_t);
                        const float trail[3] = {torso[0] - fx * 1.8f, torso[1] - 0.3f, torso[2] - fz * 1.8f};
                        push_slash(trail, s.heading, 0.0f, 0.08f, 3.6f, 4.2f, 0.0f, 12u, sp_col, 0.58f * inten * pulse, true, anim_t);
                        break;
                    }

                    case TurboKind::TransformBurst: {
                        // Growth (tier 1) / Shrink (tier 2) / Pojo (tier 3) transformation burst
                        const float t = std::clamp(age / 0.92f, 0.0f, 1.0f);
                        const float ease = 1.0f - (1.0f - t) * (1.0f - t);
                        const float op = std::clamp((age + 0.02f) / 0.05f, 0.0f, 1.0f) * std::pow(1.0f - t, 1.15f);
                        if (s.tier >= 3u) {
                            // Pojo: playful dark-carnival cartoon comic burst (cells 7 & 11)
                            const float p_col[3] = {1.18f * hdr_k, 1.18f * hdr_k, 1.18f * hdr_k};
                            push_ground(ground_mid, 7u, 2.8f + 6.4f * ease, -age * 2.8f, p_col, op * 0.86f, false, time_);
                            push_billboard(torso, 11u, 3.2f + 3.4f * ease, age * 1.8f, p_col, op * 0.86f, false, 1.8f);
                        } else {
                            // Growth / Shrink: arcane violet-gold expanding/contracting harmonic ring + starburst
                            const bool shrink = (s.tier == 2u);
                            const float rad = shrink ? (7.8f - 4.8f * ease) : (2.4f + 6.8f * ease);
                            const float tf_col[3] = {1.06f * hdr_k, 0.54f * hdr_k, 1.24f * hdr_k};
                            const float p_col[3] = {1.16f * hdr_k, 1.12f * hdr_k, 1.20f * hdr_k};
                            push_ground(ground_mid, 14u, rad, (shrink ? -2.8f : 2.4f) * age, tf_col, op * 0.84f, true, time_);
                            push_ground(ground_lo, 6u, rad * 1.12f, (shrink ? 2.0f : -1.8f) * age, p_col, op * 0.68f, false, time_);
                            push_billboard(torso, 10u, 2.8f + 2.8f * std::sqrt(t), age * 1.6f, p_col, op * 0.80f, false, 1.8f);
                        }
                        break;
                    }

                    default:
                        break;
                }
            }
        }

        quad_cb_ = TurboQuadCB{};
        std::memcpy(quad_cb_.vproj, v.vproj, 16);
        quad_cb_.scr[0] = v.game_w; quad_cb_.scr[1] = v.game_h; quad_cb_.scr[2] = v.near_z; quad_cb_.scr[3] = static_cast<float>(quad_gpu_.size());
        quad_cb_.tgt[0] = static_cast<float>(v.width); quad_cb_.tgt[1] = static_cast<float>(v.height);
        quad_cb_.tgt[2] = 1.0f / std::max(1u, v.width); quad_cb_.tgt[3] = 1.0f / std::max(1u, v.height);
        quad_cb_.tm[0] = v.jitter[0]; quad_cb_.tm[1] = v.jitter[1]; quad_cb_.tm[2] = time_;
    }

    void record(const SpfxRecordContext& x) override {
        if (has_vfx_) vfx_atlas_.ready(x.cmd, x.device, x.srv_cpu(x.user, x.layer_slot, 0));
        if (has_decals_) decal_atlas_.ready(x.cmd, x.device, x.srv_cpu(x.user, x.layer_slot, 1));
        if (x.stage == kStageAfterOpaque) {
            if (!has_decals_ || !pso_decal_ || decal_gpu_.empty()) return;
            D3D12_GPU_VIRTUAL_ADDRESS cb_gpu = 0, d_gpu = 0;
            void* cbp = x.upload(x.user, sizeof(TurboDecalCB), &cb_gpu);
            void* dp  = x.upload(x.user, static_cast<uint32_t>(decal_gpu_.size() * sizeof(TurboDecalGpu)), &d_gpu);
            if (!cbp || !dp) return;
            std::memcpy(cbp, &decal_cb_, sizeof decal_cb_);
            std::memcpy(dp, decal_gpu_.data(), decal_gpu_.size() * sizeof(TurboDecalGpu));
            timer_dec_.stamp(x.cmd, x.ctx_index, 0);
            x.cmd->SetGraphicsRootSignature(root_);
            x.cmd->SetGraphicsRootConstantBufferView(0, cb_gpu);
            x.cmd->SetGraphicsRootShaderResourceView(1, d_gpu);
            x.cmd->SetGraphicsRootDescriptorTable(2, x.srv_gpu(x.user, x.layer_slot, 1));
            x.cmd->SetGraphicsRootDescriptorTable(3, x.depth_srv);
            x.cmd->SetPipelineState(pso_decal_);
            x.cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            x.cmd->DrawInstanced(36, static_cast<UINT>(decal_gpu_.size()), 0, 0);
            timer_dec_.stamp(x.cmd, x.ctx_index, 1);
            return;
        }
        if (x.stage == kStageAfterParticles) {
            drew_quads_ = false;
            if (!has_vfx_ || !pso_quad_ || quad_gpu_.empty()) return;
            D3D12_GPU_VIRTUAL_ADDRESS cb_gpu = 0, q_gpu = 0;
            void* cbp = x.upload(x.user, sizeof(TurboQuadCB), &cb_gpu);
            void* qp  = x.upload(x.user, static_cast<uint32_t>(quad_gpu_.size() * sizeof(TurboQuadGpu)), &q_gpu);
            if (!cbp || !qp) return;
            std::memcpy(cbp, &quad_cb_, sizeof quad_cb_);
            std::memcpy(qp, quad_gpu_.data(), quad_gpu_.size() * sizeof(TurboQuadGpu));
            timer_vfx_.stamp(x.cmd, x.ctx_index, 0);
            x.cmd->SetGraphicsRootSignature(root_);
            x.cmd->SetGraphicsRootConstantBufferView(0, cb_gpu);
            x.cmd->SetGraphicsRootShaderResourceView(1, q_gpu);
            x.cmd->SetGraphicsRootDescriptorTable(2, x.srv_gpu(x.user, x.layer_slot, 0));
            x.cmd->SetGraphicsRootDescriptorTable(3, x.depth_srv);
            x.cmd->SetPipelineState(pso_quad_);
            x.cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            x.cmd->DrawInstanced(6, static_cast<UINT>(quad_gpu_.size()), 0, 0);
            timer_vfx_.stamp(x.cmd, x.ctx_index, 1);
            drew_quads_ = true;
        }
    }

    void mask(const SpfxRecordContext& x) override {
        if (!drew_quads_ || !has_vfx_ || !pso_mask_ || !x.mask_rtv.ptr || quad_gpu_.empty()) return;
        D3D12_GPU_VIRTUAL_ADDRESS cb_gpu = 0, q_gpu = 0;
        void* cbp = x.upload(x.user, sizeof(TurboQuadCB), &cb_gpu);
        void* qp  = x.upload(x.user, static_cast<uint32_t>(quad_gpu_.size() * sizeof(TurboQuadGpu)), &q_gpu);
        if (!cbp || !qp) return;
        std::memcpy(cbp, &quad_cb_, sizeof quad_cb_);
        std::memcpy(qp, quad_gpu_.data(), quad_gpu_.size() * sizeof(TurboQuadGpu));
        x.cmd->SetGraphicsRootSignature(root_);
        x.cmd->SetGraphicsRootConstantBufferView(0, cb_gpu);
        x.cmd->SetGraphicsRootShaderResourceView(1, q_gpu);
        x.cmd->SetGraphicsRootDescriptorTable(2, x.srv_gpu(x.user, x.layer_slot, 0));
        x.cmd->SetGraphicsRootDescriptorTable(3, x.depth_srv);
        x.cmd->SetPipelineState(pso_mask_);
        x.cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        x.cmd->DrawInstanced(6, static_cast<UINT>(quad_gpu_.size()), 0, 0);
    }

    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override {
        timer_dec_.resolve(cmd, ctx);
        timer_vfx_.resolve(cmd, ctx);
    }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override {
        return timer_dec_.read_ms(q, ctx) + timer_vfx_.read_ms(q, ctx);
    }
    void shutdown() override { release(); }
    ~TurboLayer() override { release(); }

private:
    static constexpr size_t kMaxSeenDecals = 64u;
    static constexpr size_t kMaxPulses = 16u;

    struct LiveDecal {
        float pos[3] = {}, half = 6.0f, height = 4.5f, born = 0.0f, life = 7.5f, rot = 0.0f, spin = 0.0f, hdr_peak = 1.15f;
        float tint[3] = {1.0f, 1.0f, 1.0f};
        uint8_t cell = 0;
    };
    struct SeenDecal {
        uint64_t key = 0;
        uint64_t frame = 0;
    };
    struct PulseEntry {
        uint64_t key = 0;
        float born = 0.0f;
        float life = 0.5f;
    };

    bool mark_seen_decal(uint64_t key) {
        for (size_t i = 0; i < seen_count_; ++i) {
            if (seen_decals_[i].key == key) {
                seen_decals_[i].frame = frames_;
                return false;
            }
        }
        if (seen_count_ < kMaxSeenDecals) {
            seen_decals_[seen_count_++] = {key, frames_};
        } else {
            size_t oldest = 0;
            for (size_t i = 1; i < kMaxSeenDecals; ++i)
                if (seen_decals_[i].frame < seen_decals_[oldest].frame) oldest = i;
            seen_decals_[oldest] = {key, frames_};
        }
        return true;
    }

    void prune_seen_decals() {
        size_t w = 0;
        for (size_t i = 0; i < seen_count_; ++i) {
            if (frames_ - seen_decals_[i].frame <= 120u) seen_decals_[w++] = seen_decals_[i];
        }
        seen_count_ = w;
    }

    void trigger_pulse(uint64_t key, float life, float initial_age = 0.0f) {
        const float born = time_ - initial_age;
        for (size_t i = 0; i < pulse_count_; ++i) {
            if (pulses_[i].key == key) {
                pulses_[i].born = born;
                pulses_[i].life = life;
                return;
            }
        }
        if (pulse_count_ < kMaxPulses) {
            pulses_[pulse_count_++] = {key, born, life};
        } else {
            size_t oldest = 0;
            for (size_t i = 1; i < kMaxPulses; ++i)
                if (pulses_[i].born < pulses_[oldest].born) oldest = i;
            pulses_[oldest] = {key, born, life};
        }
    }

    bool find_pulse_age(uint64_t key, float& age_out) const {
        for (size_t i = 0; i < pulse_count_; ++i) {
            if (pulses_[i].key == key) {
                const float a = time_ - pulses_[i].born;
                if (a >= 0.0f && a <= pulses_[i].life) {
                    age_out = a;
                    return true;
                }
            }
        }
        return false;
    }

    void prune_pulses() {
        size_t w = 0;
        for (size_t i = 0; i < pulse_count_; ++i) {
            if (time_ - pulses_[i].born <= pulses_[i].life) pulses_[w++] = pulses_[i];
        }
        pulse_count_ = w;
    }

    static void to_view(const SpfxView& v, const float w[3], float out[3]) {
        for (int r = 0; r < 3; ++r)
            out[r] = v.view[r][0] * w[0] + v.view[r][1] * w[1] + v.view[r][2] * w[2] + v.view[r][3];
    }
    static void dir_to_view(const SpfxView& v, const float w[3], float out[3]) {
        for (int r = 0; r < 3; ++r)
            out[r] = v.view[r][0] * w[0] + v.view[r][1] * w[1] + v.view[r][2] * w[2];
    }
    static void normalise(float* a) {
        const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (l > 1e-6f) for (int k = 0; k < 3; ++k) a[k] /= l;
    }
    void release() {
        vfx_atlas_.release();
        decal_atlas_.release();
        timer_dec_.release();
        timer_vfx_.release();
        fxa::rel(pso_decal_);
        fxa::rel(pso_quad_);
        fxa::rel(pso_mask_);
        fxa::rel(root_);
        fxa::rel(dev_);
    }

    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_decal_ = nullptr;
    ID3D12PipelineState* pso_quad_ = nullptr;
    ID3D12PipelineState* pso_mask_ = nullptr;
    fxa::Atlas vfx_atlas_;
    fxa::Atlas decal_atlas_;
    bool has_vfx_ = false, has_decals_ = false, drew_quads_ = false;
    fxa::Timer timer_dec_, timer_vfx_;
    uint8_t quality_ = 0;
    float time_ = 0.0f, last_gtime_ = -1e9f;
    uint64_t frames_ = 0;
    TurboDecalCB decal_cb_{};
    TurboQuadCB quad_cb_{};
    std::vector<LiveDecal> decals_;
    std::array<SeenDecal, kMaxSeenDecals> seen_decals_{};
    size_t seen_count_ = 0;
    std::array<PulseEntry, kMaxPulses> pulses_{};
    size_t pulse_count_ = 0;
    std::vector<TurboDecalGpu> decal_gpu_;
    std::vector<TurboQuadGpu> quad_gpu_;
};

} // namespace fxt

inline std::unique_ptr<SpfxLayer> make_spfx_layer_turbo() { return std::make_unique<fxt::TurboLayer>(); }

} // namespace gdl::spfx
