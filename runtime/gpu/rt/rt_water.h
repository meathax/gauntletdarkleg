#pragma once
// Ray-traced water for the native scene renderer (water quality "ultra" with ray-traced lighting on), docs/scene_render.md
// "Surface relief and water". Header-only, like rt_lighting.h. One compute pass (rt_water.hlsl): for every pixel of the water
// surface target it traces a reflection ray and a refraction ray against the acceleration structure the ray-traced lighting
// built for the frame, and writes the shaded hits into two targets that the water resolve of the renderer reads.
// Nothing here reads or writes guest memory.

#include <d3d12.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include "rt_water_dxil.h"
#include "../../scene_render/scene_pso.h"
#include "../../frame_contexts.h"

namespace gdl::rt {

struct WaterParams {
    float viewp[4] = {}, screen[4] = {}, rtsize[4] = {}, jitter[4] = {}, window[4] = {}, light[4] = {}, shadeg[4] = {};
    float max_ray = 300.0f, offset = 0.12f, eta = 1.0f / 1.33f;
    bool need_refraction = true;    // false for solid ice / opaque water (solid_reflect only reads reflection)
    uint32_t surface_srv = 0;       // heap index of the water surface target (octahedral normal, view depth, coverage)
    bool relight_on = false;
    float relight[4] = {1.0f, 1.0f, 0.0f, 1.0f};   // s, p, floor, pre_scale
    float relight_emit = 1.0f;
    uint32_t light_count = 0;
    float light_pos[16][4] = {};
    float light_col[16][4] = {};
};

class RtWater {
public:
    static constexpr uint32_t kSlots = 2;          // UAV descriptors used in the renderer's heap (reflection, refraction)
    static constexpr uint32_t kCbStride = 1024;
    static constexpr uint32_t kMaxRuns = 256;      // distinct constant slots per frame context (multiple flush_water runs per frame)

