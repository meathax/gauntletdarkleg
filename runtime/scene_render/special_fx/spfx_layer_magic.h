#pragma once
// Bespoke Magic Potion 3D VFX Layer (SpfxMagicLayer, SRV slot 7):
// Renders our bespoke generated dark-fantasy magic textures in HDR 3D world space:
//   - kStageAfterOpaque:    Full-colour projected elemental floor craters & sacred mandalas (assets/fx/magic_decals.png, 2x2):
//                           Fire volcanic magma crater, Electric Lichtenberg lightning sigil, Light cathedral solar mandala,
//                           Acid corrosive alchemical venom crater — scorches stone and glows into HDR bloom while cooling.
//   - kStageAfterParticles: 3D world-space expanding elemental shockwave rings, spinning Turbo+Magic rune barriers,
//                           camera-facing elemental core supernova flares, and all 16 heroes' bespoke Character-Class Arcane
//                           Cast Sigil Crests (assets/fx/magic_vfx.png, 4x4) with twin-specific counter-rotating outer seals.
// Pure renderer layer: reads SpfxFrame::magic_sites (from MagicFxTracker); zero gameplay or guest RAM mutations.

#include "spfx_api.h"
#include "../scene_magic_fx.h"
#include "../scene_pso.h"
#include "spfx_particles_util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace gdl::spfx {

