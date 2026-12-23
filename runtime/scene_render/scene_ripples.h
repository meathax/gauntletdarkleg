#pragma once
// Interactive 2D surface simulation (`interactive_surfaces`, GDL_SCENE_INTERACTIVE_SURFACES = off | on):
//   * 256 x 256 world-anchored sliding-window R16G16B16A16_FLOAT ping-pong compute grid (~48 x 48 world units around
//     the playfield focus).
//   * Channels:
//       R = current 2D damped wave height (water / puddle ripples & wakes)
//       G = previous 2D wave height
//       B = persistent recessed footprint / drag trail depth (snow, sand, mud) [0..1]
//       A = dynamic splash / wake foam & wetness boost [0..1]
//   * Driven purely by live visual frame positions (heroes, enemies, bosses, projectiles, impacts, rain splashes) — never
//     reads or mutates game state. Zero GPU allocations when disabled.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "shader_disk_cache.h"
#include "scene_pso.h"
#include "foot_trail.h"
#include "frame_contexts.h"
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace gdl::scene_render {

struct RippleStamp {
    float x = 0.0f, z = 0.0f;       // world xz
    float radius = 0.8f;            // world radius
    float wave_amp = 0.0f;          // impulse into 2D water wave height
    float trail_amp = 0.0f;         // recessed trail / footprint imprint depth
    float wake_amp = 0.0f;          // foam / wetness ring
    float vx = 0.0f, vz = 0.0f;     // optional velocity direction
    bool once = false;              // a single impulse (a footstep): kept until the next step takes it, never repeated
};

struct RippleFrame {
    float focus_x = 0.0f, focus_z = 0.0f;
    float dt = 0.0f;
    float time = 0.0f;
    float rain_rate = 0.0f;         // > 0 injects ambient raindrop ripples across puddles/water
    bool reset = false;
    uint32_t stamp_count = 0;
    RippleStamp stamps[32] = {};
};

inline const char* const kRippleComputeHlsl = R"HLSL(
cbuffer RippleCB : register(b0) {
    float4 grid;         // origin_x, origin_z, cell_size, 1 / N
    float4 shift_dt;     // shift_cells_x, shift_cells_z, dt, time
    float4 params;       // rain_rate, damping, trail_decay, stamp_count
    float4 stamp_p[32];  // world x, z, radius, wave_amp
    float4 stamp_t[32];  // trail_amp, wake_amp, vx, vz
};

Texture2D<float4> src_tex : register(t0);
RWTexture2D<float4> dst_tex : register(u0);

float r_hash(uint n) {
    n = (n ^ 61u) ^ (n >> 16u);
    n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;
    return (n & 0xFFFFFFu) * (1.0 / 16777216.0);
}

[numthreads(8, 8, 1)]
void CSRippleStep(uint3 id : SV_DispatchThreadID) {
    const int N = 256;
    if (id.x >= (uint)N || id.y >= (uint)N) return;
    const int2 p = int2(id.xy);
    const int2 sh = int2((int)round(shift_dt.x), (int)round(shift_dt.y));
    const int2 sp = p + sh;

    float4 cur = float4(0, 0, 0, 0);
    if (params.y > 0.0 && sp.x >= 1 && sp.x < N - 1 && sp.y >= 1 && sp.y < N - 1) {
        const float4 c = src_tex.Load(int3(sp, 0));
        const float l = src_tex.Load(int3(sp + int2(-1, 0), 0)).r;
        const float r = src_tex.Load(int3(sp + int2( 1, 0), 0)).r;
        const float d = src_tex.Load(int3(sp + int2(0, -1), 0)).r;
        const float u = src_tex.Load(int3(sp + int2(0,  1), 0)).r;
        // Stable damped 2D wave equation (c^2 * dt^2 / dx^2 <= 0.24)
        const float dt = shift_dt.z;
        const float c_step = clamp(dt * 26.0, 0.0, 0.42);
        const float lap = (l + r + d + u) * 0.25 - c.r;
        // Frame-rate independent velocity damping + gentle restoring damping so DC offset always decays to 0
        const float vel_damp = exp(-dt * 4.5);
        const float rest_damp = exp(-dt * 2.4);
        const float h_next = (c.r + (c.r - c.g) * vel_damp + lap * (c_step * 1.45)) * rest_damp;
        const float trail = max(0.0, c.b - params.z * dt);
        // Wake foam decays smoothly; only actor/impact stamps add wake foam (never accumulate from ambient waves)
        const float wake = max(0.0, c.a * exp(-dt * 2.2));
        cur = float4(clamp(h_next, -1.5, 1.5), c.r, saturate(trail), saturate(wake));
    }

    const float2 wpos = grid.xy + (float2(p) + 0.5) * grid.z;

    // Actor / projectile / impact stamps (wakes, splashes, recessed boot/drag trails)
    const uint nst = (uint)params.w;
    [loop] for (uint k = 0; k < nst; ++k) {
        const float4 spk = stamp_p[k];
        const float4 stk = stamp_t[k];
        const float2 diff = wpos - spk.xy;
        const float rad = max(spk.z, 0.25);
        const float d2 = dot(diff, diff);
        if (d2 >= rad * rad * 2.25) continue;
        const float dist = sqrt(max(d2, 1e-6)) / rad;
        if (abs(spk.w) > 1e-4) {
            // Ring-shaped splash + central trough so even frame-1 or slow steps emit crisp concentric ripples
            const float ring_d = dist - 0.55;
            const float ring = exp(-(ring_d * ring_d) * 14.0) -0.65 * exp(-dist * dist * 10.0);
            cur.r = clamp(cur.r + ring * spk.w * clamp(shift_dt.z * 60.0, 0.25, 1.5), -1.5, 1.5);
        }
        if (stk.x > 1e-4) {
            // Persistent recessed footprint / drag track in snow, sand or mud
            const float tr = smoothstep(1.0, 0.22, dist) * stk.x;
            cur.b = saturate(max(cur.b, tr));
        }
        if (stk.y > 1e-4) {
            const float wk = smoothstep(1.15, 0.25, dist) * stk.y;
            cur.a = saturate(max(cur.a, wk));
        }
    }

    // Raindrop ripple impulses in rainy realms (zero-mean wave height only, no wake foam)
    if (params.x > 0.01 && shift_dt.z > 0.0001) {
        const uint frame_tick = (uint)shift_dt.w;
        const uint h0 = (uint)(p.x * 73856093) ^ (uint)(p.y * 19349663) ^ (frame_tick * 83492791u);
        const float prob = params.x * 0.0012 * clamp(shift_dt.z * 60.0, 0.25, 2.0);
        if (r_hash(h0) < prob) {
            const float sgn = (r_hash(h0 ^ 0x9E3779B9u) < 0.5) ? 1.0 : -1.0;
            cur.r = clamp(cur.r + 0.22 * sgn, -1.5, 1.5);
        }
    }

    // Smooth border fade on all channels so the sliding window never produces a visible seam
    const float edge = min(min((float)p.x, (float)(N - 1 - p.x)), min((float)p.y, (float)(N - 1 - p.y)));
    const float bfade = smoothstep(2.0, 22.0, edge);
    cur *= bfade;

    dst_tex[p] = cur;
}
)HLSL";