    RtWater(ID3D12Device* device, ID3D12DescriptorHeap* heap, uint32_t first_slot, uint32_t width, uint32_t height)
        : heap_(heap), first_(first_slot) {
        try {  // the destructor does not run when a creation below throws: release what exists
        inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        check(device->CreateRootSignature(0, kCSWater, sizeof kCSWater, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&rs_)), "rt water root signature");
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
        cd.pRootSignature = rs_;
        cd.CS = {kCSWater, sizeof kCSWater};
        // through the on-disk pipeline library (scene_pso.h): a compute pipeline with inline ray queries
        check(gdl::pso::create_compute(device, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_)), "rt water pipeline");
        for (int i = 0; i < 2; ++i) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = width; rd.Height = height; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
            rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; rd.SampleDesc.Count = 1; rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                                  __uuidof(ID3D12Resource), reinterpret_cast<void**>(&tex_[i])), "rt water target");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            device->CreateUnorderedAccessView(tex_[i], nullptr, &u, cpu(first_ + i));
        }
        for (unsigned c = 0; c < kFrameContexts; ++c) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC rd{};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = kCbStride * kMaxRuns; rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
            rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                  __uuidof(ID3D12Resource), reinterpret_cast<void**>(&cb_[c])), "rt water constants");
            D3D12_RANGE none{0, 0};
            check(cb_[c]->Map(0, &none, reinterpret_cast<void**>(&cb_p_[c])), "map rt water constants");
        }
        } catch (...) { release_all(); throw; }
    }
    ~RtWater() { release_all(); }
    void release_all() {
        for (auto*& c : cb_) if (c) { c->Release(); c = nullptr; }
        for (auto*& t : tex_) if (t) { t->Release(); t = nullptr; }
        if (pso_) { pso_->Release(); pso_ = nullptr; }
        if (rs_) { rs_->Release(); rs_ = nullptr; }
    }
    RtWater(const RtWater&) = delete;
    RtWater& operator=(const RtWater&) = delete;

    ID3D12Resource* reflection() const { return tex_[0]; }
    ID3D12Resource* refraction() const { return tex_[1]; }

    // Records the pass. The two targets are left in PIXEL_SHADER_RESOURCE state for the water resolve (they are
    // brought back to UNORDERED_ACCESS at the start of the next pass). ctx: the renderer's frame context (0 / 1).
    void execute(ID3D12GraphicsCommandList* cmd, unsigned ctx, const WaterParams& p, D3D12_GPU_VIRTUAL_ADDRESS tlas,
                 D3D12_GPU_VIRTUAL_ADDRESS geos, D3D12_GPU_VIRTUAL_ADDRESS vb, D3D12_GPU_VIRTUAL_ADDRESS ib, uint32_t srv_reflection_slot) {
        (void)srv_reflection_slot;
        struct Cb {
            float viewp[4], screen[4], rtsize[4], jit[4], window[4], light[4], shadeg[4], rays[4];
            uint32_t idx0[4], idx1[4];
            float rl0[4], lpos[16][4], lcol[16][4];
        } cb{};
        static_assert(sizeof(Cb) <= 1024);
        std::memcpy(cb.viewp, p.viewp, 16); std::memcpy(cb.screen, p.screen, 16); std::memcpy(cb.rtsize, p.rtsize, 16);
        std::memcpy(cb.jit, p.jitter, 16); std::memcpy(cb.window, p.window, 16); std::memcpy(cb.light, p.light, 16);
        std::memcpy(cb.shadeg, p.shadeg, 16);
        cb.rays[0] = p.max_ray; cb.rays[1] = p.offset; cb.rays[2] = p.eta; cb.rays[3] = p.relight_emit;
        cb.idx0[0] = p.surface_srv; cb.idx0[1] = p.relight_on ? 1u : 0u; cb.idx0[2] = p.light_count > 16u ? 16u : p.light_count; cb.idx0[3] = first_;
        cb.idx1[0] = first_ + 1; cb.idx1[1] = p.need_refraction ? 1u : 0u;
        std::memcpy(cb.rl0, p.relight, 16);
        if (cb.idx0[2] > 0) {
            std::memcpy(cb.lpos, p.light_pos, cb.idx0[2] * 16);
            std::memcpy(cb.lcol, p.light_col, cb.idx0[2] * 16);
        }
        static_assert(sizeof cb <= kCbStride);
        const unsigned c = ctx & (kFrameContexts - 1u);
        // a new frame context: its previous use has completed (the renderer waits on its fence), so its constants restart at slot 0
        if (c != last_ctx_) { cb_slot_[c] = 0; last_ctx_ = c; }
        const uint32_t slot = cb_slot_[c]++ & (kMaxRuns - 1u);
        const uint64_t cb_off = static_cast<uint64_t>(slot) * kCbStride;
        std::memcpy(cb_p_[c] + cb_off, &cb, sizeof cb);
        const uint32_t ntex = p.need_refraction ? 2u : 1u;
        {
            D3D12_RESOURCE_BARRIER b[2]{};
            UINT nb = 0;
            for (uint32_t i = 0; i < ntex; ++i) {
                if (in_srv_[i]) {
                    barrier(b[nb++], tex_[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    in_srv_[i] = false;
                }
            }
            if (nb) cmd->ResourceBarrier(nb, b);
        }
        cmd->SetComputeRootSignature(rs_);
        cmd->SetPipelineState(pso_);
        cmd->SetComputeRootConstantBufferView(0, cb_[c]->GetGPUVirtualAddress() + cb_off);
        cmd->SetComputeRootShaderResourceView(1, tlas);
        cmd->SetComputeRootShaderResourceView(2, geos);
        cmd->SetComputeRootShaderResourceView(3, vb);
        cmd->SetComputeRootShaderResourceView(4, ib);
        const uint32_t gx = (static_cast<uint32_t>(p.window[2]) - static_cast<uint32_t>(p.window[0]) + 7) / 8;
        const uint32_t gy = (static_cast<uint32_t>(p.window[3]) - static_cast<uint32_t>(p.window[1]) + 7) / 8;
        if (gx && gy) cmd->Dispatch(gx, gy, 1);
        {
            D3D12_RESOURCE_BARRIER b[2]{};
            for (uint32_t i = 0; i < ntex; ++i) {
                barrier(b[i], tex_[i], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                in_srv_[i] = true;
            }
            cmd->ResourceBarrier(ntex, b);
        }
    }

private:
    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) throw std::runtime_error(std::string("ray-traced water: ") + what);
    }
    static void barrier(D3D12_RESOURCE_BARRIER& b, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t i) const {
        auto h = heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * inc_;
        return h;
    }
    ID3D12DescriptorHeap* heap_;
    uint32_t first_, inc_ = 0;
    ID3D12RootSignature* rs_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    ID3D12Resource* tex_[2] = {};
    ID3D12Resource* cb_[kFrameContexts] = {};
    uint8_t* cb_p_[kFrameContexts] = {};
    uint32_t cb_slot_[kFrameContexts] = {};
    unsigned last_ctx_ = ~0u;
    bool in_srv_[2] = {true, true};
};

} // namespace gdl::rt
