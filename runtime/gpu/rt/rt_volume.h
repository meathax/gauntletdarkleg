#pragma once
// Ray-traced volumetric fog (froxel grid) and contact shadows / contact occlusion for the native scene renderer.
// docs/raytracing.md, "Volumetric fog and contact shadows"; shaders: rt_volume.hlsl (DXIL in rt_volume_dxil.h, tools/gpu/rt/build_rt_volume.py).
//
// Header-only, used by runtime/scene_render/scene_renderer.cpp only. It is independent of RtLighting (no member of it
// is touched); with ray tracing on the renderer calls execute() right after RtLighting::execute() with the
// acceleration structure of that frame, with ray tracing off it calls execute_screen_space() for the contact term
// (depth buffer only). Nothing here reads or writes guest memory.

#include <d3d12.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include "rt_lighting.h"
#include "rt_volume_dxil.h"

namespace gdl::rt {

// Per-realm look of the volume (docs/raytracing.md, "Volumetric fog and contact shadows"): authored fog stays the base, this only tunes how much
// light the air scatters. Realm ids as in the game's table (docs/game_state_map.md section 8); -1 = hub / menus.
struct VolumeLook {
    float density = 1.0f;        // extinction scale (dust amount)
    float gain = 1.0f;           // scattered light gain
    float anisotropy = 0.45f;    // Henyey-Greenstein g: forward scattering towards a light seen through the haze
    float tint[3] = {1, 1, 1};   // colour of the scattered light, multiplied with the light's own colour
    float air_tau = 0.10f;       // clear-air optical depth over the whole range
    float bank = 0.0f;           // ground bank strength (0 = none)
    float bank_height = 1.2f;    // ... its scale height in scene radii
    float key = 1.0f;            // key light shafts
};
inline VolumeLook volume_look(int realm) {
    VolumeLook l;
    switch (realm) {
    case 1:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.50f; l.tint[0] = 1.00f; l.tint[1] = 0.93f; l.tint[2] = 0.82f; l.air_tau = 0.10f; break;                      // castle: torchlit dust
    case 2:  l.density = 1.00f; l.gain = 0.60f; l.anisotropy = 0.40f; l.tint[0] = 1.00f; l.tint[1] = 0.80f; l.tint[2] = 0.62f; l.air_tau = 0.12f; l.bank = 0.35f; break;     // mountain: haze lit by lava
    case 3:  l.density = 0.80f; l.gain = 1.10f; l.anisotropy = 0.60f; l.tint[0] = 1.00f; l.tint[1] = 0.92f; l.tint[2] = 0.74f; l.air_tau = 0.12f; l.key = 1.3f; break;       // desert: sun shafts in dust
    case 4:  l.density = 1.00f; l.gain = 0.75f; l.anisotropy = 0.60f; l.tint[0] = 0.90f; l.tint[1] = 1.00f; l.tint[2] = 0.82f; l.air_tau = 0.10f; l.bank = 0.55f; l.key = 1.2f; break;   // forest: ground mist, canopy shafts
    case 5:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.50f; l.tint[0] = 1.00f; l.tint[1] = 0.90f; l.tint[2] = 0.78f; l.air_tau = 0.12f; break;                      // temple
    case 6:  l.density = 1.00f; l.gain = 0.80f; l.anisotropy = 0.35f; l.tint[0] = 1.00f; l.tint[1] = 0.62f; l.tint[2] = 0.45f; l.air_tau = 0.14f; l.bank = 0.30f; break;     // hell: ember haze, kept thin
    case 7:  l.density = 0.80f; l.gain = 0.95f; l.anisotropy = 0.50f; l.tint[0] = 1.00f; l.tint[1] = 0.95f; l.tint[2] = 0.85f; l.air_tau = 0.08f; l.key = 1.1f; break;       // town
    case 8:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.45f; l.tint[0] = 1.00f; l.tint[1] = 0.90f; l.tint[2] = 0.80f; l.air_tau = 0.12f; break;                      // battleground: smoke and dust
    case 9:  l.density = 0.90f; l.gain = 1.05f; l.anisotropy = 0.55f; l.tint[0] = 0.80f; l.tint[1] = 0.92f; l.tint[2] = 1.00f; l.air_tau = 0.10f; l.bank = 0.45f; l.key = 1.2f; break; // ice: cold mist
    case 10: l.density = 1.00f; l.gain = 1.10f; l.anisotropy = 0.55f; l.tint[0] = 0.92f; l.tint[1] = 0.88f; l.tint[2] = 1.00f; l.air_tau = 0.12f; l.bank = 0.50f; break;     // dream
    case 11: l.density = 0.55f; l.gain = 1.00f; l.anisotropy = 0.65f; l.tint[0] = 1.00f; l.tint[1] = 0.97f; l.tint[2] = 0.90f; l.air_tau = 0.08f; l.key = 1.6f; break;       // sky: clean air, strong sun shafts
    case 12: l.density = 0.80f; l.gain = 0.95f; l.anisotropy = 0.50f; l.air_tau = 0.08f; break;                                                                               // secret levels
    default: l.density = 0.80f; l.gain = 0.90f; l.air_tau = 0.08f; break;
    }
    return l;
}

struct VolumeParams {
    int volume = 0;                // 0 off, 1 low, 2 medium, 3 high
    int contact = 0;               // 0 off, 1 low, 2 high
    int debug = 0;                 // 6 contact factor, 7 receiver classes, 8 scattered light x4, 9 transmittance
    int realm = -1;
    uint32_t width = 0, height = 0;
    uint32_t window[4] = {0, 0, 0, 0};
    float viewp[4] = {}, viewp_prev[4] = {}, screen[4] = {};
    float jitter[2] = {0, 0}, prev_jitter[2] = {0, 0};
    float light_vec[3] = {0, 0, 1}, light_intensity = 0;
    float shade[4] = {};
    float view_rot[9] = {};        // world -> view rotation, as RtLighting's Params
    float cam_y_world[3] = {0, 1, 0};
    float scene_scale = 10.0f;
    float ref_depth = 0.0f;        // median view depth of the scene's objects (volume range and density reference); 0 = from the scale
    DynamicLight lights[24] = {};
    uint32_t light_count = 0;
    float fog_rgb[3] = {0, 0, 0};
    bool fog_on = false;
    uint8_t fog_table[64] = {};
    float floor_y = 0.0f;
    bool has_floor = false;
    float time = 0.0f;             // seconds of game time
    float cur_to_prev[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};   // current view -> previous view, 3 rows of (xyz | t)
    float view_to_world[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; // current view -> world, 3 rows
    bool history_valid = false;
    uint32_t srv_depth = 0, srv_gbuf = 0, srv_albedo = 0, srv_motion = 0, srv_material = 0;
};

// The ray-traced scene of the frame (RtLighting accessors); tlas 0 = none
struct VolumeScene {
    D3D12_GPU_VIRTUAL_ADDRESS tlas = 0, geos = 0, vb = 0, ib = 0;
};

struct VolumeTimings { double volume_ms = 0, contact_ms = 0, apply_ms = 0; };

class RtVolume {
public:
    static constexpr uint32_t kSlots = 8;                   // descriptors used in the renderer's heap
    static constexpr uint32_t kMaxGridX = 200, kMaxGridY = 120, kMaxSlices = 64;

