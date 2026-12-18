// gdl::upscale::MotionBlur: per-object and camera motion blur from the scene renderer's motion vectors,
// as a final step of the upscale stage (upscale_stage.cpp), before the 2D layer (HUD) is composited.
// Header only (the root CMakeLists lists upscale_stage.cpp, not a source per file).
//
// Method (McGuire, Hennessy, Bukowski, Mara 2012, "A Reconstruction Filter for Plausible Motion Blur"):
//   1. tile maximum: the longest shutter-scaled vector of every K x K block of the render-size motion target
//   2. neighbour maximum: 3 x 3 of those, the direction every pixel of a tile can be smeared along
//   3. gather at output size along that direction: taps weighted by cone / cylinder reconstruction filters,
//      depth-aware (a foreground edge stays sharp over a moving background; a moving foreground smears over
//      what is behind it), jittered with interleaved gradient noise
// Inputs (conventions of upscaler.h): motion R16G16_FLOAT in render pixels, previous minus current position,
// +y down, one displayed frame of motion; depth R32 reverse-Z, depth = near / view z, 0 = nothing; colour
// R16G16B16A16_FLOAT at output size (the upscaler's output, display-referred, no HUD).
//
// Shutter: the vectors span one displayed frame. A shutter of `fraction` of that frame blurs by fraction * vector;
// the shutter time fraction * clamp(frame time, 1/240 s, 1/30 s) is expressed as a scale on the vectors, so the
// blur does not grow when the display rate drops below 30 Hz and does not vanish above 240 Hz. The blur length is
// limited (soft limit, then a hard one) to a share of the picture height and vectors under half a pixel are dropped,
// so that combat stays readable and static scenes are untouched. The caller skips camera cuts.
#pragma once

#include <d3d12.h>
#include <d3dcompiler.h>
#include "../shader_disk_cache.h"
#include "../scene_render/scene_pso.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace gdl::upscale {

enum class MotionBlurLevel : int { Off = 0, Low = 1, High = 2 };

inline const char* motionBlurName(MotionBlurLevel l) { return l == MotionBlurLevel::Low ? "low" : l == MotionBlurLevel::High ? "high" : "off"; }
inline bool parseMotionBlur(const std::string& s, MotionBlurLevel& l) {
    if (s == "off" || s == "0" || s == "none" || s.empty()) { l = MotionBlurLevel::Off; return true; }
    if (s == "low" || s == "1") { l = MotionBlurLevel::Low; return true; }
    if (s == "high" || s == "2") { l = MotionBlurLevel::High; return true; }
    return false;
}

struct MotionBlurFrame {
    MotionBlurLevel level = MotionBlurLevel::Off;
    uint32_t renderW = 0, renderH = 0, outW = 0, outH = 0;
    float nearPlane = 1.0f;       // depth = near / view z
    float frameTimeMs = 16.6f;    // displayed frame interval the vectors span
    uint32_t frameIndex = 0;      // noise phase
};

// Parameters of one level (documented in docs/post_chain.md "Motion blur").
struct MotionBlurShape {
    float shutter;       // fraction of the displayed frame the shutter is open
    float maxLength;     // longest blur in render pixels, as a share of the render height
    uint32_t taps;       // gather samples along the blur
};
inline MotionBlurShape motionBlurShape(MotionBlurLevel l) {
    // low: a light, short smear (35 % shutter, at most 1.2 % of the height); high: 180 degree shutter, 2.5 %
    return l == MotionBlurLevel::High ? MotionBlurShape{0.50f, 0.025f, 16} : MotionBlurShape{0.35f, 0.012f, 10};
}
// The scale applied to the vectors of a frame of this length (shutter fraction, frame time normalised).
inline float motionBlurScale(MotionBlurLevel l, float frameTimeMs) {
    const float dt = std::max(frameTimeMs, 0.5f) * 1e-3f;
    return motionBlurShape(l).shutter * std::clamp(dt, 1.0f / 240.0f, 1.0f / 30.0f) / dt;
}

