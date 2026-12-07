#pragma once
// Skin-masked Jimenez Separable Subsurface Scattering (SSSSS) and Per-Realm SDR Cinematic Color Grading.
// Runs right after exposure/bloom and BEFORE the 2D HUD pass on 3D gameplay/hub frames only, so HUD panels,
// health bars, text, menus, and attract screens stay 100% untouched. Pure SDR (zero HDR dependency).
#include <d3d12.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "shader_disk_cache.h"

namespace gdl::scene_render {

struct GradeCB {
    float rt[4];       // width, height, 1/width, 1/height
    float cfg[4];      // grade_strength (0..1), sssss_on (0/1), near_z, vignette_strength
    float shd[4];      // shadow split-tone rgb, s_curve_strength
    float hlt[4];      // highlight split-tone rgb, saturation_boost
};

struct RealmGradeProfile {
    float shadow[3];
    float highlight[3];
    float contrast;
    float saturation;
    float vignette;
};

inline RealmGradeProfile realm_grade_profile(uint32_t realm) {
    // Curated per-realm dark gothic fantasy SDR split-toning & contrast (all values restrained to preserve readability)
    switch (realm) {
        case 1:  return {{0.94f, 0.97f, 1.05f}, {1.05f, 1.00f, 0.93f}, 0.14f, 1.04f, 0.10f}; // Castle: twilight slate / candle amber
        case 2:  return {{0.95f, 0.94f, 1.03f}, {1.07f, 0.99f, 0.90f}, 0.16f, 1.05f, 0.11f}; // Mountain: volcanic ash / forge copper
        case 3:  return {{0.97f, 0.94f, 1.03f}, {1.06f, 1.01f, 0.91f}, 0.13f, 1.04f, 0.08f}; // Desert: dusk violet / sun-baked ochre
        case 4:  return {{0.92f, 1.01f, 0.99f}, {1.03f, 1.02f, 0.93f}, 0.14f, 1.05f, 0.10f}; // Forest: haunted emerald / mossy gold
        case 5:  return {{0.95f, 0.97f, 1.03f}, {1.06f, 1.01f, 0.92f}, 0.14f, 1.04f, 0.09f}; // Temple: antique bronze-slate / torch gold
        case 6:  return {{0.98f, 0.91f, 0.99f}, {1.08f, 0.96f, 0.89f}, 0.17f, 1.05f, 0.12f}; // Underworld: obsidian plum / hellfire crimson
        case 7:  return {{0.91f, 0.96f, 1.06f}, {1.05f, 1.00f, 0.92f}, 0.15f, 1.04f, 0.11f}; // Town: moonlit Prussian blue / lantern gold
        case 8:  return {{0.94f, 0.96f, 1.02f}, {1.05f, 0.98f, 0.92f}, 0.15f, 1.03f, 0.11f}; // Battlefield: siege ash / ember bronze
        case 9:  return {{0.90f, 0.97f, 1.08f}, {1.01f, 1.02f, 1.04f}, 0.13f, 1.03f, 0.08f}; // Ice: glacial sapphire / frost silver
        case 10: return {{0.97f, 0.92f, 1.07f}, {1.04f, 0.99f, 1.02f}, 0.14f, 1.05f, 0.10f}; // Dream: velvet violet / moon rose
        case 11: return {{0.93f, 0.97f, 1.06f}, {1.06f, 1.01f, 0.93f}, 0.13f, 1.04f, 0.08f}; // Sky: storm slate / cloud-break gold
        default: return {{0.95f, 0.97f, 1.04f}, {1.04f, 1.00f, 0.94f}, 0.12f, 1.03f, 0.08f}; // Hub / fallback
    }
}

static constexpr const char* kGradeShader = R"HLSL(
cbuffer GradeCB : register(b0) {
    float4 rt;
    float4 cfg;
    float4 shd;
    float4 hlt;
};
Texture2D<float4> src_col : register(t0);
Texture2D<float4> mat_tex : register(t1);
Texture2D<float>  dep_tex : register(t2);
SamplerState s_lin : register(s0);

struct VsOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VsOut VSGrade(uint id : SV_VertexID) {
    VsOut o;
    float2 p = float2((id << 1) & 2u, id & 2u);
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = float2(p.x, 1.0 - p.y);
    return o;
}

float view_z_at(int2 px, int2 lim) {
    float d = dep_tex.Load(int3(clamp(px, int2(0, 0), lim), 0));
    return d > 1e-7 ? cfg.z / d : 1e6;
}

float4 PSGrade(VsOut i) : SV_Target0 {
    int2 px = int2(i.pos.xy);
    int2 lim = int2(rt.xy) - int2(1, 1);
    float4 src = src_col.Load(int3(px, 0));
    float3 c = src.rgb;

    // 1. Skin-masked Jimenez bilateral subsurface scattering (touches ONLY character skin pixels: material.r in 32..39/255)
    if (cfg.y > 0.5) {
        int mat_id = (int)round(mat_tex.Load(int3(px, 0)).r * 255.0);
        if (mat_id >= 32 && mat_id <= 39) {
            float skin_w = saturate((float)(mat_id - 31) * 0.125);
            float z0 = view_z_at(px, lim);
            float rad = clamp(3.2 / max(z0, 2.5), 0.75, 3.0) * (rt.y / 720.0);
            static const float2 dirs[8] = {
                float2( 1.0,  0.0), float2(-1.0,  0.0), float2( 0.0,  1.0), float2( 0.0, -1.0),
                float2( 0.7071,  0.7071), float2(-0.7071,  0.7071), float2( 0.7071, -0.7071), float2(-0.7071, -0.7071)
            };
            static const float gauss[2] = { 0.48, 0.24 };
            // Jimenez RGB diffusion profile: red scatters furthest, green medium, blue stays sharp
            const float3 profile_r1 = float3(1.00, 0.44, 0.24);
            const float3 profile_r2 = float3(0.82, 0.22, 0.09);
            float3 acc = c * 1.45;
            float3 wsum = float3(1.45, 1.45, 1.45);
            [unroll] for (int ring = 0; ring < 2; ++ring) {
                float r = rad * (ring == 0 ? 0.55 : 1.15);
                float3 prof = (ring == 0 ? profile_r1 : profile_r2) * gauss[ring];
                [unroll] for (int k = 0; k < 8; ++k) {
                    int2 q = clamp(int2(round(float2(px) + dirs[k] * r)), int2(0, 0), lim);
                    int qid = (int)round(mat_tex.Load(int3(q, 0)).r * 255.0);
                    if (qid >= 32 && qid <= 39) {
                        float zq = view_z_at(q, lim);
                        float dw = exp(-abs(zq - z0) * 3.8);
                        float3 w = prof * dw;
                        acc += src_col.Load(int3(q, 0)).rgb * w;
                        wsum += w;
                    }
                }
            }
            float3 scattered = acc / max(wsum, float3(1e-4, 1e-4, 1e-4));
            c = lerp(c, scattered, skin_w * 0.62);
        }
    }

    // 2. Per-realm SDR cinematic dark-fantasy split-toning, restrained S-curve contrast & subtle vignette
    float gstr = saturate(cfg.x);
    if (gstr > 0.001) {
        float lum = dot(c, float3(0.2126, 0.7152, 0.0722));
        // Split-tone tinting: cool realm shadows vs warm torch/realm highlights, neutral mid-anchor
        float sh_w = (1.0 - smoothstep(0.06, 0.52, lum)) * smoothstep(0.005, 0.05, lum);
        float hi_w = smoothstep(0.36, 0.88, lum);
        float3 tint = lerp(float3(1.0, 1.0, 1.0), shd.rgb, sh_w * gstr) *
                      lerp(float3(1.0, 1.0, 1.0), hlt.rgb, hi_w * gstr);
        float3 g = c * tint;
        // Restrained filmic SDR S-curve that protects deep dungeon shadow readability and softly rolls off bright peaks
        float gl = dot(g, float3(0.2126, 0.7152, 0.0722));
        float sc = gl * gl * (3.0 - 2.0 * gl);
        float toe_protect = smoothstep(0.02, 0.16, gl);
        float target_l = lerp(gl, sc, shd.w * gstr * toe_protect);
        // Gentle SDR highlight roll-off above 0.84 so glowing runes/torches retain warm core colour instead of clipping white
        float shoulder = target_l > 0.84 ? (0.84 + (target_l - 0.84) / (1.0 + (target_l - 0.84) * 0.75 * gstr)) : target_l;
        g *= shoulder / max(gl, 1e-4);
        // Subtle saturation polish (protecting already-vivid magic effects from clipping)
        float fl = dot(g, float3(0.2126, 0.7152, 0.0722));
        float sat = lerp(1.0, hlt.w, gstr * (1.0 - smoothstep(0.65, 0.95, fl)));
        g = max(lerp(fl.xxx, g, sat), 0.0);
        // Subtle gothic edge vignette pulling eye into the arena
        float2 d = i.uv * 2.0 - 1.0;
        float vig = 1.0 - cfg.w * gstr * saturate(dot(d, d) * 0.52 - 0.18);
        c = saturate(g * vig);
    }
    return float4(c, src.a);
}
)HLSL";