namespace fxm {

inline const char* const kMagicDecalShader = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer MagicDecalCB : register(b0) {
    float4 vproj;      // xscale, yscale, xcenter, ycenter
    float4 scr;        // game width, game height, near, count
    float4 tgt;        // width, height, 1 / width, 1 / height
    float4 tm;         // jitter ndc xy, effect time, -
    float4 upv;        // world up in view space, -
};
struct MagicDecal {
    float4 c;          // view centre xyz, cell (0..3)
    float4 ax;         // view axis x, half extent
    float4 ay;         // view axis y (world up), half height
    float4 az;         // view axis z, half extent
    float4 gc;         // glow tint rgb, opacity
    float4 prm;        // glow strength, rotation (rad), scorch strength, cool_phase
};
StructuredBuffer<MagicDecal> decals : register(t0);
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
DVs VSMagicDecal(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    DVs o;
    MagicDecal d = decals[iid];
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
DPs PSMagicDecal(DVs i) {
    DPs o;
    o.glow = float4(0, 0, 0, 0);
    o.mult = float4(1, 1, 1, 1);
    MagicDecal d = decals[i.id];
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
    float2 cell0 = float2(cell & 1u, cell >> 1) * 0.5;
    float2 uv = cell0 + (float2(pl.x, -pl.y) * 0.5 + 0.5) * 0.5;
    float2 gx = ddx(uv), gy = ddy(uv);
    if (sky || any(abs(loc) > 1.0)) discard;
    float up = abs(dot(n, upv.xyz));
    float face = smoothstep(0.55, 0.85, up);
    float vert = 1.0 - smoothstep(0.55, 1.0, abs(loc.y));
    float r2 = dot(pl, pl);
    float edge = 1.0 - smoothstep(0.82, 0.98, sqrt(r2));
    float w = face * vert * edge * d.gc.a;
    if (w <= 0.003) discard;
    float2 uvc = clamp(uv, cell0 + 0.003, cell0 + 0.497);
    float4 t = atlas.SampleGrad(lin, uvc, gx, gy);
    float mx = max(t.r, max(t.g, t.b));
    float mn = min(t.r, min(t.g, t.b));
    float sat = mx > 1e-4 ? (mx - mn) / mx : 0.0;
    float emissive = smoothstep(0.16, 0.65, mx) * (0.45 + 0.55 * sat);
    float pulse = 1.0;
    if (cell == 1u) pulse = 0.84 + 0.28 * sin(tm.z * 22.0 + sqrt(r2) * 14.0);       // crackling lightning pulse
    else if (cell == 0u) pulse = 0.88 + 0.14 * sin(tm.z * 7.5 - sqrt(r2) * 8.0);   // molten lava breath
    else if (cell == 3u) pulse = 0.88 + 0.14 * sin(tm.z * 5.2 + sqrt(r2) * 10.0);  // bubbling acid sheen
    float scorch = saturate(t.a - emissive * 0.52) * d.prm.z * w;
    float3 dark_tint = cell == 3u ? float3(0.06, 0.14, 0.05) : cell == 1u ? float3(0.07, 0.09, 0.16) : float3(0.08, 0.06, 0.05);
    o.mult = float4(lerp(float3(1, 1, 1), dark_tint, scorch), 1.0);
    o.glow = float4(t.rgb * d.gc.rgb * (emissive * w * d.prm.x * pulse), 0.0);
    return o;
}
)HLSL";

inline const char* const kMagicQuadShader = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer MagicQuadCB : register(b0) {
    float4 vproj;      // xscale, yscale, xcenter, ycenter
    float4 scr;        // game width, game height, near, count
    float4 tgt;        // width, height, 1 / width, 1 / height
    float4 tm;         // jitter ndc xy, effect time, -
};
struct MagicQuad {
    float4 c;          // view centre xyz, atlas cell (0..15, 4x4)
    float4 u_axis;     // view space right basis xyz, half_w
    float4 v_axis;     // view space up basis xyz, half_h
    float4 col;        // hdr tint rgb, opacity
    float4 prm;        // rotation (rad), soft_band (<0 ground disc, >0 billboard), is_monochrome, shimmer_phase
};
StructuredBuffer<MagicQuad> quads : register(t0);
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
QVs VSMagicQuad(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    QVs o;
    MagicQuad q = quads[iid];
    float2 p = qv[vid];
    float cs = cos(q.prm.x), sn = sin(q.prm.x);
    float2 rp = float2(cs * p.x - sn * p.y, sn * p.x + cs * p.y);
    float3 v = q.c.xyz + q.u_axis.xyz * (rp.x * q.u_axis.w) + q.v_axis.xyz * (rp.y * q.v_axis.w);
    uint cell = (uint)(q.c.w + 0.5);
    float2 cell0 = float2(cell & 3u, cell >> 2) * 0.25;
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
float3 eval_magic_quad(QVs i, out float cov) {
    MagicQuad q = quads[i.id];
    float4 t = atlas.Sample(lin, i.uv);
    float zs = zs_at(uint2(i.pos.xy));
    float band = q.prm.y;
    float soft = 1.0;
    if (band < 0.0) {
        // Ground-aligned disc / shockwave / arcane crest: gentle tolerance for floor slopes & steps, occluded cleanly by walls
        soft = saturate((zs - (i.vz - 1.35)) / max(-band, 0.25));
    } else if (band > 0.0) {
        // Elevated camera-facing burst flare: soft fade against nearby geometry
        soft = saturate((zs - (i.vz - 0.55)) / max(band, 0.25));
    }
    float3 rgb;
    if (q.prm.z > 0.5) {
        // Monochrome character arcane cast sigil crest: tinted cleanly with vibrant HDR crest shimmer
        float lum_c = pow(saturate(t.r), 0.86);
        float ang = atan2(i.loc.y, i.loc.x);
        float shimmer = 0.84 + 0.24 * sin(ang * 4.0 + q.prm.w * 5.0) * smoothstep(0.15, 0.85, length(i.loc));
        rgb = q.col.rgb * (lum_c * shimmer);
        cov = saturate(lum_c * q.col.a * soft);
    } else {
        // Full-colour elemental shockwave ring / core supernova flare
        rgb = t.rgb * q.col.rgb;
        cov = saturate(t.a * q.col.a * soft);
    }
    return rgb * (q.col.a * soft);
}
float4 PSMagicQuad(QVs i) : SV_Target {
    float cov = 0.0;
    float3 c = eval_magic_quad(i, cov);
    if (cov <= 0.002) discard;
    return float4(c, 0.0);
}
float4 PSMagicMask(QVs i) : SV_Target {
    float cov = 0.0;
    float3 c = eval_magic_quad(i, cov);
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    float m = saturate(max(cov * 0.65, l * 0.85));
    if (m <= 0.01) discard;
    return float4(m, 0.0, 0.0, 1.0);
}
)HLSL";

struct MagicDecalGpu { float c[4], ax[4], ay[4], az[4], gc[4], prm[4]; };
static_assert(sizeof(MagicDecalGpu) == 96);
struct MagicDecalCB { float vproj[4], scr[4], tgt[4], tm[4], upv[4]; };

struct MagicQuadGpu { float c[4], u_axis[4], v_axis[4], col[4], prm[4]; };
static_assert(sizeof(MagicQuadGpu) == 80);
struct MagicQuadCB { float vproj[4], scr[4], tgt[4], tm[4]; };

class MagicLayer final : public SpfxLayer {
public:
    const char* name() const override { return "magic"; }
    SpfxLayerId id() const override { return kLayerMagic; }
    uint32_t stages() const override { return kStageAfterOpaque | kStageAfterParticles; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device;
        dev_->AddRef();
        quality_ = ic.quality;
        try {
            const uint32_t vfx_sz = quality_ ? 2048u : 1024u;
            const uint32_t dec_sz = quality_ ? 2048u : 1024u;
            has_vfx_ = vfx_atlas_.load(dev_, "magic_vfx.png", vfx_sz);
            has_decals_ = decal_atlas_.load(dev_, "magic_decals.png", dec_sz);
            if (!has_vfx_ && !has_decals_) {
                std::fprintf(stderr, "special_fx magic: assets/fx/magic_vfx.png and magic_decals.png not found\n");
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
            root_ = fxa::serialize_root(dev_, rd, "special fx magic root signature");

            const std::string cache = ic.shader_cache_dir ? ic.shader_cache_dir : "";
            if (has_decals_) {
                ID3DBlob* vs = fxa::compile(kMagicDecalShader, "spfx_mdec", "VSMagicDecal", "vs_5_0", ic.msaa, cache);
                ID3DBlob* ps = fxa::compile(kMagicDecalShader, "spfx_mdec", "PSMagicDecal", "ps_5_0", ic.msaa, cache);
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
                fxa::check(hr, "magic decal pipeline");
            }
            if (has_vfx_) {
                ID3DBlob* vs = fxa::compile(kMagicQuadShader, "spfx_mquad", "VSMagicQuad", "vs_5_0", ic.msaa, cache);
                ID3DBlob* ps = fxa::compile(kMagicQuadShader, "spfx_mquad", "PSMagicQuad", "ps_5_0", ic.msaa, cache);
                ID3DBlob* pm = fxa::compile(kMagicQuadShader, "spfx_mquad", "PSMagicMask", "ps_5_0", 1, cache);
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
                    fxa::check(gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), "magic quad pipeline");
                    return pso;
                };
                pso_quad_ = make_q(ps, ic.colour_format, ic.msaa, false);
                pso_mask_ = make_q(pm, ic.mask_format, 1u, true);
                vs->Release(); ps->Release(); pm->Release();
            }
            timer_dec_.init(dev_);
            timer_vfx_.init(dev_);
        } catch (...) { release(); throw; }
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        float dt = f.dt;
        if (!(dt > 0.0f) && fxa::test_dt() > 0.0f) dt = fxa::test_dt();
        if (last_gtime_ > -1e8f && (f.game_time < last_gtime_ - 0.5f || f.game_time - last_gtime_ > 2.0f)) {
            decals_.clear();
            seen_decals_.clear();
        }
        last_gtime_ = f.game_time;
        time_ += dt;
        ++frames_;

