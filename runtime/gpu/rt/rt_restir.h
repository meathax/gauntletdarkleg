#pragma once
// ReSTIR DI / GI for the path-tracing mode of the ray-traced lighting (docs/NEXTGEN_OPTIONS_restir.md).
//
// Owned by RtLighting (rt_lighting.h) when path tracing was requested at construction. Header-only like the rest of
// runtime/gpu/rt. The passes run inside RtLighting::execute between the trace pass and the temporal denoiser, with the
// lighting's root signature, frame constants and root SRVs already bound; they read the G-buffer, the light grid, the
// lights (t4) and the TLAS through those bindings and own only their reservoirs (descriptors first_slot..+kSlots-1).
//
//   CSRestirLights      world-space lights + map previous index -> current index (temporal reuse follows a light)
//   CSRestirDi          RIS over the light-grid cell, temporal reuse          -> DI reservoir (tmp, or final + shade)
//   CSRestirDiSpatial   spatial reuse (pairwise MIS) + final visibility       -> emitted-light signal, final reservoir
//   CSRestirGi          N bounce candidates per 2x2 block (area measure), temporal reuse
//   CSRestirGiSpatial   spatial reuse with visibility, shade                   -> raw bounce / emissive-surface signals
//
// Memory: DI 3 x 8 bytes per pixel (RG32_UINT), GI 3 x 32 bytes per 2x2 block, 8.7 KB light map: 2560x1440 = 88 + 88 MB,
// 3840x2160 = 199 + 199 MB (bytes() gives the exact figure). The DI and the GI reservoirs are allocated on the first frame that runs
// that part (the default runs ReSTIR DI on the path-tracing tier High only, ReSTIR GI never): Low / Medium allocate neither.

#include <d3d12.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>

#include "rt_restir_dxil.h"
#include "../../scene_render/scene_pso.h"     // on-disk pipeline library and start-up batches (gdl::pso)

namespace gdl::rt {

struct RestirConfig {
    bool di = false;                 // ReSTIR DI replaces the per-pixel light-grid estimator
    bool gi = false;                 // ReSTIR GI replaces the per-pixel bounce rays (own denoiser / interleaved only)
    uint32_t di_initial = 0;         // initial candidates (0 = every candidate of the cell, exact RIS over it)
    uint32_t di_spatial = 0;         // spatial neighbours (0 = no spatial pass)
    uint32_t di_global = 2;          // uniform picks among all lights (the lights beyond the grid cell's best 8 / 12 / 16)
    uint32_t di_mcap = 20;           // confidence cap (temporal history length in canonical samples)
    bool di_temporal = true;
    bool di_visibility = true;       // visibility-aware temporal reuse (2 shadow rays per pixel); forces the spatial pass off
    bool di_split = false;           // the brightest light shaded exactly with its own ray (+1 ray), the reservoir covers the others
    bool di_checker = false;         // checkerboard: one pixel of each horizontal pair traced per frame, the other reconstructed
                                     // (CSRestirDiFill); shade-here modes only (no spatial pass)
    bool di_discard = false;         // store occluded final samples as empty (visibility reuse): less noise, but biased dark (measured 0.94)
    uint32_t gi_rays = 1;            // initial bounce candidates of a traced pixel
    uint32_t gi_spatial = 0;
    uint32_t gi_mcap = 12;
    bool gi_temporal = true;
    float radius = 16.0f;            // DI spatial radius in pixels (GI: half of it in blocks)
};

class RtRestir {
public:
    static constexpr uint32_t kSlots = 10;           // DI x3, GI x3, light map x4 (one per split-screen pane)

