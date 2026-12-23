#pragma once
// L2 lights of special_fx, raster path (docs/EFFECTS_OVERHAUL_PLAN.md §6.3): the unshadowed effect lights lit onto the
// opaque scene from the depth buffer. One instanced draw for all lights of the frame: a view-facing quad around each
// light's sphere; the pixel shader rebuilds the surface point and its normal from the depth and adds illumination:
// albedo x light x falloff x N.L, with the drawn picture standing in for the albedo (dst + dst * light). The light colour is
// at most 60 % saturated (spfx_core.h kLightWhite) and its per-channel gain is clamped (tm.w, kLightMaxGain), so a red light
// warms a grey floor instead of repainting it and dark texels stay dark. Shadowed lights (high, with
// ray-traced lighting) go through the ray-traced light list instead and are skipped here.

#include "shader_disk_cache.h"
#include "../scene_pso.h"
#include "spfx_api.h"
#include "frame_contexts.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace gdl::spfx {

inline const char* const kSpfxLightShader = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer LightCB : register(b0) {
    float4 vproj;      // xscale, yscale, xcenter, ycenter
    float4 scr;        // game width, 384, near, count
    float4 tgt;        // width, height, 1 / width, 1 / height
    float4 tm;         // jitter ndc xy, gain per unit of light peak, maximum gain per light
    float4 lpos[32];   // view position, range
    float4 lcol[32];   // rgb * intensity, -
};
#if SP_SAMPLES > 1
Texture2DMS<float> depth_tex : register(t0);
#else
Texture2D<float> depth_tex : register(t0);
#endif
struct Vs { float4 pos : SV_Position; nointerpolation uint li : TEXCOORD0; };
static const float2 quad[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};
float4 project(float3 v) {
    float sxz = v.x * vproj.x + vproj.z * v.z, syz = v.y * vproj.y + vproj.w * v.z;
    float4 p = float4(sxz * 2.0 / scr.x - v.z, syz * 2.0 / scr.y - v.z, scr.z, v.z);
    p.xy += tm.xy * p.w;
    return p;
}
Vs VSLight(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Vs o;
    o.li = iid;
    const float3 c = lpos[iid].xyz;
    const float r = lpos[iid].w;
    if (c.z + r <= scr.z * 2.6) { o.pos = float4(2, 2, 2, 1); return o; }       // wholly behind the camera
    if (c.z - r <= scr.z * 2.6) { o.pos = float4(quad[vid], 0.5, 1.0); return o; } // the camera is inside the light: full screen
    // a quad in front of the sphere that covers its silhouette (no depth test: the shader tests the scene point)
    const float zq = c.z - r;
    const float k = zq / c.z;
    o.pos = project(float3((c.xy + quad[vid] * r * 1.35) * k, zq));
    return o;
}
float scene_depth(int2 p) {
#if SP_SAMPLES > 1
    return depth_tex.Load(p, 0);
#else
    return depth_tex.Load(int3(p, 0));
#endif
}
float3 scene_point(float2 px, float z) {
    float2 ndc = float2(px.x * tgt.z * 2.0 - 1.0, 1.0 - px.y * tgt.w * 2.0) - tm.xy;
    float sx = (ndc.x + 1.0) * scr.x * 0.5, sy = (ndc.y + 1.0) * scr.y * 0.5;
    return float3((sx - vproj.z) / vproj.x * z, (sy - vproj.w) / vproj.y * z, z);
}
float4 PSLight(Vs i) : SV_Target {
    const int2 px = int2(i.pos.xy);
    const float d = scene_depth(px);
    float z = d > 1e-9 ? scr.z / d : 1e30;
    const float3 P = scene_point(i.pos.xy, min(z, 1e6));
    const float3 n = normalize(cross(ddy(P), ddx(P)) + 1e-9);
    if (d <= 1e-9) return float4(0, 0, 0, 0);
    const float3 L = lpos[i.li].xyz - P;
    const float r = lpos[i.li].w;
    const float dist2 = dot(L, L);
    if (dist2 >= r * r) return float4(0, 0, 0, 0);
    const float f = saturate(1.0 - dist2 / (r * r));
    const float atten = f * f;
    const float ndl = saturate(dot(n, L * rsqrt(max(dist2, 1e-6))) * 0.85 + 0.15);
    // lcol = colour (peak 1, <= 60 % saturated) x intensity; the gain of one light never exceeds tm.w in any channel
    return float4(min(lcol[i.li].rgb * (atten * ndl * tm.z), tm.w), 0.0);
}
)HLSL";