        // ---- 1. Persistent full-colour elemental floor craters & solar mandalas (spawned on Blast onset)
        if (has_decals_) {
            for (uint32_t i = 0; i < f.magic_site_count; ++i) {
                const auto& m = f.magic_sites[i];
                if (m.mode != 0u) continue; // Area blasts lay persistent floor craters/mandalas
                auto [it, fresh] = seen_decals_.try_emplace(m.key, frames_);
                it->second = frames_;
                if (!fresh && !m.onset) continue;
                bool dup = false;
                for (const LiveDecal& ld : decals_) {
                    if (ld.cell == (m.element & 3u) && time_ - ld.born < 0.7f) {
                        const float dx = ld.pos[0] - m.feet[0], dz = ld.pos[2] - m.feet[2];
                        if (dx * dx + dz * dz < 16.0f) { dup = true; break; }
                    }
                }
                if (dup) continue;
                LiveDecal ld;
                ld.pos[0] = m.feet[0]; ld.pos[1] = m.feet[1]; ld.pos[2] = m.feet[2];
                ld.half = std::clamp(m.area_radius * 0.42f, 5.8f, 11.5f);
                if (f.adapt.decals < 1.0f) ld.half *= f.adapt.decals;
                ld.height = 4.6f;
                ld.cell = m.element & 3u;
                ld.born = time_ - std::min(m.age, 1.5f);
                ld.life = (ld.cell == 3u) ? 9.5f : 8.5f;
                ld.rot = m.heading + static_cast<float>(fxa::hash32(m.key) % 6283u) * 0.001f;
                if (decals_.size() >= 16u) decals_.erase(decals_.begin());
                decals_.push_back(ld);
            }
            if ((frames_ & 63u) == 0u) {
                for (auto it = seen_decals_.begin(); it != seen_decals_.end();)
                    it = (frames_ - it->second > 120u) ? seen_decals_.erase(it) : std::next(it);
            }
            decals_.erase(std::remove_if(decals_.begin(), decals_.end(),
                                         [&](const LiveDecal& ld) { return time_ - ld.born > ld.life; }),
                          decals_.end());
        }

