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
#include "scene_pso.h"

namespace gdl::scene_render {

struct GradeCB {
    float rt[4];       // width, height, 1/width, 1/height
    float cfg[4];      // grade_strength (0..1), sssss_on (0/1), near_z, vignette_strength
    float shd[4];      // shadow split-tone rgb, s_curve_strength
    float hlt[4];      // highlight split-tone rgb, saturation_boost
    float ext[4];      // depth (gamma of the luminance, > 1 = deeper mids), black point, vibrance of muted colours, unused
};

struct RealmGradeProfile {
    float shadow[3];
    float highlight[3];
    float contrast;
    float saturation;
    float vignette;
    float depth;       // gamma of the luminance: the mids and shadows sink, the lights stay
    float black;       // black point: this level of the picture becomes black (takes the haze off the shadows)
    float vibrance;    // extra saturation of muted colours only (stone, cloth, earth): rich without neon effects
};

// Enhanced world style (2026-12-08): one dark, rich grade per realm. Shadows fall to a cold or coloured near-black, the
// lights of the realm (torch, lava, moon, frost) keep a warm or vivid core, muted surfaces gain colour, the frame closes in.
// Development override (factors on the realm's values): GDL_SCENE_GRADE_TUNE="contrast,saturation,vignette,depth,black,vibrance,tint"
inline RealmGradeProfile realm_grade_profile(uint32_t realm) {
    RealmGradeProfile g;
    switch (realm) {
        //            shadow tint            highlight tint         contr  sat    vign   depth  black   vibr
        case 1:  g = {{0.84f, 0.93f, 1.12f}, {1.10f, 1.00f, 0.86f}, 0.31f, 1.10f, 0.30f, 1.12f, 0.012f, 0.26f}; break; // Castle: cold slate night / candle amber
        case 2:  g = {{0.88f, 0.90f, 1.10f}, {1.12f, 0.98f, 0.84f}, 0.32f, 1.12f, 0.30f, 1.12f, 0.012f, 0.26f}; break; // Mountain: ash blue / forge copper
        case 3:  g = {{0.92f, 0.86f, 1.10f}, {1.12f, 1.00f, 0.82f}, 0.29f, 1.12f, 0.26f, 1.10f, 0.011f, 0.28f}; break; // Desert: dusk violet / burnt gold
        case 4:  g = {{0.80f, 1.00f, 0.96f}, {1.08f, 1.04f, 0.84f}, 0.31f, 1.12f, 0.30f, 1.14f, 0.012f, 0.26f}; break; // Forest: black emerald / lantern gold
        case 5:  g = {{0.88f, 0.92f, 1.08f}, {1.12f, 1.00f, 0.84f}, 0.31f, 1.10f, 0.30f, 1.12f, 0.012f, 0.26f}; break; // Temple: crypt slate / torch gold
        case 6:  g = {{1.00f, 0.80f, 0.92f}, {1.14f, 0.94f, 0.80f}, 0.34f, 1.14f, 0.32f, 1.14f, 0.013f, 0.22f}; break; // Underworld: obsidian plum / hellfire
        case 7:  g = {{0.80f, 0.92f, 1.14f}, {1.10f, 1.00f, 0.84f}, 0.32f, 1.10f, 0.32f, 1.14f, 0.013f, 0.26f}; break; // Town: moonlit Prussian blue / lantern
        case 8:  g = {{0.86f, 0.90f, 1.06f}, {1.12f, 0.96f, 0.84f}, 0.32f, 1.08f, 0.32f, 1.14f, 0.013f, 0.24f}; break; // Battlefield: siege ash / ember
        case 9:  g = {{0.78f, 0.94f, 1.18f}, {1.00f, 1.03f, 1.08f}, 0.29f, 1.10f, 0.26f, 1.10f, 0.011f, 0.26f}; break; // Ice: deep sapphire / frost
        case 10: g = {{0.92f, 0.82f, 1.16f}, {1.08f, 0.98f, 1.04f}, 0.31f, 1.14f, 0.30f, 1.12f, 0.012f, 0.28f}; break; // Dream: velvet violet / moon rose
        case 11: g = {{0.84f, 0.92f, 1.14f}, {1.12f, 1.02f, 0.86f}, 0.29f, 1.10f, 0.26f, 1.10f, 0.011f, 0.26f}; break; // Sky: storm slate / cloud-break gold
        default: g = {{0.88f, 0.93f, 1.10f}, {1.08f, 1.00f, 0.88f}, 0.27f, 1.08f, 0.24f, 1.09f, 0.010f, 0.22f}; break; // Hub / fallback
    }
    static const std::array<float, 7> tune = [] {
        std::array<float, 7> k{1, 1, 1, 1, 1, 1, 1};
        if (const char* e = std::getenv("GDL_SCENE_GRADE_TUNE"))
            std::sscanf(e, "%f,%f,%f,%f,%f,%f,%f", &k[0], &k[1], &k[2], &k[3], &k[4], &k[5], &k[6]);
        return k;
    }();
    g.contrast *= tune[0]; g.saturation = 1.0f + (g.saturation - 1.0f) * tune[1]; g.vignette *= tune[2];
    g.depth = 1.0f + (g.depth - 1.0f) * tune[3]; g.black *= tune[4]; g.vibrance *= tune[5];
    for (int k = 0; k < 3; ++k) { g.shadow[k] = 1.0f + (g.shadow[k] - 1.0f) * tune[6]; g.highlight[k] = 1.0f + (g.highlight[k] - 1.0f) * tune[6]; }
    return g;
}

static constexpr const char* kGradeShader = R"HLSL(
cbuffer GradeCB : register(b0) {
    float4 rt;
    float4 cfg;
    float4 shd;
    float4 hlt;
    float4 ext;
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

    // 2. Enhanced world style: black point, depth, per-realm split tone, filmic contrast, rich colour, closing frame
    float gstr = saturate(cfg.x);
    if (gstr > 0.001) {
        // black point: the level the haze and the flat fill leave in the shadows becomes black (soft, no clipped step)
        float bp = ext.y * gstr;
        float l0 = dot(c, float3(0.2126, 0.7152, 0.0722));
        float l1 = max(l0 - bp, 0.0) / (1.0 - bp);
        l1 = lerp(l1, l0, smoothstep(0.35, 0.80, l0));              // the lights are not moved
        float3 g = c * (l1 / max(l0, 1e-4));
        // depth: the mids and shadows sink (gamma of the luminance), the lights keep their level
        float gl = dot(g, float3(0.2126, 0.7152, 0.0722));
        float dl = pow(max(gl, 1e-5), lerp(1.0, ext.x, gstr));
        g *= dl / max(gl, 1e-4);
        // split tone: realm colour in the shadows, the colour of the realm's light in the highlights, neutral mid-anchor
        float lum = dl;
        float sh_w = 1.0 - smoothstep(0.04, 0.46, lum);
        float hi_w = smoothstep(0.34, 0.86, lum);
        float3 tint = lerp(float3(1.0, 1.0, 1.0), shd.rgb, sh_w * gstr) *
                      lerp(float3(1.0, 1.0, 1.0), hlt.rgb, hi_w * gstr);
        tint /= max(dot(tint, float3(0.2126, 0.7152, 0.0722)), 1e-3);   // a tint changes the colour, not the level
        g *= tint;
        // filmic S-curve about the mid tones
        gl = dot(g, float3(0.2126, 0.7152, 0.0722));
        float sc = gl * gl * (3.0 - 2.0 * gl);
        float target_l = lerp(gl, sc, shd.w * gstr * smoothstep(0.0, 0.22, gl));   // the toe is not crushed twice (depth already sank it)
        // highlight roll-off above 0.84 so runes, torches and lava keep a coloured core instead of clipping white
        float shoulder = target_l > 0.84 ? (0.84 + (target_l - 0.84) / (1.0 + (target_l - 0.84) * 0.75 * gstr)) : target_l;
        g *= shoulder / max(gl, 1e-4);
        // rich colour: vibrance lifts muted colours (stone, cloth, earth) most, vivid effects least; then the realm's saturation
        float fl = dot(g, float3(0.2126, 0.7152, 0.0722));
        float mx = max(g.r, max(g.g, g.b)), mn = min(g.r, min(g.g, g.b));
        float cs = (mx - mn) / max(mx, 1e-4);
        float sat = lerp(1.0, hlt.w, gstr) * (1.0 + ext.z * gstr * (1.0 - cs) * (1.0 - smoothstep(0.70, 0.98, fl)));
        g = max(lerp(fl.xxx, g, sat), 0.0);
        // the frame closes in on the arena
        float2 d = i.uv * 2.0 - 1.0;
        float vig = 1.0 - cfg.w * gstr * saturate(dot(d, d) * 0.52 - 0.14);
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
            if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) &&
                    std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n) &&
                    gdl::shader_cache_valid_dxbc(blob->GetBufferPointer(), static_cast<size_t>(n))) {      // (a damaged file is compiled again)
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
        const HRESULT hr_pso = gdl::pso::create_graphics(dev, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso));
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