struct SpfxLightCB {
    float vproj[4], scr[4], tgt[4], tm[4];
    float lpos[32][4], lcol[32][4];
};
static_assert(sizeof(SpfxLightCB) == 64 + 1024);

class SpfxLightPass {
public:
    SpfxLightPass(ID3D12Device* device, unsigned msaa, const std::string& cache_dir) : dev_(device), msaa_(msaa), cache_(cache_dir) {
        dev_->AddRef();
        try {
            build_root();
            ID3DBlob* vs = compile("VSLight", "vs_5_0");
            ID3DBlob* ps = nullptr;
            try { ps = compile("PSLight", "ps_5_0"); } catch (...) { vs->Release(); throw; }   // the vertex blob would leak on a pixel shader error
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
            d.pRootSignature = root_;
            d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
            b.BlendEnable = TRUE;
            b.SrcBlend = D3D12_BLEND_DEST_COLOR; b.DestBlend = D3D12_BLEND_ONE; b.BlendOp = D3D12_BLEND_OP_ADD;   // dst * (1 + light)
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE; b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            d.SampleMask = ~0u;
            d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            d.RasterizerState.DepthClipEnable = TRUE;
            d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            d.NumRenderTargets = 1;
            d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.SampleDesc.Count = msaa_;
            const HRESULT hr = gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_));
            vs->Release(); ps->Release();
            check(hr, "light pipeline");
            for (Ctx& c : ctx_) {
                D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
                const D3D12_RESOURCE_DESC bd = buffer(1024 + 256);
                check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&c.cb)), "light constants");
                check(c.cb->Map(0, nullptr, reinterpret_cast<void**>(&c.cb_p)), "Map");
                hp.Type = D3D12_HEAP_TYPE_READBACK;
                const D3D12_RESOURCE_DESC rd = buffer(16);
                check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&c.read)), "light timestamps");
            }
            D3D12_QUERY_HEAP_DESC qh{}; qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 2 * kFrameContexts;
            if (FAILED(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&query_)))) query_ = nullptr;
        } catch (...) { release(); throw; }
    }
    ~SpfxLightPass() { release(); }
    SpfxLightPass(const SpfxLightPass&) = delete;
    SpfxLightPass& operator=(const SpfxLightPass&) = delete;

    // Records the lights of `frame` that are not shadowed ray-traced lights (skip_shadowed). The colour target is bound
    // by the caller; depth must be in PIXEL_SHADER_RESOURCE state. Returns the number of lights drawn.
    uint32_t draw(ID3D12GraphicsCommandList* cmd, unsigned ctx, const SpfxFrame& frame, const SpfxView& view, D3D12_GPU_DESCRIPTOR_HANDLE depth, bool skip_shadowed, float strength) {
        Ctx& c = ctx_[ctx & (kFrameContexts - 1u)];
        SpfxLightCB cb{};
        std::memcpy(cb.vproj, view.vproj, 16);
        cb.scr[0] = view.game_w; cb.scr[1] = view.game_h; cb.scr[2] = view.near_z;
        cb.tgt[0] = static_cast<float>(view.width); cb.tgt[1] = static_cast<float>(view.height);
        cb.tgt[2] = 1.0f / std::max(1u, view.width); cb.tgt[3] = 1.0f / std::max(1u, view.height);
        cb.tm[0] = view.jitter[0]; cb.tm[1] = view.jitter[1]; cb.tm[2] = strength; cb.tm[3] = 1.0f;   // kLightMaxGain
        uint32_t n = 0;
        for (uint32_t i = 0; i < frame.light_count && n < 32; ++i) {
            const SpfxLight& l = frame.lights[i];
            if (skip_shadowed && l.shadowed) continue;
            std::memcpy(cb.lpos[n], l.view_pos, 12); cb.lpos[n][3] = l.range;
            for (int k = 0; k < 3; ++k) cb.lcol[n][k] = l.rgb[k] * l.intensity;
            ++n;
        }
        stamp(cmd, ctx, 0);
        if (n) {
            cb.scr[3] = static_cast<float>(n);
            std::memcpy(c.cb_p, &cb, sizeof cb);
            cmd->SetGraphicsRootSignature(root_);
            cmd->SetGraphicsRootConstantBufferView(0, c.cb->GetGPUVirtualAddress());
            cmd->SetGraphicsRootDescriptorTable(1, depth);
            cmd->SetPipelineState(pso_);
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->DrawInstanced(6, n, 0, 0);
        }
        stamp(cmd, ctx, 1);
        drawn_[ctx & (kFrameContexts - 1u)] = n;
        return n;
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) { if (query_) cmd->ResolveQueryData(query_, D3D12_QUERY_TYPE_TIMESTAMP, (ctx & (kFrameContexts - 1u)) * 2, 2, ctx_[ctx & (kFrameContexts - 1u)].read, 0); }
    void stamp(ID3D12GraphicsCommandList* cmd, unsigned ctx, unsigned k) { if (query_) cmd->EndQuery(query_, D3D12_QUERY_TYPE_TIMESTAMP, (ctx & (kFrameContexts - 1u)) * 2 + k); }
    double read_ms(ID3D12CommandQueue* queue, unsigned ctx) {
        UINT64 freq = 0; uint64_t* t = nullptr; D3D12_RANGE rr{0, 16};
        if (!query_ || FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(ctx_[ctx & (kFrameContexts - 1u)].read->Map(0, &rr, reinterpret_cast<void**>(&t)))) return 0.0;
        const double ms = t[1] > t[0] ? double(t[1] - t[0]) * 1000.0 / double(freq) : 0.0;
        D3D12_RANGE none{0, 0};
        ctx_[ctx & (kFrameContexts - 1u)].read->Unmap(0, &none);
        return ms;
    }