namespace mb_detail {

constexpr char kShader[] = R"hlsl(
cbuffer C : register(b0) {
    uint2 render_size; uint2 out_size;
    uint2 tiles; uint tile; uint taps;
    float shutter; float max_len; float dead; float near_plane;
    float frame; float pad0; float pad1; float pad2;
};
Texture2D<float2> mv_tex : register(t0);
Texture2D<float> depth_tex : register(t1);
Texture2D<float4> col_tex : register(t2);
Texture2D<float2> tile_tex : register(t3);
RWTexture2D<float2> tile_out : register(u0);
RWTexture2D<float4> col_out : register(u1);
SamplerState lin : register(s0);

// Shutter-scaled vector in render pixels: dead zone, then a soft limit towards max_len.
float prep_len(float2 mv) {
    float l2 = dot(mv, mv) * (shutter * shutter);
    if (l2 < dead * dead) return 0.0;
    float l = sqrt(l2);
    float knee = 0.5 * max_len;
    float k = (l <= knee) ? l : knee + (max_len - knee) * (1.0 - exp(-(l - knee) / max(max_len - knee, 1e-3)));
    return k * saturate((l - dead) / dead);    // ramp in over one dead zone
}
float2 prep(float2 mv) {
    float2 v = mv * shutter;
    float l2 = dot(v, v);
    if (l2 < dead * dead) return float2(0, 0);
    float l = sqrt(l2);
    float knee = 0.5 * max_len;
    float k = (l <= knee) ? l : knee + (max_len - knee) * (1.0 - exp(-(l - knee) / max(max_len - knee, 1e-3)));
    k *= saturate((l - dead) / dead);          // ramp in over one dead zone
    return v * (k / l);
}
float lin_z(float d) { return d > 1e-7 ? near_plane / d : 1e5; }

groupshared float2 g_v[256];
groupshared float g_l[256];
[numthreads(16, 16, 1)]
void CSTile(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
    uint2 base = gid.xy * tile;
    float2 best = float2(0, 0); float bl = 0;
    // prep() is monotonically non-decreasing in |mv|, so find the raw longest vector first and call prep() once per tile.
    for (uint y = tid.y; y < tile; y += 16)
        for (uint x = tid.x; x < tile; x += 16) {
            uint2 p = base + uint2(x, y);
            if (p.x >= render_size.x || p.y >= render_size.y) continue;
            float2 v = mv_tex.Load(int3(p, 0));
            float l = dot(v, v);
            if (l > bl) { bl = l; best = v; }
        }
    g_v[gi] = best; g_l[gi] = bl;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 128; s > 0; s >>= 1) {
        if (gi < s && g_l[gi + s] > g_l[gi]) { g_l[gi] = g_l[gi + s]; g_v[gi] = g_v[gi + s]; }
        GroupMemoryBarrierWithGroupSync();
    }
    if (gi == 0) tile_out[gid.xy] = prep(g_v[0]);
}

[numthreads(8, 8, 1)]
void CSNeigh(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= tiles)) return;
    float2 best = float2(0, 0); float bl = 0;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            int2 q = int2(id.xy) + int2(dx, dy);
            if (any(q < 0) || any(q >= int2(tiles))) continue;
            float2 v = tile_tex.Load(int3(q, 0));
            float l = dot(v, v);
            if (l > bl) { bl = l; best = v; }
        }
    tile_out[id.xy] = best;
}

float cone(float d, float v) { return saturate(1.0 - d / max(v, 1e-3)); }
float cylinder(float d, float v) { return 1.0 - smoothstep(0.95 * v, 1.05 * v + 1e-3, d); }
// 1 when a is in front of or level with b, falling to 0 once it is behind by the extent
float soft_z(float a, float b, float ext) { return saturate(1.0 - (a - b) / ext); }
float ign(float2 p, float f) {
    p += 5.588238 * f;
    return frac(52.9829189 * frac(0.06711056 * p.x + 0.00583715 * p.y));
}