        // Build GPU decal instances
        decal_gpu_.clear();
        float ax_v[3] = {v.view[0][0], v.view[1][0], v.view[2][0]};
        float ay_v[3] = {v.view[0][1], v.view[1][1], v.view[2][1]};
        float az_v[3] = {v.view[0][2], v.view[1][2], v.view[2][2]};
        normalise(ax_v); normalise(ay_v); normalise(az_v);

        for (const LiveDecal& ld : decals_) {
            const float age = std::max(0.0f, time_ - ld.born);
            const float in = std::clamp((age + 0.04f) / 0.14f, 0.0f, 1.0f);
            const float out0 = 0.58f * ld.life;
            const float out = age > out0 ? (1.0f - std::clamp((age - out0) / (ld.life - out0), 0.0f, 1.0f)) : 1.0f;
            const float op = in * out * out;
            if (op <= 0.004f) continue;
            MagicDecalGpu g{};
            to_view(v, ld.pos, g.c);
            g.c[3] = static_cast<float>(ld.cell);
            for (int k = 0; k < 3; ++k) { g.ax[k] = ax_v[k]; g.ay[k] = ay_v[k]; g.az[k] = az_v[k]; }
            const float grow = 0.72f + 0.28f * std::clamp(age / 0.22f, 0.0f, 1.0f);
            g.ax[3] = ld.half * grow; g.ay[3] = ld.height; g.az[3] = ld.half * grow;
            g.gc[0] = 1.0f; g.gc[1] = 1.0f; g.gc[2] = 1.0f; g.gc[3] = op;
            const float cool = std::exp(-age / 2.8f);
            const float hdr_peak = (ld.cell == 2u) ? 1.25f : (ld.cell == 1u) ? 1.18f : 1.12f;
            g.prm[0] = hdr_peak * (0.34f + 0.66f * cool) * (quality_ ? 1.08f : 1.0f);
            g.prm[1] = ld.rot + (ld.cell == 2u ? age * 0.14f : 0.0f);
            g.prm[2] = (ld.cell == 2u) ? 0.0f : 0.94f; // Light mandala has no dark scorch; Fire/Electric/Acid crack & scorch stone
            g.prm[3] = cool;
            decal_gpu_.push_back(g);
        }
        decal_cb_ = MagicDecalCB{};
        std::memcpy(decal_cb_.vproj, v.vproj, 16);
        decal_cb_.scr[0] = v.game_w; decal_cb_.scr[1] = v.game_h; decal_cb_.scr[2] = v.near_z; decal_cb_.scr[3] = static_cast<float>(decal_gpu_.size());
        decal_cb_.tgt[0] = static_cast<float>(v.width); decal_cb_.tgt[1] = static_cast<float>(v.height);
        decal_cb_.tgt[2] = 1.0f / std::max(1u, v.width); decal_cb_.tgt[3] = 1.0f / std::max(1u, v.height);
        decal_cb_.tm[0] = v.jitter[0]; decal_cb_.tm[1] = v.jitter[1]; decal_cb_.tm[2] = time_;
        for (int k = 0; k < 3; ++k) decal_cb_.upv[k] = ay_v[k];