private:
    struct Ctx { ID3D12Resource* cb = nullptr; uint8_t* cb_p = nullptr; ID3D12Resource* read = nullptr; };
    template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
    void release() { for (Ctx& c : ctx_) { rel(c.cb); rel(c.read); } rel(pso_); rel(root_); rel(query_); rel(dev_); }
    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) { char t[160]; std::snprintf(t, sizeof t, "special fx lights: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr)); throw std::runtime_error(t); }
    }
    static D3D12_RESOURCE_DESC buffer(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return d;
    }
    void build_root() {
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range.NumDescriptors = 1; range.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER p[2]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 1; p[1].DescriptorTable.pDescriptorRanges = &range;
        p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd{}; rd.NumParameters = 2; rd.pParameters = p;
        ID3DBlob *blob = nullptr, *error = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
            std::string m = std::string("special fx lights root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        const HRESULT hr = dev_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        blob->Release();
        check(hr, "root signature");
    }
    ID3DBlob* compile(const char* entry, const char* target) const {
        char count[8];
        std::snprintf(count, sizeof count, "%u", msaa_);
        std::string cache;
        if (!cache_.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (const char* p = kSpfxLightShader; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char name[128];
            std::snprintf(name, sizeof name, "/spfx_%s_%u_%016llx.cso", entry, msaa_, static_cast<unsigned long long>(h));
            cache = cache_ + name;
            if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) && std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n) &&
                    gdl::shader_cache_valid_dxbc(blob->GetBufferPointer(), static_cast<size_t>(n))) { std::fclose(f); return blob; }      // (a damaged file is compiled again)
                if (blob) blob->Release();
                std::fclose(f);
            }
        }
        D3D_SHADER_MACRO macros[] = {{"SP_SAMPLES", count}, {nullptr, nullptr}};
        ID3DBlob *code = nullptr, *error = nullptr;
        const HRESULT hr = D3DCompile(kSpfxLightShader, std::strlen(kSpfxLightShader), "spfx_lights", macros, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
        if (FAILED(hr)) {
            std::string m = std::string("special fx lights shader ") + entry + ": " + (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        if (error) error->Release();
        if (!cache.empty()) gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }
    ID3D12Device* dev_ = nullptr;
    unsigned msaa_ = 1;
    std::string cache_;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    ID3D12QueryHeap* query_ = nullptr;
    Ctx ctx_[kFrameContexts];
    uint32_t drawn_[kFrameContexts] = {};
};

} // namespace gdl::spfx