[numthreads(8, 8, 1)]
void CSBlur(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= out_size)) return;
    float4 c0 = col_tex.Load(int3(id.xy, 0));
    float2 rp = (float2(id.xy) + 0.5) * float2(render_size) / float2(out_size);
    int2 ri = min(int2(rp), int2(render_size) - 1);
    float2 vn = tile_tex.Load(int3(ri / int(tile), 0));
    float vnl2 = dot(vn, vn);
    if (vnl2 < dead * dead) { col_out[id.xy] = c0; return; }
    float vnl = sqrt(vnl2);
    float lvx = prep_len(mv_tex.Load(int3(ri, 0)));
    float zx = lin_z(depth_tex.Load(int3(ri, 0)));
    float j = ign(float2(id.xy), frame) - 0.5;
    float w0 = float(taps) / (2.0 * max(lvx, 1.0));
    float3 sum = c0.rgb * w0;
    float wsum = w0;
    float2 out_scale = float2(out_size) / float2(render_size);
    float inv_taps = 1.0 / float(taps);
    for (uint i = 0; i < taps; ++i) {
        float t = (float(i) + 0.5 + j) * inv_taps - 0.5;        // -0.5 .. 0.5 of the neighbourhood vector
        float2 yp = rp + vn * t;
        int2 yi = clamp(int2(yp), int2(0, 0), int2(render_size) - 1);
        float d = abs(t) * vnl;
        float lvy = prep_len(mv_tex.Load(int3(yi, 0)));
        float zy = lin_z(depth_tex.Load(int3(yi, 0)));
        float ext = max(0.08 * min(zx, zy), 0.1);
        float f = soft_z(zy, zx, ext);      // y in front of x: its blur covers x
        float b = soft_z(zx, zy, ext);      // x in front of y: x's own blur covers y
        float a = f * cone(d, lvy) + b * cone(d, lvx) + cylinder(d, lvy) * cylinder(d, lvx) * 2.0;
        if (a <= 1e-6) continue;
        // point sample at output size: a bilinear tap at a foreground edge would mix the two surfaces' colours
        float3 cy = col_tex.Load(int3(clamp(int2(yp * out_scale), int2(0, 0), int2(out_size) - 1), 0)).rgb;
        sum += cy * a;
        wsum += a;
    }
    col_out[id.xy] = float4(sum / max(wsum, 1e-4), c0.a);
}
)hlsl";

struct Heap {
    ID3D12DescriptorHeap* heap = nullptr;
    UINT inc = 0;
};

inline D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    x.Transition.pResource = r; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    x.Transition.StateBefore = a; x.Transition.StateAfter = b;
    return x;
}
inline D3D12_RESOURCE_BARRIER uavBarrier(ID3D12Resource* r) {
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; x.UAV.pResource = r;
    return x;
}

} // namespace mb_detail

class MotionBlur {
public:
    explicit MotionBlur(ID3D12Device* device) : device_(device) { create(); }
    ~MotionBlur() {
        release(out_); release(tiles_[0]); release(tiles_[1]);
        if (heap_) heap_->Release();
        if (root_) root_->Release();
        for (auto* p : pso_) if (p) p->Release();
    }
    MotionBlur(const MotionBlur&) = delete;
    MotionBlur& operator=(const MotionBlur&) = delete;

    bool ready() const { return ready_; }
    const std::string& error() const { return error_; }
    // Frames blurred / skipped, for the status line.
    uint64_t applied() const { return applied_; }