    RtRestir(ID3D12Device5* dev, ID3D12DescriptorHeap* heap, uint32_t first_slot, uint32_t w, uint32_t h, ID3D12RootSignature* rs,
             gdl::pso::Batch* batch = nullptr)      // batch: the owner's start-up batch; the pipelines exist once it has run
        : dev_(dev), heap_(heap), first_(first_slot), w_(w), h_(h), bw_((w + 1) / 2), bh_((h + 1) / 2), rs_(rs) {
        try {  // the destructor does not run when a creation below throws: release what exists
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        gdl::pso::Batch own;        // made side by side (scene_pso.h)
        gdl::pso::Batch& b = batch ? *batch : own;
        b.add([this] { lights_ = compute(kCSRestirLights, sizeof kCSRestirLights); });
        b.add([this] { di_ = compute(kCSRestirDi, sizeof kCSRestirDi); });
        b.add([this] { di_fast_ = compute(kCSRestirDiFast, sizeof kCSRestirDiFast); });
        b.add([this] { di_spatial_ = compute(kCSRestirDiSpatial, sizeof kCSRestirDiSpatial); });
        b.add([this] { gi_ = compute(kCSRestirGi, sizeof kCSRestirGi); });
        b.add([this] { gi_spatial_ = compute(kCSRestirGiSpatial, sizeof kCSRestirGiSpatial); });
        b.add([this] { di_fill_ = compute(kCSRestirDiFill, sizeof kCSRestirDiFill); });
        own.run();                  // (nothing when the owner runs them)
        aux_ = committed(buffer(uint64_t{kAuxBytes} * kPanes), D3D12_RESOURCE_STATE_COMMON, "restir light map");
        D3D12_UNORDERED_ACCESS_VIEW_DESC a{};
        a.Format = DXGI_FORMAT_R32_TYPELESS; a.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        a.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW; a.Buffer.NumElements = kAuxBytes / 4;
        for (uint32_t k = 0; k < kPanes; ++k) {
            a.Buffer.FirstElement = uint64_t{k} * (kAuxBytes / 4);
            dev_->CreateUnorderedAccessView(aux_, nullptr, &a, cpu(first_ + kAux + k));
        }
        bytes_ += uint64_t{kAuxBytes} * kPanes;
        } catch (...) { release_all(); throw; }
    }
    ~RtRestir() { release_all(); }
    void release_all() {
        for (ID3D12Resource*& r : di_res_) if (r) { r->Release(); r = nullptr; }
        for (ID3D12Resource*& r : gi_res_) if (r) { r->Release(); r = nullptr; }
        if (aux_) { aux_->Release(); aux_ = nullptr; }
        for (ID3D12PipelineState** p : {&lights_, &di_, &di_fast_, &di_spatial_, &gi_, &gi_spatial_, &di_fill_, &di_rl_, &di_fast_rl_, &di_spatial_rl_, &gi_rl_, &gi_spatial_rl_}) if (*p) { (*p)->Release(); *p = nullptr; }
    }
    RtRestir(const RtRestir&) = delete;
    RtRestir& operator=(const RtRestir&) = delete;

    uint64_t bytes() const { return bytes_; }
    // reservoirs of one part, on its first use (record(): before any command touches them)
    void ensure_di() {
        if (di_res_[2]) return;       // (a creation that threw part way is finished on the next call, never half used)
        for (int i = 0; i < 3; ++i) {
            if (di_res_[i]) continue;
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w_; d.Height = h_; d.DepthOrArraySize = 1; d.MipLevels = 1;
            d.Format = DXGI_FORMAT_R32G32_UINT; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            di_res_[i] = committed(d, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "restir di reservoirs");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R32G32_UINT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(di_res_[i], nullptr, &u, cpu(first_ + kDi0 + i));
            bytes_ += static_cast<uint64_t>(w_) * h_ * 8;
        }
    }
    void ensure_gi() {
        if (gi_res_[2]) return;
        for (int i = 0; i < 3; ++i) {
            if (gi_res_[i]) continue;
            const uint64_t gi_bytes = static_cast<uint64_t>(bw_) * bh_ * 32;
            gi_res_[i] = committed(buffer(gi_bytes), D3D12_RESOURCE_STATE_COMMON, "restir gi reservoirs");
            D3D12_UNORDERED_ACCESS_VIEW_DESC g{};
            g.Format = DXGI_FORMAT_UNKNOWN; g.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            g.Buffer.NumElements = static_cast<UINT>(static_cast<uint64_t>(bw_) * bh_ * 2); g.Buffer.StructureByteStride = 16;
            dev_->CreateUnorderedAccessView(gi_res_[i], nullptr, &g, cpu(first_ + kGi0 + i));
            bytes_ += gi_bytes;
        }
    }
    // per-dispatch profile marks (RtLighting, GDL_SCENE_RT_PROFILE)
    void set_marker(std::function<void(ID3D12GraphicsCommandList*, const char*)> m) { marker_ = std::move(m); }
    ID3D12Resource* aux_resource() const { return aux_; }
    // root constant pass_pad3 of the trace pass: bit 0 = ReSTIR DI owns the dynamic light, bit 1 = ReSTIR GI owns the bounce
    static uint32_t trace_flags(const RestirConfig& c, bool interleave) { return (c.di ? 1u : 0u) | ((c.gi && interleave) ? 2u : 0u); }