        // ---- 2. 3D World-Space Magic Rings, Core Novas & Per-Character Arcane Cast Sigils
        quad_gpu_.clear();
        if (has_vfx_) {
            const float cam_r[3] = {1.0f, 0.0f, 0.0f};
            const float cam_u[3] = {0.0f, 1.0f, 0.0f};
            auto push_ground = [&](const float wpos[3], uint8_t cell, float rad, float rot,
                                   const float rgb[3], float op, bool mono, float shimmer) {
                if (op <= 0.005f || rad <= 0.05f || quad_gpu_.size() >= 128u) return;
                MagicQuadGpu q{};
                to_view(v, wpos, q.c);
                if (q.c[2] <= v.near_z * 1.1f) return;
                q.c[3] = static_cast<float>(cell);
                for (int k = 0; k < 3; ++k) { q.u_axis[k] = ax_v[k]; q.v_axis[k] = az_v[k]; }
                q.u_axis[3] = rad; q.v_axis[3] = rad;
                q.col[0] = rgb[0]; q.col[1] = rgb[1]; q.col[2] = rgb[2]; q.col[3] = op;
                q.prm[0] = rot; q.prm[1] = -2.2f; q.prm[2] = mono ? 1.0f : 0.0f; q.prm[3] = shimmer;
                quad_gpu_.push_back(q);
            };
            auto push_billboard = [&](const float wpos[3], uint8_t cell, float rad, float rot,
                                      const float rgb[3], float op, bool mono, float soft_band) {
                if (op <= 0.005f || rad <= 0.05f || quad_gpu_.size() >= 128u) return;
                MagicQuadGpu q{};
                to_view(v, wpos, q.c);
                if (q.c[2] <= v.near_z * 1.1f) return;
                q.c[3] = static_cast<float>(cell);
                for (int k = 0; k < 3; ++k) { q.u_axis[k] = cam_r[k]; q.v_axis[k] = cam_u[k]; }
                q.u_axis[3] = rad; q.v_axis[3] = rad;
                q.col[0] = rgb[0]; q.col[1] = rgb[1]; q.col[2] = rgb[2]; q.col[3] = op;
                q.prm[0] = rot; q.prm[1] = soft_band; q.prm[2] = mono ? 1.0f : 0.0f; q.prm[3] = time_;
                quad_gpu_.push_back(q);
            };

            const float hdr_k = quality_ ? 1.08f : 1.0f;
            for (uint32_t i = 0; i < f.magic_site_count; ++i) {
                const auto& m = f.magic_sites[i];
                const uint8_t el = m.element & 3u;
                const auto& es = gdl::scene_render::kMagicElementStyle[el];
                const auto& cs = gdl::scene_render::magic_char_style(m.char_kind);
                const float age = m.age;
                const float inten = m.intensity;

                // Blend element hue + character signature accent so the crest reads with razor-sharp detail (never white-clipped!)
                float crest_col[3];
                float twin_col[3];
                for (int k = 0; k < 3; ++k) {
                    crest_col[k] = (0.50f * es.primary_rgb[k] + 0.50f * cs.accent_rgb[k]) * 1.18f * hdr_k;
                    twin_col[k]  = (0.40f * es.primary_rgb[k] + 0.60f * cs.twin_rgb[k]) * 1.10f * hdr_k;
                }
                const float ring_hdr[3] = {1.25f * hdr_k, 1.25f * hdr_k, 1.25f * hdr_k};
                const float nova_hdr[3] = {1.32f * hdr_k, 1.32f * hdr_k, 1.32f * hdr_k};

                const float ground_lo[3] = {m.feet[0], m.feet[1] + 0.16f, m.feet[2]};
                const float ground_hi[3] = {m.feet[0], m.feet[1] + 0.44f, m.feet[2]};
                const float torso[3]     = {m.pos[0], std::max(m.pos[1], m.feet[1] + 2.1f), m.pos[2]};

                if (m.mode == 0u) {
                    // ---- MAGIC AREA BLAST:
                    // 1. Character's Iconic Arcane Cast Sigil flaring wide beneath the blast!
                    if (age < 1.55f) {
                        const float t_c = std::clamp(age / 1.55f, 0.0f, 1.0f);
                        const float c_in = std::clamp((age + 0.03f) / 0.09f, 0.0f, 1.0f);
                        const float c_out = std::pow(1.0f - t_c, 1.25f);
                        const float c_rad = std::clamp(m.area_radius * 0.30f, 5.0f, 8.6f) * cs.crest_scale * (0.52f + 0.56f * std::sqrt(c_in) + 0.18f * t_c);
                        push_ground(ground_lo, cs.crest_cell, c_rad, m.heading + age * cs.spin_rate, crest_col, c_in * c_out * 0.86f, true, time_);
                        if (cs.is_twin) {
                            // Alter-ego twin harmonic counter-rotating outer arcane seal!
                            const float tw_pos[3] = {m.feet[0], m.feet[1] + 0.28f, m.feet[2]};
                            push_ground(tw_pos, cs.crest_cell, c_rad * 1.28f, m.heading - age * cs.spin_rate * 1.35f + 0.785f,
                                        twin_col, c_in * c_out * 0.68f, true, time_ + 1.7f);
                        }
                    }
                    // 2. Twin staggered expanding painted 3D Elemental Shockwave Rings sweeping wide around the crest!
                    for (int wave = 0; wave < 2; ++wave) {
                        const float wa = age - static_cast<float>(wave) * 0.10f;
                        const float wlife = wave == 0 ? 0.88f : 1.08f;
                        if (wa < 0.0f || wa > wlife) continue;
                        const float wt = wa / wlife;
                        const float ease = 1.0f - (1.0f - wt) * (1.0f - wt);
                        const float r_max = std::clamp(m.area_radius * (wave == 0 ? 0.84f : 0.68f), 10.5f, 23.0f);
                        const float rad = 3.2f + (r_max - 3.2f) * ease;
                        const float op = std::clamp((wa + 0.02f) / 0.06f, 0.0f, 1.0f) * std::pow(1.0f - wt, 1.10f) * (wave == 0 ? 0.90f : 0.70f);
                        const float rpos[3] = {m.feet[0], m.feet[1] + 0.34f + 0.42f * static_cast<float>(wave), m.feet[2]};
                        const float rot = (wave == 0 ? 1.0f : -1.25f) * (age * 1.65f) + static_cast<float>(wave) * 1.1f;
                        push_ground(rpos, el, rad, rot, ring_hdr, op, false, time_);
                    }
                    // 3. Punchy initial-impact Elemental Core Supernova Flare (flashes bright on impact then clears so crest & crater shine!)
                    if (age < 0.52f) {
                        const float nt = age / 0.52f;
                        const float n_in = std::clamp((age + 0.02f) / 0.05f, 0.0f, 1.0f);
                        const float strobe = (el == 1u) ? (0.78f + 0.30f * std::fabs(std::sin(age * 42.0f))) : 1.0f;
                        const float n_rad = std::clamp(m.area_radius * 0.22f, 3.4f, 6.4f) * (0.48f + 0.68f * std::sqrt(nt));
                        const float n_op = n_in * std::pow(1.0f - nt, 1.65f) * strobe * 0.78f;
                        push_billboard(torso, static_cast<uint8_t>(4u + el), n_rad, age * (el == 2u ? 0.55f : 1.15f), nova_hdr, n_op, false, 2.2f);
                    }
                } else if (m.mode == 1u) {
                    // ---- THROWN MAGIC SHOT: blazing comet nova + swirling rune ring + trailing character crest pulse
                    const float spin = time_ * 5.2f;
                    const float shot_col[3] = {2.1f * hdr_k, 2.1f * hdr_k, 2.1f * hdr_k};
                    push_billboard(m.pos, static_cast<uint8_t>(4u + el), 2.85f, spin * 0.45f, shot_col, 0.92f * inten, false, 1.4f);
                    push_billboard(m.pos, el, 2.45f, -spin * 0.9f, ring_hdr, 0.78f * inten, false, 1.4f);
                    // Skimming elemental ring on the dungeon floor underneath the flying potion
                    const float skim[3] = {m.pos[0], m.feet[1] + 0.22f, m.pos[2]};
                    push_ground(skim, el, 2.7f, spin, ring_hdr, 0.62f * inten, false, time_);
                    // Character crest flashes briefly at launch
                    if (age < 0.45f) {
                        const float ct = age / 0.45f;
                        push_ground(skim, cs.crest_cell, 3.2f * cs.crest_scale * (0.6f + 0.5f * ct), m.heading + age * cs.spin_rate,
                                    crest_col, (1.0f - ct) * 0.78f, true, time_);
                    }
                } else if (m.mode == 2u) {
                    // ---- TURBO + MAGIC SHIELD RING:
                    // 1. Hero's glowing Character Arcane Crest orbiting cleanly inside the barrier rings
                    const float pulse = 0.88f + 0.14f * std::sin(time_ * 7.5f);
                    const float c_rad = std::clamp(m.radius * 0.66f, 3.6f, 5.4f) * cs.crest_scale;
                    push_ground(ground_lo, cs.crest_cell, c_rad, m.heading + time_ * cs.spin_rate * 1.1f,
                                crest_col, 0.82f * inten * pulse, true, time_);
                    if (cs.is_twin) {
                        push_ground(ground_hi, cs.crest_cell, c_rad * 1.22f, m.heading - time_ * cs.spin_rate * 1.35f,
                                    twin_col, 0.58f * inten * pulse, true, time_ + 1.2f);
                    }
                    // 2. Dual counter-rotating painted 3D Elemental Barrier Rings framing the hero & crest cleanly!
                    const float r_main = std::clamp(m.radius * 1.08f, 5.4f, 8.4f) * (0.95f + 0.06f * std::sin(time_ * 9.0f));
                    const float h1[3] = {m.feet[0], m.feet[1] + 0.44f, m.feet[2]};
                    const float h2[3] = {m.feet[0], m.feet[1] + 1.55f, m.feet[2]};
                    const float sh_hdr[3] = {1.05f * hdr_k, 1.05f * hdr_k, 1.05f * hdr_k};
                    push_ground(h1, el, r_main, time_ * 2.6f, sh_hdr, 0.88f * inten, false, time_);
                    push_ground(h2, el, r_main * 0.86f, -time_ * 3.4f + 1.2f, sh_hdr, 0.68f * inten, false, time_);
                    // 3. Initial shield activation burst nova
                    if (age < 0.40f) {
                        const float st = age / 0.40f;
                        push_billboard(torso, static_cast<uint8_t>(4u + el), 4.0f * (0.5f + 0.60f * st), age * 1.6f,
                                       nova_hdr, (1.0f - st) * 0.72f, false, 1.8f);
                    }
                } else if (m.mode == 3u) {
                    // ---- CAST FLASH / WIND-UP: Hero's Character Arcane Sigil snaps open beneath them + hand nova!
                    const float ct = std::clamp(age / 0.65f, 0.0f, 1.0f);
                    const float c_in = std::clamp((age + 0.02f) / 0.07f, 0.0f, 1.0f);
                    const float c_rad = 4.4f * cs.crest_scale * (0.45f + 0.65f * std::sqrt(c_in));
                    push_ground(ground_lo, cs.crest_cell, c_rad, m.heading + age * cs.spin_rate * 1.6f,
                                crest_col, c_in * (1.0f - ct) * 0.94f, true, time_);
                    if (cs.is_twin) {
                        push_ground(ground_hi, cs.crest_cell, c_rad * 1.24f, m.heading - age * cs.spin_rate * 1.8f,
                                    twin_col, c_in * (1.0f - ct) * 0.70f, true, time_ + 1.5f);
                    }
                    push_billboard(torso, static_cast<uint8_t>(4u + el), 3.4f * (0.4f + 0.7f * ct), age * 2.2f,
                                   nova_hdr, c_in * (1.0f - ct) * 0.78f, false, 1.5f);
                } else if (m.mode == 4u) {
                    // ---- LIGHT BLAST ORBITING ORBS (MP_LIGHTREVOLVE)
                    push_billboard(m.pos, 6u, 3.6f, time_ * 1.8f, nova_hdr, 0.75f * inten, false, 1.8f);
                }
            }
        }
        quad_cb_ = MagicQuadCB{};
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
            void* cbp = x.upload(x.user, sizeof(MagicDecalCB), &cb_gpu);
            void* dp  = x.upload(x.user, static_cast<uint32_t>(decal_gpu_.size() * sizeof(MagicDecalGpu)), &d_gpu);
            if (!cbp || !dp) return;
            std::memcpy(cbp, &decal_cb_, sizeof decal_cb_);
            std::memcpy(dp, decal_gpu_.data(), decal_gpu_.size() * sizeof(MagicDecalGpu));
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
            void* cbp = x.upload(x.user, sizeof(MagicQuadCB), &cb_gpu);
            void* qp  = x.upload(x.user, static_cast<uint32_t>(quad_gpu_.size() * sizeof(MagicQuadGpu)), &q_gpu);
            if (!cbp || !qp) return;
            std::memcpy(cbp, &quad_cb_, sizeof quad_cb_);
            std::memcpy(qp, quad_gpu_.data(), quad_gpu_.size() * sizeof(MagicQuadGpu));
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
        void* cbp = x.upload(x.user, sizeof(MagicQuadCB), &cb_gpu);
        void* qp  = x.upload(x.user, static_cast<uint32_t>(quad_gpu_.size() * sizeof(MagicQuadGpu)), &q_gpu);
        if (!cbp || !qp) return;
        std::memcpy(cbp, &quad_cb_, sizeof quad_cb_);
        std::memcpy(qp, quad_gpu_.data(), quad_gpu_.size() * sizeof(MagicQuadGpu));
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
    ~MagicLayer() override { release(); }

private:
    struct LiveDecal {
        float pos[3] = {}, half = 6.0f, height = 4.0f, born = 0.0f, life = 8.5f, rot = 0.0f;
        uint8_t cell = 0;
    };
    static void to_view(const SpfxView& v, const float w[3], float out[3]) {
        for (int r = 0; r < 3; ++r)
            out[r] = v.view[r][0] * w[0] + v.view[r][1] * w[1] + v.view[r][2] * w[2] + v.view[r][3];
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
    MagicDecalCB decal_cb_{};
    MagicQuadCB quad_cb_{};
    std::vector<LiveDecal> decals_;
    std::unordered_map<uint64_t, uint64_t> seen_decals_;
    std::vector<MagicDecalGpu> decal_gpu_;
    std::vector<MagicQuadGpu> quad_gpu_;
};

} // namespace fxm

inline std::unique_ptr<SpfxLayer> make_spfx_layer_magic() { return std::make_unique<fxm::MagicLayer>(); }

} // namespace gdl::spfx