struct GradePass {
    ID3D12RootSignature* root = nullptr;
    ID3D12PipelineState* pso = nullptr;
    bool ready = false;

    void release() {
        if (pso) { pso->Release(); pso = nullptr; }
        if (root) { root->Release(); root = nullptr; }
        ready = false;
    }
    ~GradePass() { release(); }

    static ID3DBlob* compile_shader(const char* entry, const char* target, const std::string& cache_dir) {
        std::string cache;
        if (!cache_dir.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (const char* p = kGradeShader; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            for (const char* p = entry; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char name[96];
            std::snprintf(name, sizeof name, "/grade_%s_%016llx.cso", entry, static_cast<unsigned long long>(h));
            cache = cache_dir + name;
            if (FILE* f = std::fopen(cache.c_str(), "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) &&
                    std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) {
                    std::fclose(f);
                    return blob;
                }
                if (blob) blob->Release();
                std::fclose(f);
            }
        }
        ID3DBlob *code = nullptr, *err = nullptr;
        const HRESULT hr = D3DCompile(kGradeShader, std::strlen(kGradeShader), "scene_grade", nullptr, nullptr,
                                      entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
        if (FAILED(hr)) {
            std::fprintf(stderr, "scene grade: %s compile failed: %s\n", entry,
                         err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            if (err) err->Release();
            return nullptr;
        }
        if (err) err->Release();
        if (!cache.empty() && code)
            gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }

    bool init(ID3D12Device* dev, DXGI_FORMAT colour_fmt, unsigned msaa, const std::string& cache_dir) {
        release();
        if (!dev) return false;
        D3D12_DESCRIPTOR_RANGE r0{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE r1{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0};
        D3D12_DESCRIPTOR_RANGE r2{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2, 0, 0};
        D3D12_ROOT_PARAMETER p[4]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[0].Constants = {0, 0, sizeof(GradeCB) / 4};
        p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable = {1, &r0}; p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].DescriptorTable = {1, &r1}; p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[3].DescriptorTable = {1, &r2}; p[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC samp{};
        samp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU = samp.AddressV = samp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.ShaderRegister = 0; samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd{4, p, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ID3DBlob *sig = nullptr, *err = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            if (err) err->Release();
            return false;
        }
        if (err) err->Release();
        const HRESULT hr_rs = dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                       __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root));
        sig->Release();
        if (FAILED(hr_rs)) return false;

        ID3DBlob* vs = compile_shader("VSGrade", "vs_5_0", cache_dir);
        ID3DBlob* ps = compile_shader("PSGrade", "ps_5_0", cache_dir);
        if (!vs || !ps) { if (vs) vs->Release(); if (ps) ps->Release(); release(); return false; }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root;
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = colour_fmt;
        d.SampleDesc.Count = msaa;
        const HRESULT hr_pso = dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState),
                                                                reinterpret_cast<void**>(&pso));
        vs->Release(); ps->Release();
        if (FAILED(hr_pso)) { release(); return false; }
        ready = true;
        return true;
    }

    void draw(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
              D3D12_GPU_DESCRIPTOR_HANDLE col_srv, D3D12_GPU_DESCRIPTOR_HANDLE mat_srv,
              D3D12_GPU_DESCRIPTOR_HANDLE dep_srv, const D3D12_VIEWPORT& vp,
              const D3D12_RECT& sc, const GradeCB& cb) const {
        if (!ready) return;
        cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &sc);
        cmd->SetGraphicsRootSignature(root);
        cmd->SetPipelineState(pso);
        cmd->SetGraphicsRoot32BitConstants(0, sizeof(GradeCB) / 4, &cb, 0);
        cmd->SetGraphicsRootDescriptorTable(1, col_srv);
        cmd->SetGraphicsRootDescriptorTable(2, mat_srv);
        cmd->SetGraphicsRootDescriptorTable(3, dep_srv);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(3, 1, 0, 0);
    }
};

} // namespace gdl::scene_render
