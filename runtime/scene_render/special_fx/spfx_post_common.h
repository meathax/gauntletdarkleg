#pragma once
// Shared plumbing of the special_fx layers L4 ribbons, L5 distortion, L7 echo and L8 screen accents (owner: fxlayers_b):
// shader compile with the on-disk cache, one root signature layout, pipeline helpers, a GPU timer per layer and the
// HLSL prelude (view constants, projection, depth reads). Every layer here draws with:
//   b0     root CBV  the layer's constants (upload ring), prelude block first
//   t0     table     scene depth (reverse-Z near_z / z), Texture2D(MS)<float>
//   t1     table     the scene colour copy (copy_scene_colour) or an own texture
//   t2     table     an own texture (echo atlas)
//   t3     root SRV  StructuredBuffer of the layer's vertices / instances (upload ring)
//   s0     static    linear clamp
// No input layout: vertices come from t3 by SV_VertexID / SV_InstanceID (one shared dynamic buffer per layer per frame).

#include "shader_disk_cache.h"
#include "../scene_pso.h"
#include "spfx_api.h"
#include "frame_contexts.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace gdl::spfx::post {

inline void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char t[192];
        std::snprintf(t, sizeof t, "special fx: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(t);
    }
}
template <class T> inline void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

inline D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}

// HLSL shared by the layers. SP_SAMPLES: sample count of the depth.
inline const char* const kPrelude = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer LayerCB : register(b0) {
    float4 vproj;      // xscale, yscale, xcenter, ycenter of the game projection
    float4 scr;        // game width, game height, near z, game time
    float4 tgt;        // width, height, 1 / width, 1 / height
    float4 tm;         // jitter ndc xy, quality (0 standard, 1 high), count
    float4 win;        // 3D window in pixels: x0, y0, x1, y1
    float4 prm[59];    // layer data
};
#if SP_SAMPLES > 1
Texture2DMS<float> depth_tex : register(t0);
#else
Texture2D<float> depth_tex : register(t0);
#endif
Texture2D<float4> tex1 : register(t1);
Texture2D<float4> tex2 : register(t2);
SamplerState lin : register(s0);
float scene_depth(int2 p) {
#if SP_SAMPLES > 1
    return depth_tex.Load(p, 0);
#else
    return depth_tex.Load(int3(p, 0));
#endif
}
// view z of the scene at a pixel (1e30 where nothing was drawn)
float scene_z(int2 p) { const float d = scene_depth(p); return d > 1e-9 ? scr.z / d : 1e30; }
// view space -> clip, as the renderer (reverse-Z depth = near / z)
float4 project(float3 v) {
    float sxz = v.x * vproj.x + vproj.z * v.z, syz = v.y * vproj.y + vproj.w * v.z;
    float4 p = float4(sxz * 2.0 / scr.x - v.z, syz * 2.0 / scr.y - v.z, scr.z, v.z);
    p.xy += tm.xy * p.w;
    return p;
}
// target pixel -> clip (z = 0.5)
float4 pixel_clip(float2 px) { return float4(px.x * tgt.z * 2.0 - 1.0, 1.0 - px.y * tgt.w * 2.0, 0.5, 1.0); }
float2 clamp_window(float2 px) { return clamp(px, win.xy + 0.5, win.zw - 0.5); }
float hash21(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float vnoise(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), f.x), lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), f.x), f.y);
}
)HLSL";

// The prelude block of every layer constant buffer (5 float4), then the layer's own prm[].
struct PreludeCB {
    float vproj[4], scr[4], tgt[4], tm[4], win[4];
};
static_assert(sizeof(PreludeCB) == 80);
inline constexpr uint32_t kCbBytes = 1024;   // prelude + 59 float4