    // Split screen (RtLighting::same_picture): the next record() is another pane of the picture just recorded, in its own window of
    // the same reservoir targets. Steps the reservoir parity back so every pane of a picture uses the same ping-pong parity and its
    // own previous-picture reservoirs, exactly as the lighting history does. A no-op unless the last pane recorded.
    // Every pane has its own light map: the panes gather and order their lights by their own cameras, and the reservoirs of a
    // pane name lights by their index in its own list.
    void first_pane() { pane_ = 0; }
    void same_picture(uint32_t pane) {
        pane_ = std::min(pane, kPanes - 1);
        if (!advanced_) return;
        advanced_ = false;
        --frame_; last_frame_ = pic_last_; last_di_ = pic_di_; last_gi_ = pic_gi_;
    }

    // Dispatches CSRestirLights (1 threadgroup) ahead of CSTrace so it overlaps with CSLightGrid / CSCacheUpdate
    // instead of draining the GPU between CSTrace and CSRestirDi. Caller issues the UAV barrier before CSRestirDi.
    void prepare_lights(ID3D12GraphicsCommandList* cmd, const RestirConfig& c, bool history) {
        if (!c.di) return;
        const bool cont = last_frame_ == frame_ - 1 && pane_frame_[pane_] == frame_ - 1 && history;
        const bool di_hist = cont && last_di_ == c.di;
        const uint32_t cur = static_cast<uint32_t>(frame_ & 1);
        uint32_t rc[12] = {};
        rc[7] = slot(kAux + pane_);
        rc[8] = ((c.di_temporal && di_hist) ? 1u << 18 : 0u) | (cur << 20);
        cmd->SetComputeRoot32BitConstants(1, 12, rc, 0);
        cmd->SetPipelineState(lights_);
        cmd->Dispatch(1, 1, 1);
    }