    // Records the blur of `colour` (output size, in `colourState` = NON_PIXEL | PIXEL shader resource) using the
    // render-size motion and depth (both in the same read state). Returns the texture that holds the blurred picture
    // (PIXEL_SHADER_RESOURCE state, owned here, valid until the next call), or null when nothing was applied (level
    // off, no motion above the dead zone is not detected on the CPU: the shader copies those pixels).
    ID3D12Resource* apply(ID3D12GraphicsCommandList* cmd, ID3D12Resource* colour, ID3D12Resource* motion, ID3D12Resource* depth, const MotionBlurFrame& f) {
        if (!ready_ || f.level == MotionBlurLevel::Off || !colour || !motion || !depth || !f.outW || !f.outH || !f.renderW || !f.renderH) return nullptr;
        const MotionBlurShape shape = motionBlurShape(f.level);
        const uint32_t tile = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(shape.maxLength * f.renderH)), 8u, 64u);
        const uint32_t tx = (f.renderW + tile - 1) / tile, ty = (f.renderH + tile - 1) / tile;
        if (!ensure(f.outW, f.outH, tx, ty)) return nullptr;
        constexpr D3D12_RESOURCE_STATES kNp = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr D3D12_RESOURCE_STATES kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

        struct Constants {
            uint32_t renderW, renderH, outW, outH, tilesX, tilesY, tile, taps;
            float shutter, maxLen, dead, nearPlane, frame, p0, p1, p2;
        } c{};
        c.renderW = f.renderW; c.renderH = f.renderH; c.outW = f.outW; c.outH = f.outH;
        c.tilesX = tx; c.tilesY = ty; c.tile = tile; c.taps = shape.taps;
        c.shutter = motionBlurScale(f.level, f.frameTimeMs);
        c.maxLen = static_cast<float>(tile);
        c.dead = 0.5f;
        c.nearPlane = f.nearPlane > 0 ? f.nearPlane : 1.0f;
        c.frame = static_cast<float>(f.frameIndex & 63u);

        // descriptors: this call's 3 passes use 18 slots of the ring; static/null slots are pre-initialized and
        // input SRVs are updated only when the resource pointer for this ring slot changes.
        const unsigned ringSlot = ring_++ % kRing;
        const unsigned base = ringSlot * kPerCall;
        auto cpu = [&](unsigned i) { D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += size_t(base + i) * inc_; return h; };
        auto gpu = [&](unsigned i) { D3D12_GPU_DESCRIPTOR_HANDLE h = heap_->GetGPUDescriptorHandleForHeapStart(); h.ptr += uint64_t(base + i) * inc_; return h; };
        auto srv = [&](unsigned slot, ID3D12Resource* r, DXGI_FORMAT fmt) {
            D3D12_SHADER_RESOURCE_VIEW_DESC d{};
            d.Format = fmt; d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; d.Texture2D.MipLevels = 1;
            d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            device_->CreateShaderResourceView(r, &d, cpu(slot));
        };
        // Always written: a texture recreated at the same pointer value (the allocator reuses addresses after a resize or a
        // quality change) would otherwise leave this slot's descriptors on the freed resource. Five view writes per frame.
        srv(0, motion, DXGI_FORMAT_R16G16_FLOAT);
        srv(12, motion, DXGI_FORMAT_R16G16_FLOAT);
        srv(1, depth, DXGI_FORMAT_R32_FLOAT);
        srv(13, depth, DXGI_FORMAT_R32_FLOAT);
        srv(14, colour, DXGI_FORMAT_R16G16B16A16_FLOAT);

        ID3D12DescriptorHeap* heaps[] = {heap_};
        cmd->SetDescriptorHeaps(1, heaps);
        cmd->SetComputeRootSignature(root_);
        cmd->SetComputeRoot32BitConstants(0, sizeof c / 4, &c, 0);

        auto set = [&](unsigned srvSlot, unsigned uavSlot) {
            cmd->SetComputeRootDescriptorTable(1, gpu(srvSlot));
            cmd->SetComputeRootDescriptorTable(2, gpu(uavSlot));
        };
        // tiles0 starts and ends every call in UNORDERED_ACCESS, tiles1 too, out in PIXEL_SHADER_RESOURCE
        cmd->SetPipelineState(pso_[0]);
        set(0, 4);
        cmd->Dispatch(tx, ty, 1);
        D3D12_RESOURCE_BARRIER b1 = mb_detail::transition(tiles_[0], kUav, kNp);
        cmd->ResourceBarrier(1, &b1);

        cmd->SetPipelineState(pso_[1]);
        set(6, 10);
        cmd->Dispatch((tx + 7) / 8, (ty + 7) / 8, 1);
        D3D12_RESOURCE_BARRIER b2[2] = {mb_detail::transition(tiles_[1], kUav, kNp),
                                        mb_detail::transition(out_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kUav)};
        cmd->ResourceBarrier(2, b2);

        cmd->SetPipelineState(pso_[2]);
        set(12, 16);
        cmd->Dispatch((f.outW + 7) / 8, (f.outH + 7) / 8, 1);
        D3D12_RESOURCE_BARRIER b3[3] = {mb_detail::transition(out_, kUav, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                        mb_detail::transition(tiles_[0], kNp, kUav), mb_detail::transition(tiles_[1], kNp, kUav)};
        cmd->ResourceBarrier(3, b3);
        ++applied_;
        return out_;
    }