inline void fill_prelude(PreludeCB& c, const SpfxView& v, uint8_t quality, float count) {
    std::memcpy(c.vproj, v.vproj, 16);
    c.scr[0] = v.game_w; c.scr[1] = v.game_h; c.scr[2] = v.near_z; c.scr[3] = v.game_time;
    c.tgt[0] = static_cast<float>(v.width); c.tgt[1] = static_cast<float>(v.height);
    c.tgt[2] = 1.0f / std::max(1u, v.width); c.tgt[3] = 1.0f / std::max(1u, v.height);
    c.tm[0] = v.jitter[0]; c.tm[1] = v.jitter[1]; c.tm[2] = quality ? 1.0f : 0.0f; c.tm[3] = count;
    c.win[0] = static_cast<float>(v.window[0]); c.win[1] = static_cast<float>(v.window[1]);
    c.win[2] = static_cast<float>(v.window[2] ? v.window[2] : v.width); c.win[3] = static_cast<float>(v.window[3] ? v.window[3] : v.height);
}

// world -> view (rows of SpfxView::view)
inline void to_view(const SpfxView& v, const float w[3], float out[3]) {
    for (int r = 0; r < 3; ++r) out[r] = v.view[r][0] * w[0] + v.view[r][1] * w[1] + v.view[r][2] * w[2] + v.view[r][3];
}
// pixels per world unit at view depth z (vertical)
inline float px_per_world(const SpfxView& v, float z) { return z > 1e-4f ? v.vproj[1] / z * (static_cast<float>(v.height) / v.game_h) : 0.0f; }
inline float px_per_world_x(const SpfxView& v, float z) { return z > 1e-4f ? v.vproj[0] / z * (static_cast<float>(v.width) / v.game_w) : 0.0f; }