class RippleSim {
public:
    static constexpr uint32_t kSize = 256;
    static constexpr float kWorldSpan = 48.0f;
    static constexpr float kCellSize = kWorldSpan / static_cast<float>(kSize);

    RippleSim(ID3D12Device* dev, ID3D12DescriptorHeap* heap, uint32_t srv_slot_a, uint32_t srv_slot_b, uint32_t uav_slot_a, uint32_t uav_slot_b,
              const std::string& cache_dir = {})
        : dev_(dev), heap_(heap), srv_{srv_slot_a, srv_slot_b}, uav_{uav_slot_a, uav_slot_b} {
        dev_->AddRef();
        try {   // a throwing constructor never runs the destructor: release what was made
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        // Root signature: b0 CBV, t0 SRV table, u0 UAV table
        D3D12_DESCRIPTOR_RANGE r_srv{}; r_srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r_srv.NumDescriptors = 1; r_srv.BaseShaderRegister = 0;
        D3D12_DESCRIPTOR_RANGE r_uav{}; r_uav.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; r_uav.NumDescriptors = 1; r_uav.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER rp[3]{};
        rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; rp[0].Descriptor.ShaderRegister = 0;
        rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[1].DescriptorTable = {1, &r_srv};
        rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[2].DescriptorTable = {1, &r_uav};
        D3D12_ROOT_SIGNATURE_DESC rsd{}; rsd.NumParameters = 3; rsd.pParameters = rp;
        ID3DBlob* sig = nullptr; ID3DBlob* err = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            std::string msg = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "serialize";
            if (err) err->Release();
            throw std::runtime_error("ripple sim root signature: " + msg);
        }
        HRESULT hr = dev_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&rs_));
        sig->Release();
        if (err) err->Release();
        if (FAILED(hr)) throw std::runtime_error("ripple sim CreateRootSignature");

        ID3DBlob* cs = nullptr;
        std::string cpath;
        if (!cache_dir.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (const char* p = kRippleComputeHlsl; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char nm[96]; std::snprintf(nm, sizeof nm, "/ripple_cs_%016llx.cso", static_cast<unsigned long long>(h));
            cpath = cache_dir + nm;
            if (FILE* f = gdl::shader_cache_fopen(cpath, "rb")) {
                std::fseek(f, 0, SEEK_END); const long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &cs)) &&
                    std::fread(cs->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n) &&
                    gdl::shader_cache_valid_dxbc(cs->GetBufferPointer(), static_cast<size_t>(n))) {
                    std::fclose(f);
                } else { std::fclose(f); if (cs) { cs->Release(); cs = nullptr; } }
            }
        }
        if (!cs) {
            ID3DBlob* cerr = nullptr;
            hr = D3DCompile(kRippleComputeHlsl, std::strlen(kRippleComputeHlsl), "ripple_sim", nullptr, nullptr,
                            "CSRippleStep", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cs, &cerr);
            if (FAILED(hr)) {
                std::string msg = cerr ? std::string(static_cast<const char*>(cerr->GetBufferPointer()), cerr->GetBufferSize()) : "compile";
                if (cerr) cerr->Release();
                throw std::runtime_error("ripple sim shader: " + msg);
            }
            if (cerr) cerr->Release();
            if (!cpath.empty()) gdl::shader_cache_store(cpath, cs->GetBufferPointer(), cs->GetBufferSize());
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = rs_; pd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
        hr = gdl::pso::create_compute(dev_, &pd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_));
        cs->Release();
        if (FAILED(hr)) throw std::runtime_error("ripple sim CreateComputePipelineState");

        for (int i = 0; i < 2; ++i) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC td{};
            td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            td.Width = kSize; td.Height = kSize; td.DepthOrArraySize = 1; td.MipLevels = 1;
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
            td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            hr = dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                               nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&tex_[i]));
            if (FAILED(hr)) throw std::runtime_error("ripple sim texture");
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = td.Format; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.Texture2D.MipLevels = 1;
            dev_->CreateShaderResourceView(tex_[i], &sd, cpu(srv_[i]));
            D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
            ud.Format = td.Format; ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(tex_[i], nullptr, &ud, cpu(uav_[i]));

        }
        for (unsigned i = 0; i < kFrameContexts; ++i) {
            D3D12_HEAP_PROPERTIES uhp{}; uhp.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC bd{};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = kCbStride * RippleSteps::kMax; bd.Height = 1; bd.DepthOrArraySize = 1;
            bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            hr = dev_->CreateCommittedResource(&uhp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                               nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&cb_[i]));
            if (FAILED(hr)) throw std::runtime_error("ripple sim cb");
            D3D12_RANGE none{0, 0};
            if (FAILED(cb_[i]->Map(0, &none, reinterpret_cast<void**>(&cb_p_[i])))) throw std::runtime_error("ripple sim cb map");
        }
        } catch (...) { release_all(); throw; }
    }

    ~RippleSim() { release_all(); }
    RippleSim(const RippleSim&) = delete;
    RippleSim& operator=(const RippleSim&) = delete;

    // Advances the 256x256 sliding grid by the game time of this frame in fixed steps (none on some frames above 60 Hz, two at
    // 30 Hz) and leaves current_srv() in PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE.
    void execute(ID3D12GraphicsCommandList* cmd, unsigned ctx, const RippleFrame& f) {
        const int cx = static_cast<int>(std::floor((f.focus_x - kWorldSpan * 0.5f) / kCellSize));
        const int cz = static_cast<int>(std::floor((f.focus_z - kWorldSpan * 0.5f) / kCellSize));
        int sx = 0, sz = 0;
        bool clear = !init_ || f.reset;
        if (!clear) {
            sx = cx - org_x_;
            sz = cz - org_z_;
            if (std::abs(sx) >= static_cast<int>(kSize) / 2 || std::abs(sz) >= static_cast<int>(kSize) / 2) {
                clear = true; sx = sz = 0;
            }
        }
        if (clear) once_count_ = 0;
        for (uint32_t i = 0; i < std::min<uint32_t>(f.stamp_count, 32u); ++i)
            if (f.stamps[i].once && once_count_ < 32u) once_[once_count_++] = f.stamps[i];
        const unsigned steps = steps_.advance(f.dt, clear);
        if (steps == 0) return;       // the picture keeps the map and the window of the last step
        org_x_ = cx; org_z_ = cz; init_ = true;
        for (unsigned s = 0; s < steps; ++s) step(cmd, ctx, s, f, s == 0 && clear, s == 0 ? sx : 0, s == 0 ? sz : 0);
    }

    uint32_t current_srv() const { return srv_[cur_]; }
    void fill_frame(float out[4], bool active) const {
        if (!active || !init_) { out[0] = out[1] = out[2] = out[3] = 0.0f; return; }
        out[0] = static_cast<float>(org_x_) * kCellSize;
        out[1] = static_cast<float>(org_z_) * kCellSize;
        out[2] = 1.0f / kWorldSpan;
        out[3] = 1.0f;
    }