private:
    static constexpr unsigned kRing = 8, kPerCall = 18;

    template <class T> static void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

    bool fail(const std::string& why) { error_ = why; ready_ = false; return false; }

    void create() {
        D3D12_DESCRIPTOR_RANGE r[2]{};
        r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[0].NumDescriptors = 4; r[0].BaseShaderRegister = 0; r[0].OffsetInDescriptorsFromTableStart = 0;
        r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; r[1].NumDescriptors = 2; r[1].BaseShaderRegister = 0; r[1].OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER p[3]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[0].Constants.ShaderRegister = 0; p[0].Constants.Num32BitValues = 16;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[1].DescriptorTable.NumDescriptorRanges = 1; p[1].DescriptorTable.pDescriptorRanges = &r[0];
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[2].DescriptorTable.NumDescriptorRanges = 1; p[2].DescriptorTable.pDescriptorRanges = &r[1];
        D3D12_STATIC_SAMPLER_DESC s{};
        s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = 0; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 3; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &s;
        ID3DBlob *blob = nullptr, *errors = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors))) {
            if (errors) errors->Release();
            fail("motion blur: root signature serialisation failed");
            return;
        }
        const HRESULT hr = device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        blob->Release();
        if (FAILED(hr)) { fail("motion blur: CreateRootSignature failed"); return; }
        std::string cacheDir;
        {
            std::error_code ec;
            const wchar_t* root = _wgetenv(L"GDL_DATA_ROOT");
            if (!root || !*root) root = _wgetenv(L"RECOMPLAUNCHER_DATA");
            std::filesystem::path dir = (root && *root)
                ? (std::filesystem::path(root) / "cache" / "upscale")
                : (std::filesystem::temp_directory_path(ec) / "gdl_upscale_shaders");
            if (!ec) {
                std::filesystem::create_directories(dir, ec);
                if (!ec) {
                    const auto u8 = dir.u8string();
                    cacheDir.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
                }
            }
        }
        const char* entries[3] = {"CSTile", "CSNeigh", "CSBlur"};
        for (int i = 0; i < 3; ++i) {
            ID3DBlob *code = nullptr, *log = nullptr;
            std::string cpath;
            if (!cacheDir.empty()) {
                uint64_t h = 1469598103934665603ull;
                auto mix = [&](const char* s, size_t n) { for (size_t k = 0; k < n; ++k) { h ^= static_cast<uint8_t>(s[k]); h *= 1099511628211ull; } };
                mix(mb_detail::kShader, sizeof mb_detail::kShader - 1);
                mix(entries[i], std::strlen(entries[i]) + 1);
                mix("cs_5_0", 7);
                char nm[96];
                std::snprintf(nm, sizeof nm, "/mb_%s_%016llx.cso", entries[i], static_cast<unsigned long long>(h));
                cpath = cacheDir + nm;
                std::string bytes;
                if (gdl::shader_cache_read(cpath, bytes) && gdl::shader_cache_valid_dxbc(bytes) &&
                    SUCCEEDED(D3DCreateBlob(bytes.size(), &code))) {
                    std::memcpy(code->GetBufferPointer(), bytes.data(), bytes.size());
                }
            }
            if (!code) {
                const HRESULT ch = D3DCompile(mb_detail::kShader, sizeof mb_detail::kShader - 1, "motion_blur", nullptr, nullptr, entries[i], "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &log);
                if (FAILED(ch)) {
                    std::string why = std::string("motion blur shader: ") + (log ? static_cast<const char*>(log->GetBufferPointer()) : entries[i]);
                    if (log) log->Release();
                    fail(why);
                    return;
                }
                if (log) log->Release();
                if (!cpath.empty()) gdl::shader_cache_store(cpath, code->GetBufferPointer(), code->GetBufferSize());
            }
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature = root_; d.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            const HRESULT ph = gdl::pso::create_compute(device_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_[i]));
            code->Release();
            if (FAILED(ph)) { fail("motion blur: CreateComputePipelineState failed"); return; }
        }
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = kRing * kPerCall; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&heap_)))) { fail("motion blur: descriptor heap failed"); return; }
        inc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        initNullDescriptors();
        ready_ = true;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE cpuAt(unsigned ringSlot, unsigned slot) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += size_t(ringSlot * kPerCall + slot) * inc_;
        return h;
    }
    void writeSrv(unsigned ringSlot, unsigned slot, ID3D12Resource* r, DXGI_FORMAT fmt) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};
        d.Format = fmt; d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; d.Texture2D.MipLevels = 1;
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        device_->CreateShaderResourceView(r, &d, cpuAt(ringSlot, slot));
    }
    void writeUav(unsigned ringSlot, unsigned slot, ID3D12Resource* r, DXGI_FORMAT fmt) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
        d.Format = fmt; d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device_->CreateUnorderedAccessView(r, nullptr, &d, cpuAt(ringSlot, slot));
    }
    void initNullDescriptors() {
        for (unsigned r = 0; r < kRing; ++r) {
            for (unsigned s : {2u, 3u, 6u, 7u, 8u}) writeSrv(r, s, nullptr, DXGI_FORMAT_R32_FLOAT);
            for (unsigned u : {5u, 11u, 16u}) writeUav(r, u, nullptr, DXGI_FORMAT_R32_FLOAT);
        }
    }

    ID3D12Resource* make(uint32_t w, uint32_t h, DXGI_FORMAT fmt, D3D12_RESOURCE_STATES state, const wchar_t* name) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = fmt; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ID3D12Resource* r = nullptr;
        if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)))) return nullptr;
        r->SetName(name);
        return r;
    }

    // Targets for this size. A recreation releases the old ones at once: the stage waits for the GPU before it
    // changes sizes (upscale_stage.cpp waitIdle), and sizes only change with the output or render size.
    bool ensure(uint32_t ow, uint32_t oh, uint32_t tx, uint32_t ty) {
        if (!out_ || ow != outW_ || oh != outH_) {
            release(out_);
            out_ = make(ow, oh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, L"motion blur output");
            if (!out_) return fail("motion blur: output texture failed");
            outW_ = ow; outH_ = oh;
            for (unsigned r = 0; r < kRing; ++r) writeUav(r, 17, out_, DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        if (!tiles_[0] || tx != tx_ || ty != ty_) {
            release(tiles_[0]); release(tiles_[1]);
            tiles_[0] = make(tx, ty, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"motion blur tile max");
            tiles_[1] = make(tx, ty, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, L"motion blur neighbour max");
            if (!tiles_[0] || !tiles_[1]) return fail("motion blur: tile textures failed");
            tx_ = tx; ty_ = ty;
            for (unsigned r = 0; r < kRing; ++r) {
                writeUav(r, 4, tiles_[0], DXGI_FORMAT_R16G16_FLOAT);
                writeSrv(r, 9, tiles_[0], DXGI_FORMAT_R16G16_FLOAT);
                writeUav(r, 10, tiles_[1], DXGI_FORMAT_R16G16_FLOAT);
                writeSrv(r, 15, tiles_[1], DXGI_FORMAT_R16G16_FLOAT);
            }
        }
        return true;
    }

    ID3D12Device* device_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_[3] = {};
    ID3D12DescriptorHeap* heap_ = nullptr;
    UINT inc_ = 0;
    ID3D12Resource* out_ = nullptr;
    ID3D12Resource* tiles_[2] = {};
    uint32_t outW_ = 0, outH_ = 0, tx_ = 0, ty_ = 0;
    unsigned ring_ = 0;
    uint64_t applied_ = 0;
    bool ready_ = false;
    std::string error_;
};

} // namespace gdl::upscale