    RtVolume(ID3D12Device* device, ID3D12DescriptorHeap* heap, uint32_t first_slot, uint32_t width, uint32_t height)
        : w_(width), h_(height), heap_(heap), first_(first_slot) {
        dev_ = device;
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        check(dev_->CreateRootSignature(0, kVolCSVolInject, sizeof kVolCSVolInject, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_.put())), "volume root signature");
        check(dev_->CreateRootSignature(0, kVolPSContactSS, sizeof kVolPSContactSS, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_ss_.put())), "contact root signature");
        inject_ = compute(kVolCSVolInject, sizeof kVolCSVolInject);
        integrate_ = compute(kVolCSVolIntegrate, sizeof kVolCSVolIntegrate);
        contact_raw_ = compute(kVolCSContactRaw, sizeof kVolCSContactRaw);
        contact_temporal_ = compute(kVolCSContactTemporal, sizeof kVolCSContactTemporal);
        apply_ = graphics(rs_.get(), kVolVSApply, sizeof kVolVSApply, kVolPSApply, sizeof kVolPSApply);
        contact_ss_ = graphics(rs_ss_.get(), kVolVSApplySS, sizeof kVolVSApplySS, kVolPSContactSS, sizeof kVolPSContactSS);
        // volume: two history grids and the integrated grid (RGBA16F), the footprint depth of each column (R32F)
        for (int i = 0; i < 3; ++i) {
            vol_[i] = committed(tex3d_desc(kMaxGridX, kMaxGridY, kMaxSlices), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "volume grid");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            u.Texture3D.WSize = kMaxSlices;
            dev_->CreateUnorderedAccessView(vol_[i].get(), nullptr, &u, cpu(first_ + i));
        }
        coldepth_ = committed(tex2d_desc(kMaxGridX, kMaxGridY, DXGI_FORMAT_R32_FLOAT), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "column depth");
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R32_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(coldepth_.get(), nullptr, &u, cpu(first_ + 3));
        }
        for (int i = 0; i < 3; ++i) {      // contact: raw, history A, history B
            contact_[i] = committed(tex2d_desc(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "contact target");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(contact_[i].get(), nullptr, &u, cpu(first_ + 4 + i));
        }
        for (int i = 0; i < kRing; ++i) {
            cb_p_[i] = map(cb_[i], sizeof(Cb));
            qbuf_[i] = committed(buffer_desc(8 * kQueries), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "volume query buffer");
        }
        D3D12_QUERY_HEAP_DESC qh{};
        qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = kQueries;
        check(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(qheap_.put())), "volume query heap");
    }

    // Ray-traced frame: volume (when p.volume > 0) and contact (when p.contact > 0), applied into the bound colour
    // target (render target 0, viewport and scissor set by the caller; descriptor heap set; depth, G-buffer, albedo,
    // motion and material in a shader-resource state). Leaves the graphics root signature as ours.
    void execute(ID3D12GraphicsCommandList* list, const VolumeParams& p, const VolumeScene& scene, ID3D12CommandQueue* queue) {
        if (p.volume <= 0 && p.contact <= 0) return;
        read_timings(queue);
        const uint32_t ring = static_cast<uint32_t>(frame_ % kRing);
        Cb cb{};
        const Grid g = fill_constants(cb, p, ring);
        std::memcpy(cb_p_[ring], &cb, sizeof cb);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        list->SetComputeRootSignature(rs_.get());
        list->SetComputeRootConstantBufferView(0, cb_[ring]->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(1, scene.tlas);
        list->SetComputeRootShaderResourceView(2, scene.geos);
        list->SetComputeRootShaderResourceView(3, scene.vb);
        list->SetComputeRootShaderResourceView(4, scene.ib);
        if (p.volume > 0) {
            list->SetPipelineState(inject_.get());
            list->Dispatch((g.x + 3) / 4, (g.y + 3) / 4, (g.z + 3) / 4);
            uav_barrier(list);
            list->SetPipelineState(integrate_.get());
            list->Dispatch((g.x + 7) / 8, (g.y + 7) / 8, 1);
            uav_barrier(list);
        }
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        const uint32_t gx = (p.window[2] - p.window[0] + 7) / 8, gy = (p.window[3] - p.window[1] + 7) / 8;
        if (p.contact > 0 && gx && gy) {
            list->SetPipelineState(contact_raw_.get());
            list->Dispatch(gx, gy, 1);
            uav_barrier(list);
            list->SetPipelineState(contact_temporal_.get());
            list->Dispatch(gx, gy, 1);
            uav_barrier(list);
        }
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2);
        list->SetGraphicsRootSignature(rs_.get());
        list->SetGraphicsRootConstantBufferView(0, cb_[ring]->GetGPUVirtualAddress());
        list->SetGraphicsRootShaderResourceView(1, scene.tlas);
        list->SetGraphicsRootShaderResourceView(2, scene.geos);
        list->SetGraphicsRootShaderResourceView(3, scene.vb);
        list->SetGraphicsRootShaderResourceView(4, scene.ib);
        list->SetPipelineState(apply_.get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 3);
        list->ResolveQueryData(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, qbuf_[ring].get(), 0);
        recorded_[ring] = true;
        vol_ok_ = p.volume > 0;
        contact_ok_ = p.contact > 0;
        last_grid_ = g;
        last_window_[0] = p.window[0]; last_window_[1] = p.window[1]; last_window_[2] = p.window[2]; last_window_[3] = p.window[3];
        ++frame_;
    }

    // Frame without ray tracing: the screen-space contact term from the depth buffer (single sample, shader-resource
    // state; render target 0 = colour with viewport and scissor; heap set). Leaves the graphics root signature as ours.
    void execute_screen_space(ID3D12GraphicsCommandList* list, const VolumeParams& p, ID3D12CommandQueue* queue) {
        if (p.contact <= 0) return;
        read_timings(queue);
        const uint32_t ring = static_cast<uint32_t>(frame_ % kRing);
        Cb cb{};
        VolumeParams q = p;
        q.volume = 0;
        fill_constants(cb, q, ring);
        std::memcpy(cb_p_[ring], &cb, sizeof cb);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2);
        list->SetGraphicsRootSignature(rs_ss_.get());
        list->SetGraphicsRootConstantBufferView(0, cb_[ring]->GetGPUVirtualAddress());
        list->SetPipelineState(contact_ss_.get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 3);
        list->ResolveQueryData(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, qbuf_[ring].get(), 0);
        recorded_[ring] = true;
        ++frame_;
    }

    // No history for the next frame (cut, level change, size change)
    void reset_history() { vol_ok_ = contact_ok_ = false; }
    const VolumeTimings& timings() const { return timings_; }