    // Records the ReSTIR passes after the trace pass (its UAV barrier issued). The lighting's compute root signature, constant
    // buffer and root SRVs are bound; root constants are overwritten. window: the 3D window (target pixels). history: the
    // lighting's history is valid this frame. interleave: the bounce is traced on one pixel per 2x2 block (own denoiser).
    void record(ID3D12GraphicsCommandList* cmd, const RestirConfig& c, const uint32_t window[4], bool history, bool interleave,
                bool lights_prepared = false, uint32_t shadow_lights = 4, bool skip_final_uav_barrier = false,
                ID3D12Resource* raw_dl = nullptr) {
        pic_last_ = last_frame_; pic_di_ = last_di_; pic_gi_ = last_gi_; advanced_ = true;   // what same_picture() restores (every path below advances frame_)
        const bool gi = c.gi && interleave;
        if (!c.di && !gi) { last_frame_ = ~0ull; ++frame_; return; }
        if (c.di) ensure_di();
        if (gi) ensure_gi();
        // temporal reuse needs this module's reservoirs of the previous frame for the same parts
        const bool cont = last_frame_ == frame_ - 1 && pane_frame_[pane_] == frame_ - 1 && history;
        const bool di_hist = cont && last_di_ == c.di, gi_hist = cont && last_gi_ == gi;
        const uint32_t cur = static_cast<uint32_t>(frame_ & 1), prv = cur ^ 1;
        const uint32_t ww = window[2] > window[0] ? window[2] - window[0] : 0, wh = window[3] > window[1] ? window[3] - window[1] : 0;
        if (!ww || !wh) { last_frame_ = ~0ull; ++frame_; return; }
        uint32_t rc[12] = {};
        rc[1] = slot(kDi0 + prv); rc[2] = slot(kDi0 + 2); rc[3] = slot(kDi0 + cur);
        rc[4] = slot(kGi0 + prv); rc[5] = slot(kGi0 + 2); rc[6] = slot(kGi0 + cur);
        rc[7] = slot(kAux + pane_);
        const bool di_spatial = c.di_spatial > 0 && !c.di_visibility;
        const bool checker = c.di && c.di_checker && !di_spatial && di_fill_ && raw_dl;
        rc[8] = std::min(c.di_initial, 31u) | (std::min(c.di_spatial, 15u) << 5) | (std::min(std::max(c.di_mcap, 1u), 511u) << 9) |
                ((c.di_temporal && di_hist) ? 1u << 18 : 0u) | (c.di_discard ? 1u << 19 : 0u) | (cur << 20) | (di_spatial ? 0u : 1u << 21) | (std::min(c.di_global, 15u) << 22) |
                (c.di_visibility ? 1u << 26 : 0u) | ((c.di_split && c.di_visibility) ? 1u << 27 : 0u) | (group_off() ? 1u << 28 : 0u) |
                (checker ? 1u << 29 : 0u);
        const bool gi_spatial = c.gi_spatial > 0;
        rc[9] = std::min(std::max(c.gi_rays, 1u), 15u) | (std::min(c.gi_spatial, 15u) << 4) | (std::min(std::max(c.gi_mcap, 1u), 511u) << 8) |
                ((c.gi_temporal && gi_hist) ? 1u << 17 : 0u) | (gi_spatial ? 0u : 1u << 18) | (bw_ << 19);
        float radius = std::max(c.radius, 1.0f);
        std::memcpy(&rc[10], &radius, 4);
        rc[11] = trace_flags(c, interleave);
        cmd->SetComputeRoot32BitConstants(1, 12, rc, 0);
        const uint32_t gx = (ww + 7) / 8, gy = (wh + 7) / 8;
        // checkerboard: one thread per horizontal pixel pair (pairs aligned to even x)
        const uint32_t pairs = (window[2] - (window[0] & ~1u) + 1u) / 2u, cgx = (pairs + 7) / 8;
        if (c.di) {
            if (!lights_prepared) {
                cmd->SetPipelineState(lights_);
                cmd->Dispatch(1, 1, 1);
                uav_barrier(cmd, aux_);
                mark(cmd, "restir_lights");
            }
            const bool fast_di = c.di_visibility && !di_spatial && c.di_initial == 0u && shadow_lights <= 4u;
            cmd->SetPipelineState(fast_di ? (relight_ ? di_fast_rl_ : di_fast_) : (relight_ ? di_rl_ : di_));
            cmd->Dispatch(checker ? cgx : gx, gy, 1);
            if (checker) {
                // the untraced pixels from the traced ones (disjoint pixels of raw_dl; the reservoirs are complete)
                uav_barrier(cmd, raw_dl);
                cmd->SetPipelineState(di_fill_);
                cmd->Dispatch(cgx, gy, 1);
            }
            if (di_spatial) {
                // global: the spatial pass also reads its neighbours' depth / normal (zn), which CSTrace wrote with no barrier
                // after it when the trace overlaps this pass (rt_lighting.h overlap_restir); only test hooks reach this branch
                uav_barrier(cmd);
            } else if (!gi && !skip_final_uav_barrier) {
                uav_barrier2(cmd, di_res_[cur], raw_dl);
            }
            mark(cmd, "restir_di");
            if (di_spatial) {
                cmd->SetPipelineState(relight_ ? di_spatial_rl_ : di_spatial_);
                cmd->Dispatch(gx, gy, 1);
                if (!gi) uav_barrier2(cmd, di_res_[cur], raw_dl);
                mark(cmd, "restir_di_spatial");
            }
        }
        if (gi) {
            const uint32_t bx0 = window[0] / 2, by0 = window[1] / 2, bx1 = (window[2] + 1) / 2, by1 = (window[3] + 1) / 2;
            const uint32_t bgx = (bx1 - bx0 + 7) / 8, bgy = (by1 - by0 + 7) / 8;
            cmd->SetPipelineState(relight_ ? gi_rl_ : gi_);
            cmd->Dispatch(bgx, bgy, 1);
            // the spatial pass reads the cache inserts of this pass too: a global barrier before it (env-only path)
            if (gi_spatial) uav_barrier(cmd);
            else uav_barrier(cmd, gi_res_[cur]);
            mark(cmd, "restir_gi");
            if (gi_spatial) {
                cmd->SetPipelineState(relight_ ? gi_spatial_rl_ : gi_spatial_);
                cmd->Dispatch(bgx, bgy, 1);
                uav_barrier(cmd, gi_res_[cur]);
                mark(cmd, "restir_gi_spatial");
            }
        }
        last_di_ = c.di; last_gi_ = gi;
        last_frame_ = pane_frame_[pane_] = frame_;
        ++frame_;
    }

private:
    enum : uint32_t { kDi0 = 0, kGi0 = 3, kAux = 6, kPanes = 4 };
    static_assert(kAux + kPanes <= kSlots);
    static constexpr uint32_t kAuxBytes = 8208 + 2 * 128 * 4 + 128 * 16;   // lights (2 parities), counts, maps, prev-frame view-space lights

    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) { char b[96]; std::snprintf(b, sizeof b, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr)); throw std::runtime_error(b); }
    }
    static D3D12_RESOURCE_DESC buffer(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return d;
    }
    ID3D12Resource* committed(const D3D12_RESOURCE_DESC& d, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        ID3D12Resource* r = nullptr;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), what);
        return r;
    }