// Compiles src (prelude prepended) with SP_SAMPLES = msaa; cached as <cache>/spfx_<tag>_<entry>_<msaa>_<hash>.cso.
inline ID3DBlob* compile(const char* src, const char* tag, const char* entry, const char* target, unsigned msaa, const std::string& cache_dir) {
    const std::string text = std::string(kPrelude) + src;
    char count[8];
    std::snprintf(count, sizeof count, "%u", msaa);
    std::string cache;
    if (!cache_dir.empty()) {
        uint64_t h = 1469598103934665603ull;
        for (char c : text) { h ^= static_cast<uint8_t>(c); h *= 1099511628211ull; }
        char name[160];
        std::snprintf(name, sizeof name, "/spfx_%s_%s_%u_%016llx.cso", tag, entry, msaa, static_cast<unsigned long long>(h));
        cache = cache_dir + name;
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
    const HRESULT hr = D3DCompile(text.data(), text.size(), tag, macros, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
    if (FAILED(hr)) {
        std::string m = std::string("special fx shader ") + tag + "/" + entry + ": " + (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
        if (error) error->Release();
        throw std::runtime_error(m);
    }
    if (error) error->Release();
    if (!cache.empty()) gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
    return code;
}

// The common root signature (see the top of this file).
inline ID3D12RootSignature* make_root(ID3D12Device* dev) {
    D3D12_DESCRIPTOR_RANGE range[3]{};
    for (int k = 0; k < 3; ++k) { range[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range[k].NumDescriptors = 1; range[k].BaseShaderRegister = static_cast<UINT>(k); }
    D3D12_ROOT_PARAMETER p[5]{};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
    for (int k = 0; k < 3; ++k) {
        p[1 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1 + k].DescriptorTable.NumDescriptorRanges = 1; p[1 + k].DescriptorTable.pDescriptorRanges = &range[k];
        p[1 + k].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[4].Descriptor.ShaderRegister = 3;
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = 0; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rd{}; rd.NumParameters = 5; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &s;
    ID3DBlob *blob = nullptr, *error = nullptr;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
        std::string m = std::string("special fx root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
        if (error) error->Release();
        throw std::runtime_error(m);
    }
    ID3D12RootSignature* root = nullptr;
    const HRESULT hr = dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root));
    blob->Release();
    check(hr, "root signature");
    return root;
}

enum class Blend { kAdd, kAlpha, kNone, kPremulAdd, kScreen };   // kScreen (fxcore4): dst + src x (1 - dst), never darker
inline ID3D12PipelineState* make_pso(ID3D12Device* dev, ID3D12RootSignature* root, ID3DBlob* vs, ID3DBlob* ps, Blend blend, DXGI_FORMAT fmt, unsigned samples, bool write_alpha = false) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root;
    d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
    b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
    switch (blend) {
    case Blend::kAdd: b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_ONE; break;
    case Blend::kPremulAdd: b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; break;
    case Blend::kAlpha: b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_SRC_ALPHA; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; break;
    case Blend::kNone: b.BlendEnable = FALSE; break;
    case Blend::kScreen: b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_INV_DEST_COLOR; b.DestBlend = D3D12_BLEND_ONE; break;
    }
    if (write_alpha) b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = ~0u;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = FALSE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = fmt;
    d.SampleDesc.Count = std::max(1u, samples);
    ID3D12PipelineState* pso = nullptr;
    check(gdl::pso::create_graphics(dev, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), "pipeline");
    return pso;
}

// Two timestamps per frame context; begin()/end() around the layer's work (all stages), resolve, read.
class Timer {
public:
    void init(ID3D12Device* dev) {
        D3D12_QUERY_HEAP_DESC qh{}; qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 2 * kFrameContexts;
        if (FAILED(dev->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&query_)))) { query_ = nullptr; return; }
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        const D3D12_RESOURCE_DESC rd = buffer_desc(16);
        for (auto& r : read_)
            if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)))) { release(); return; }
    }
    void stamp(ID3D12GraphicsCommandList* cmd, unsigned ctx, unsigned k) {
        if (query_) cmd->EndQuery(query_, D3D12_QUERY_TYPE_TIMESTAMP, (ctx & (kFrameContexts - 1u)) * 2 + k);
        stamped_[ctx & (kFrameContexts - 1u)] |= 1u << k;
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) {
        if (query_ && stamped_[ctx & (kFrameContexts - 1u)] == 3u) cmd->ResolveQueryData(query_, D3D12_QUERY_TYPE_TIMESTAMP, (ctx & (kFrameContexts - 1u)) * 2, 2, read_[ctx & (kFrameContexts - 1u)], 0);
        resolved_[ctx & (kFrameContexts - 1u)] = stamped_[ctx & (kFrameContexts - 1u)] == 3u;
        stamped_[ctx & (kFrameContexts - 1u)] = 0;
    }
    double read_ms(ID3D12CommandQueue* queue, unsigned ctx) {
        UINT64 freq = 0; uint64_t* t = nullptr; D3D12_RANGE rr{0, 16};
        if (!query_ || !resolved_[ctx & (kFrameContexts - 1u)] || FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(read_[ctx & (kFrameContexts - 1u)]->Map(0, &rr, reinterpret_cast<void**>(&t)))) return 0.0;
        const double ms = t[1] > t[0] ? double(t[1] - t[0]) * 1000.0 / double(freq) : 0.0;
        D3D12_RANGE none{0, 0};
        read_[ctx & (kFrameContexts - 1u)]->Unmap(0, &none);
        return ms;
    }
    void release() { rel(query_); for (auto& r : read_) rel(r); }
    ~Timer() { release(); }
private:
    ID3D12QueryHeap* query_ = nullptr;
    ID3D12Resource* read_[kFrameContexts] = {};
    uint32_t stamped_[kFrameContexts] = {};
    bool resolved_[kFrameContexts] = {};
};