private:
    static constexpr uint32_t kCbStride = 2048;      // one constant block per step of a frame

    void step(ID3D12GraphicsCommandList* cmd, unsigned ctx, unsigned index, const RippleFrame& f, bool clear, int sx, int sz) {
        const unsigned src = cur_;
        const unsigned dst = cur_ ^ 1u;
        struct Cb {
            float grid[4], shift_dt[4], params[4];
            float stamp_p[32][4], stamp_t[32][4];
        } cb{};
        static_assert(sizeof(Cb) <= kCbStride);
        cb.grid[0] = static_cast<float>(org_x_) * kCellSize;
        cb.grid[1] = static_cast<float>(org_z_) * kCellSize;
        cb.grid[2] = kCellSize;
        cb.grid[3] = 1.0f / static_cast<float>(kSize);
        cb.shift_dt[0] = static_cast<float>(sx);
        cb.shift_dt[1] = static_cast<float>(sz);
        cb.shift_dt[2] = RippleSteps::kStep;
        cb.shift_dt[3] = static_cast<float>(++step_seq_);
        cb.params[0] = f.rain_rate;
        cb.params[1] = clear ? 0.0f : 0.94f;       // wave damping (0 clears history cleanly on reset/cut)
        cb.params[2] = 0.045f;                     // ~22s persistent footprint / drag trail decay
        uint32_t nst = 0;
        const auto add = [&](const RippleStamp& s) {
            if (nst >= 32u) return;
            cb.stamp_p[nst][0] = s.x; cb.stamp_p[nst][1] = s.z;
            cb.stamp_p[nst][2] = s.radius; cb.stamp_p[nst][3] = s.wave_amp;
            cb.stamp_t[nst][0] = s.trail_amp; cb.stamp_t[nst][1] = s.wake_amp;
            cb.stamp_t[nst][2] = s.vx; cb.stamp_t[nst][3] = s.vz;
            ++nst;
        };
        for (uint32_t i = 0; i < once_count_; ++i) add(once_[i]);
        once_count_ = 0;
        for (uint32_t i = 0; i < std::min<uint32_t>(f.stamp_count, 32u); ++i) if (!f.stamps[i].once) add(f.stamps[i]);
        cb.params[3] = static_cast<float>(nst);
        const uint32_t cb_at = index * kCbStride;
        std::memcpy(cb_p_[ctx & (kFrameContexts - 1u)] + cb_at, &cb, sizeof cb);

        const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex_[dst];
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = sr;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        cmd->ResourceBarrier(1, &b);

        cmd->SetComputeRootSignature(rs_);
        cmd->SetPipelineState(pso_);
        cmd->SetComputeRootConstantBufferView(0, cb_[ctx & (kFrameContexts - 1u)]->GetGPUVirtualAddress() + cb_at);
        cmd->SetComputeRootDescriptorTable(1, gpu(srv_[src]));
        cmd->SetComputeRootDescriptorTable(2, gpu(uav_[dst]));
        cmd->Dispatch(kSize / 8u, kSize / 8u, 1u);

        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        cmd->ResourceBarrier(1, &b);
        cur_ = dst;
    }

    void release_all() {
        for (auto*& c : cb_) if (c) { c->Release(); c = nullptr; }
        for (int i = 0; i < 2; ++i) {
            if (tex_[i]) { tex_[i]->Release(); tex_[i] = nullptr; }
        }
        if (pso_) { pso_->Release(); pso_ = nullptr; }
        if (rs_) { rs_->Release(); rs_ = nullptr; }
        if (dev_) { dev_->Release(); dev_ = nullptr; }
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t i) const {
        auto h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * inc_; return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(uint32_t i) const {
        auto h = heap_->GetGPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * inc_; return h;
    }
    ID3D12Device* dev_ = nullptr;
    ID3D12DescriptorHeap* heap_ = nullptr;
    uint32_t srv_[2] = {}, uav_[2] = {}, inc_ = 0;
    ID3D12RootSignature* rs_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    ID3D12Resource* tex_[2] = {};
    ID3D12Resource* cb_[kFrameContexts] = {};   // per frame context (tex_ is the simulation ping-pong)
    uint8_t* cb_p_[kFrameContexts] = {};
    unsigned cur_ = 0;
    uint32_t step_seq_ = 0;
    RippleSteps steps_;
    RippleStamp once_[32] = {};                 // footsteps waiting for the next step
    uint32_t once_count_ = 0;
    int org_x_ = 0, org_z_ = 0;
    bool init_ = false;
};

} // namespace gdl::scene_render