public:
    // Lighting mood / specular of the traced lights (rt_lighting.h use_relight): the Rl variants of the passes that evaluate the
    // light term or shade a bounce hit, created on first use. Off: the pipelines of the unchanged shaders.
    // batch: the owner's batch (it runs them side by side with its own); without one they are made here.
    void use_relight(bool on, gdl::pso::Batch* batch = nullptr) {
        relight_ = on;
        if (!on || gi_spatial_rl_) return;      // the marker: a creation that threw part way is repeated, never half used
        gdl::pso::Batch own;
        gdl::pso::Batch& b = batch ? *batch : own;
        b.add([this] { set(di_rl_, compute(kCSRestirDiRl, sizeof kCSRestirDiRl)); });
        b.add([this] { set(di_fast_rl_, compute(kCSRestirDiFastRl, sizeof kCSRestirDiFastRl)); });
        b.add([this] { set(di_spatial_rl_, compute(kCSRestirDiSpatialRl, sizeof kCSRestirDiSpatialRl)); });
        b.add([this] { set(gi_rl_, compute(kCSRestirGiRl, sizeof kCSRestirGiRl)); });
        b.add([this] { set(gi_spatial_rl_, compute(kCSRestirGiSpatialRl, sizeof kCSRestirGiSpatialRl)); });
        b.on_fail([this] { set(gi_spatial_rl_, nullptr); });
        own.run();
    }
private:
    static void set(ID3D12PipelineState*& dst, ID3D12PipelineState* p) { if (dst) dst->Release(); dst = p; }   // (a repeated set replaces the old one)
    // any thread; through the on-disk pipeline library (scene_pso.h): plain compute pipelines with inline ray queries
    ID3D12PipelineState* compute(const uint8_t* code, size_t n) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs_; d.CS = {code, n};
        ID3D12PipelineState* p = nullptr;
        check(gdl::pso::create_compute(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&p)), "restir compute pipeline");
        return p;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t i) const { auto h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * inc_; return h; }
    uint32_t slot(uint32_t t) const { return first_ + t; }
    void mark(ID3D12GraphicsCommandList* cmd, const char* label) { if (marker_) marker_(cmd, label); }
    // GDL_SCENE_RESTIR_GROUP=0 (test hook): every exact light traces its own shadow ray (no shared ray for clustered lights)
    static bool group_off() { static const bool off = [] { const char* e = std::getenv("GDL_SCENE_RESTIR_GROUP"); return e && *e == '0'; }(); return off; }
    static void uav_barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r = nullptr) {
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = r;
        cmd->ResourceBarrier(1, &b);
    }
    static void uav_barrier2(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r0, ID3D12Resource* r1) {
        if (!r1) { uav_barrier(cmd, r0); return; }
        D3D12_RESOURCE_BARRIER b[2]{};
        b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[0].UAV.pResource = r0;
        b[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[1].UAV.pResource = r1;
        cmd->ResourceBarrier(2, b);
    }

    ID3D12Device5* dev_;
    ID3D12DescriptorHeap* heap_;
    uint32_t first_, w_, h_, bw_, bh_, inc_ = 0;
    ID3D12RootSignature* rs_;
    ID3D12PipelineState *lights_ = nullptr, *di_ = nullptr, *di_fast_ = nullptr, *di_spatial_ = nullptr, *gi_ = nullptr, *gi_spatial_ = nullptr, *di_fill_ = nullptr;
    ID3D12PipelineState *di_rl_ = nullptr, *di_fast_rl_ = nullptr, *di_spatial_rl_ = nullptr, *gi_rl_ = nullptr, *gi_spatial_rl_ = nullptr;   // lighting mood / specular variants
    bool relight_ = false;
    ID3D12Resource* di_res_[3] = {};
    ID3D12Resource* gi_res_[3] = {};
    ID3D12Resource* aux_ = nullptr;
    uint32_t pane_ = 0;              // split screen: the pane being recorded
    uint64_t pane_frame_[kPanes] = {};   // the frame each pane was last recorded in
    uint64_t bytes_ = 0, frame_ = 1, last_frame_ = ~0ull;
    bool last_di_ = false, last_gi_ = false;
    uint64_t pic_last_ = ~0ull;                       // last_frame_ / last_di_ / last_gi_ before the latest record() (split screen)
    bool pic_di_ = false, pic_gi_ = false, advanced_ = false;
    std::function<void(ID3D12GraphicsCommandList*, const char*)> marker_;
};

} // namespace gdl::rt