// Binds the common root signature and the CB; restores the renderer's viewport (full target) and 3D-window scissor.
inline void bind_common(const SpfxRecordContext& c, ID3D12RootSignature* root, D3D12_GPU_VIRTUAL_ADDRESS cb, D3D12_GPU_VIRTUAL_ADDRESS sb) {
    c.cmd->SetGraphicsRootSignature(root);
    c.cmd->SetGraphicsRootConstantBufferView(0, cb);
    c.cmd->SetGraphicsRootDescriptorTable(1, c.depth_srv);
    c.cmd->SetGraphicsRootDescriptorTable(2, c.depth_srv);   // placeholder until a layer binds its own (never read as such)
    c.cmd->SetGraphicsRootDescriptorTable(3, c.depth_srv);
    if (sb) c.cmd->SetGraphicsRootShaderResourceView(4, sb);
    c.cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}
inline void restore_view_state(const SpfxRecordContext& c) {
    const SpfxView& v = *c.view;
    D3D12_VIEWPORT vp{0, 0, static_cast<float>(v.width), static_cast<float>(v.height), 0, 1};
    c.cmd->RSSetViewports(1, &vp);
    D3D12_RECT r{static_cast<LONG>(v.window[0]), static_cast<LONG>(v.window[1]), static_cast<LONG>(v.window[2] ? v.window[2] : v.width),
                 static_cast<LONG>(v.window[3] ? v.window[3] : v.height)};
    c.cmd->RSSetScissorRects(1, &r);
    c.cmd->OMSetRenderTargets(1, &c.colour_rtv, FALSE, nullptr);
}

// Upload helper: constants (prelude + layer data) into the ring; returns 0 when the ring is full.
template <class CB>
inline D3D12_GPU_VIRTUAL_ADDRESS upload_cb(const SpfxRecordContext& c, const CB& cb) {
    static_assert(sizeof(CB) <= kCbBytes);
    D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
    void* p = c.upload(c.user, kCbBytes, &gpu);
    if (!p) return 0;
    std::memset(p, 0, kCbBytes);
    std::memcpy(p, &cb, sizeof cb);
    return gpu;
}
inline D3D12_GPU_VIRTUAL_ADDRESS upload_data(const SpfxRecordContext& c, const void* data, uint32_t bytes) {
    D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
    void* p = c.upload(c.user, std::max(bytes, 16u), &gpu);
    if (!p) return 0;
    std::memcpy(p, data, bytes);
    return gpu;
}

// The heroes of the frame, or the last ones seen within 0.2 s of game time when the frame has none (frames the
// interpolator built between two captures carry no hero records yet: SceneInterpolator::interpolate does not copy them).
class HeroHold {
public:
    const std::array<SpfxHero, 4>& get(const SpfxFrame& f) {
        bool any = false;
        for (const SpfxHero& h : f.heroes) any = any || h.present;
        fresh_ = any;
        if (any) { held_ = f.heroes; time_ = f.game_time; have_ = true; return f.heroes; }
        if (have_ && f.game_time >= time_ - 1e-4f && f.game_time - time_ < 0.2f) return held_;
        return f.heroes;
    }
    bool fresh() const { return fresh_; }   // the last get() had the frame's own hero records
private:
    std::array<SpfxHero, 4> held_{};
    bool fresh_ = false;
    float time_ = -1e9f;
    bool have_ = false;
};

// Element colour for class themes (§1): used when an echo has no effect palette.
inline void class_element_rgb(int cls, float rgb[3]) {
    static constexpr float k[8][3] = {
        {1.00f, 0.45f, 0.12f},   // warrior fire
        {0.70f, 0.85f, 1.00f},   // valkyrie holy / ice
        {1.00f, 0.80f, 0.30f},   // wizard arcane gold
        {0.45f, 1.00f, 0.35f},   // archer nature
        {1.00f, 0.50f, 0.15f},   // dwarf earth-fire
        {0.70f, 0.80f, 1.00f},   // knight steel
        {0.55f, 1.00f, 0.30f},   // sorceress venom
        {1.00f, 0.90f, 0.95f},   // jester cartoon
    };
    const int c = cls >= 0 && cls < 8 ? cls : 7;
    std::memcpy(rgb, k[c], 12);
}

} // namespace gdl::spfx::post