private:
    static constexpr int kRing = 4;
    static constexpr uint32_t kQueries = 4;
    struct Grid { uint32_t x = 0, y = 0, z = 0; };
    struct Cb {
        float viewp[4], viewp_prev[4], screen[4], rtsize[4], window[4], jit[4], light_dir[4], up_dir[4], key[4], fogc[4], vol[4], grid[4],
            tune[4], look[4], bank[4], misc[4], contact[4], cstr[4], ext[4];
        float c2p[3][4], v2w[3][4];
        uint32_t srv0[4], u0[4], u1[4];
        float fogt[16][4];
        float light_data[72][4];
    };

    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) { char b[96]; std::snprintf(b, sizeof b, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr)); throw std::runtime_error(b); }
    }
    static D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return d;
    }
    static D3D12_RESOURCE_DESC tex2d_desc(uint32_t w, uint32_t h, DXGI_FORMAT f) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = f; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return d;
    }
    static D3D12_RESOURCE_DESC tex3d_desc(uint32_t w, uint32_t h, uint32_t depth) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D; d.Width = w; d.Height = h; d.DepthOrArraySize = static_cast<UINT16>(depth); d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return d;
    }
    Ref<ID3D12Resource> committed(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        Ref<ID3D12Resource> r;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(r.put())), what);
        return r;
    }
    uint8_t* map(Ref<ID3D12Resource>& r, uint64_t size) {
        r = committed(buffer_desc((size + 255) / 256 * 256), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "volume upload");
        void* q = nullptr;
        check(r->Map(0, nullptr, &q), "Map");
        return static_cast<uint8_t*>(q);
    }
    Ref<ID3D12PipelineState> compute(const uint8_t* code, size_t n) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs_.get(); d.CS = {code, n};
        Ref<ID3D12PipelineState> p;
        check(dev_->CreateComputePipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(p.put())), "volume compute pipeline");
        return p;
    }
    // full-screen triangle, dual-source blend into one RGBA8 target: dst * mul + add
    Ref<ID3D12PipelineState> graphics(ID3D12RootSignature* rs, const uint8_t* vs, size_t nvs, const uint8_t* ps, size_t nps) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs;
        d.VS = {vs, nvs};
        d.PS = {ps, nps};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_SRC1_COLOR;
        b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        Ref<ID3D12PipelineState> p;
        check(dev_->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(p.put())), "volume apply pipeline");
        return p;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t i) const { auto h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * inc_; return h; }
    static void uav_barrier(ID3D12GraphicsCommandList* cmd) {
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = nullptr;
        cmd->ResourceBarrier(1, &b);
    }
    // the results of the frame that used this ring entry four executions ago (finished: the renderer keeps two in flight)
    void read_timings(ID3D12CommandQueue* queue) {
        const uint32_t ring = static_cast<uint32_t>((frame_ + 2) % kRing);     // two executions back
        if (!recorded_[ring] || !queue) return;
        UINT64 freq = 0;
        uint64_t* t = nullptr;
        D3D12_RANGE rr{0, 8 * kQueries};
        if (FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(qbuf_[ring]->Map(0, &rr, reinterpret_cast<void**>(&t)))) return;
        const double k = 1000.0 / static_cast<double>(freq);
        if (t[1] >= t[0] && t[2] >= t[1] && t[3] >= t[2] && (t[3] - t[0]) * k < 1000.0) {
            timings_.volume_ms = (t[1] - t[0]) * k; timings_.contact_ms = (t[2] - t[1]) * k; timings_.apply_ms = (t[3] - t[2]) * k;
        }
        D3D12_RANGE wr{0, 0};
        qbuf_[ring]->Unmap(0, &wr);
    }

    static void norm3(float v[3]) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-9f) { v[0] /= l; v[1] /= l; v[2] /= l; } }

    Grid fill_constants(Cb& cb, const VolumeParams& p, uint32_t ring) {
        (void)ring;
        static const bool vol_debug = std::getenv("GDL_SCENE_VOL_DEBUG") != nullptr;   // diagnostic launch switch: read once, not per frame
        std::memcpy(cb.viewp, p.viewp, 16);
        std::memcpy(cb.viewp_prev, p.viewp_prev, 16);
        std::memcpy(cb.screen, p.screen, 16);
        cb.screen[3] = static_cast<float>(frame_ & 0xFFFF);
        cb.rtsize[0] = static_cast<float>(w_); cb.rtsize[1] = static_cast<float>(h_); cb.rtsize[2] = 1.0f / w_; cb.rtsize[3] = 1.0f / h_;
        for (int k = 0; k < 4; ++k) cb.window[k] = static_cast<float>(p.window[k]);
        cb.jit[0] = p.jitter[0]; cb.jit[1] = p.jitter[1]; cb.jit[2] = p.prev_jitter[0]; cb.jit[3] = p.prev_jitter[1];
        // key light and world up in view space: the convention of RtLighting (C-path shading, turned to come from above,
        // at least 35 degrees above the horizon)
        int ax = 0;
        for (int k = 1; k < 3; ++k) if (std::fabs(p.cam_y_world[k]) > std::fabs(p.cam_y_world[ax])) ax = k;
        const float sgn = p.cam_y_world[ax] >= 0 ? 1.0f : -1.0f;
        float up[3] = {p.view_rot[0 * 3 + ax] * sgn, p.view_rot[1 * 3 + ax] * sgn, p.view_rot[2 * 3 + ax] * sgn};
        norm3(up);
        float ld[3];   // world direction of the game's directional light, rotated into the view (as RtLighting)
        for (int r = 0; r < 3; ++r) ld[r] = p.view_rot[r * 3 + 0] * p.light_vec[0] + p.view_rot[r * 3 + 1] * p.light_vec[1] + p.view_rot[r * 3 + 2] * p.light_vec[2];
        norm3(ld);
        if (!(std::fabs(ld[0]) + std::fabs(ld[1]) + std::fabs(ld[2]) > 0.5f)) { ld[0] = up[0]; ld[1] = up[1]; ld[2] = up[2]; }
        float e = ld[0] * up[0] + ld[1] * up[1] + ld[2] * up[2];
        if (e < 0) { for (float& x : ld) x = -x; e = -e; }
        const float min_e = 0.574f;
        if (e < min_e) {
            float hz[3] = {ld[0] - up[0] * e, ld[1] - up[1] * e, ld[2] - up[2] * e};
            norm3(hz);
            const float ce = std::sqrt(1.0f - min_e * min_e);
            for (int k = 0; k < 3; ++k) ld[k] = hz[k] * ce + up[k] * min_e;
        }
        const float s = std::max(p.scene_scale, 0.5f);
        cb.light_dir[0] = ld[0]; cb.light_dir[1] = ld[1]; cb.light_dir[2] = ld[2]; cb.light_dir[3] = 0.035f;
        cb.up_dir[0] = up[0]; cb.up_dir[1] = up[1]; cb.up_dir[2] = up[2]; cb.up_dir[3] = s;

        const VolumeLook look = volume_look(p.realm);
        const int lv = std::clamp(p.volume, 0, 3);
        // key light: the game's own direct term (lit scale x intensity), as a white scatter source
        const float kd = std::clamp(p.shade[0] * p.light_intensity / 255.0f, 0.0f, 1.0f);
        // 2026-11-26: 0.10 -> 0.035. The key light reaches every froxel, so its scatter is a uniform veil; the frame goes through the
        // game's DAC gamma (about 1.7) afterwards, which turns a small add in the dark into a large lift of every black
        const float key_gain = 0.035f * look.key;
        cb.key[0] = cb.key[1] = cb.key[2] = kd * key_gain; cb.key[3] = s * 30.0f;
        cb.fogc[0] = p.fog_rgb[0]; cb.fogc[1] = p.fog_rgb[1]; cb.fogc[2] = p.fog_rgb[2]; cb.fogc[3] = p.fog_on ? 1.0f : 0.0f;
        // grid: tier sets the resolution; the aspect follows the 3D window
        static const uint32_t gx_of[4] = {0, 80, 128, 192}, gz_of[4] = {0, 24, 40, 64}, rays_of[4] = {0, 1, 2, 3};
        Grid g;
        if (lv > 0) {
            const float ww = static_cast<float>(std::max(1u, p.window[2] - p.window[0])), wh = static_cast<float>(std::max(1u, p.window[3] - p.window[1]));
            g.x = gx_of[lv];
            g.y = static_cast<uint32_t>(std::clamp(std::lround(g.x * wh / ww), 8l, static_cast<long>(kMaxGridY)));
            g.z = gz_of[lv];
        }
        const float near_z = std::max(p.screen[2], 1.0f);
        const float ref = std::clamp(p.ref_depth > 0.0f ? p.ref_depth : s * 20.0f, 30.0f, 800.0f);
        const float far_z = std::clamp(ref * 3.0f, near_z * 8.0f, 1500.0f);
        cb.ext[0] = ref;
        cb.vol[0] = static_cast<float>(lv); cb.vol[1] = static_cast<float>(g.z); cb.vol[2] = near_z; cb.vol[3] = far_z;
        if (vol_debug)
            std::fprintf(stderr, "volume: tier %d grid %ux%ux%u range %.1f..%.1f scale %.2f key %.3f lights %u realm %d fog %d floor %d y %.1f ref %.1f raw %.1f\n", lv, g.x, g.y, g.z, near_z, far_z, s, kd,
                         p.light_count, p.realm, p.fog_on ? 1 : 0, p.has_floor ? 1 : 0, p.floor_y, ref, p.ref_depth);
        if (vol_debug)
            for (uint32_t i = 0; i < std::min<uint32_t>(p.light_count, 24); ++i)
                std::fprintf(stderr, "  light %u pos %.1f %.1f %.1f range %.1f rgb %.2f %.2f %.2f energy %.2f\n", i, p.lights[i].position_range[0], p.lights[i].position_range[1],
                             p.lights[i].position_range[2], p.lights[i].position_range[3], p.lights[i].color_intensity[0], p.lights[i].color_intensity[1],
                             p.lights[i].color_intensity[2], p.lights[i].color_intensity[3]);
        cb.grid[0] = static_cast<float>(g.x); cb.grid[1] = static_cast<float>(g.y);
        cb.grid[2] = g.x ? 1.0f / g.x : 0.0f; cb.grid[3] = g.y ? 1.0f / g.y : 0.0f;
        static const float tier_gain[4] = {0, 1.6f, 1.6f, 1.6f};   // 5.0 until 2026-11-26: the haze sat at its cap everywhere (a uniform milky lift)   // tuned in the art pass (docs/raytracing.md)
        cb.tune[0] = look.density; cb.tune[1] = look.gain * tier_gain[lv]; cb.tune[2] = look.anisotropy; cb.tune[3] = look.air_tau * 0.55f;
        cb.look[0] = look.tint[0]; cb.look[1] = look.tint[1]; cb.look[2] = look.tint[2]; cb.look[3] = 0.35f;   // extinction share of the density
        // 2026-11-26: the ground banks at half their authored strength; at full strength they veiled every character standing in them
        cb.bank[0] = p.has_floor ? look.bank * 0.5f : 0.0f; cb.bank[1] = look.bank_height * std::max(s, ref * 0.04f); cb.bank[2] = p.floor_y; cb.bank[3] = p.time;
        const bool dims_same = last_grid_.x == g.x && last_grid_.y == g.y && last_grid_.z == g.z &&
                               std::memcmp(last_window_, p.window, sizeof last_window_) == 0;
        const unsigned hist = p.history_valid ? ((lv > 0 && vol_ok_ && dims_same ? 1u : 0u) | (p.contact > 0 && contact_ok_ ? 2u : 0u)) : 0u;
        cb.misc[0] = static_cast<float>(std::min<uint32_t>(p.light_count, 24)); cb.misc[1] = static_cast<float>(hist);
        cb.misc[2] = static_cast<float>(rays_of[lv]); cb.misc[3] = static_cast<float>(p.debug);
        // contact: shadow length, occlusion length (scene radii), overall strength; per-receiver strengths
        const int cl = std::clamp(p.contact, 0, 2);
        cb.contact[0] = static_cast<float>(cl); cb.contact[1] = s * 0.9f; cb.contact[2] = s * 0.55f; cb.contact[3] = cl >= 2 ? 1.0f : 0.8f;
        cb.cstr[0] = 0.55f; cb.cstr[1] = 0.40f; cb.cstr[2] = 0.60f; cb.cstr[3] = 0.50f;
        // current view -> previous view, view -> world
        std::memcpy(cb.c2p, p.cur_to_prev, sizeof cb.c2p);
        std::memcpy(cb.v2w, p.view_to_world, sizeof cb.v2w);
        const uint32_t cur = static_cast<uint32_t>(frame_ & 1), prv = cur ^ 1;
        cb.srv0[0] = p.srv_depth; cb.srv0[1] = p.srv_gbuf; cb.srv0[2] = p.srv_albedo; cb.srv0[3] = p.srv_motion;
        cb.u0[0] = first_ + prv; cb.u0[1] = first_ + cur; cb.u0[2] = first_ + 2; cb.u0[3] = first_ + 3;
        cb.u1[0] = first_ + 4; cb.u1[1] = first_ + 5 + prv; cb.u1[2] = first_ + 5 + cur; cb.u1[3] = p.srv_material;
        for (int k = 0; k < 64; ++k) cb.fogt[k >> 2][k & 3] = static_cast<float>(p.fog_table[k]);
        std::memset(cb.light_data, 0, sizeof cb.light_data);
        for (uint32_t i = 0; i < std::min<uint32_t>(p.light_count, 24); ++i) {
            std::memcpy(cb.light_data[i * 3 + 0], p.lights[i].position_range, 16);
            std::memcpy(cb.light_data[i * 3 + 1], p.lights[i].direction_kind, 16);
            std::memcpy(cb.light_data[i * 3 + 2], p.lights[i].color_intensity, 16);
            if (cb.light_data[i * 3 + 0][3] > 0.0f) cb.light_data[i * 3 + 0][3] *= 2.5f;     // the effect's light reaches twice as far (RtLighting)
            float* rgb = cb.light_data[i * 3 + 2];
            const float peak = std::max({rgb[0], rgb[1], rgb[2]});
            if (peak > 1e-4f) for (int k = 0; k < 3; ++k) rgb[k] /= peak;
        }
        return g;
    }

    uint32_t w_, h_;
    ID3D12Device* dev_ = nullptr;
    ID3D12DescriptorHeap* heap_;
    uint32_t first_, inc_ = 0;
    Ref<ID3D12RootSignature> rs_, rs_ss_;
    Ref<ID3D12PipelineState> inject_, integrate_, contact_raw_, contact_temporal_, apply_, contact_ss_;
    Ref<ID3D12Resource> vol_[3], coldepth_, contact_[3];
    Ref<ID3D12Resource> cb_[kRing], qbuf_[kRing];
    uint8_t* cb_p_[kRing] = {};
    bool recorded_[kRing] = {};
    Ref<ID3D12QueryHeap> qheap_;
    uint64_t frame_ = 0;
    bool vol_ok_ = false, contact_ok_ = false;
    Grid last_grid_;
    uint32_t last_window_[4] = {};
    VolumeTimings timings_;
};

} // namespace gdl::rt
