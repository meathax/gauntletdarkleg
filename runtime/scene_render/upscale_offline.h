#pragma once
// Offline DLSS / DLSS Ray Reconstruction for gdl_scene_play (headless checks of the ray-traced lighting denoiser,
// docs/raytracing.md). Uses the upscaler module (runtime/upscale) directly, as the presenter's stage does: Streamline
// is started before the device, the device is created through it, the scene renderer renders at the render size with
// jitter, and the module evaluates into an output texture that is read back.

#include <d3d12.h>
#include <dxgi1_6.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "scene_renderer.h"
#include "upscale/sl_device.h"
#include "upscale/upscaler.h"
#include "gpu/rt/rt_guides.h"

namespace gdl::scene_render {

class UpscaleOffline {
public:
    // Starts Streamline and creates the device and queue through it. rr: request Ray Reconstruction from the renderer.
    UpscaleOffline(bool rr, gdl::upscale::Quality q, uint32_t out_w, uint32_t out_h) : rr_(rr), q_(q), out_w_(out_w), out_h_(out_h) {
        std::string err;
        gdl::upscale::streamline::InitParams ip;
        ip.frameGeneration = false;
        if (!gdl::upscale::streamline::init(ip, &err)) throw std::runtime_error("Streamline: " + err);
        IDXGIFactory6* f = nullptr;
        ck(gdl::upscale::streamline::createFactory(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(&f)), "factory");
        ck(f->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter_)), "adapter");
        f->Release();
        DXGI_ADAPTER_DESC1 ad{};
        adapter_->GetDesc1(&ad);
        luid_ = ad.AdapterLuid; vendor_ = ad.VendorId;
        ck(gdl::upscale::streamline::createDevice(adapter_, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev_)), "device");
        D3D12_COMMAND_QUEUE_DESC qd{};
        ck(dev_->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue_)), "queue");
        gdl::upscale::recommendedRenderSize(gdl::upscale::Technique::Dlss, q, out_w, out_h, render_w_, render_h_);
        gdl::rt::request_ray_reconstruction(rr);
    }
    ~UpscaleOffline() {
        gdl::rt::request_ray_reconstruction(false);
        if (queue_ && fence_) { ++fv_; queue_->Signal(fence_, fv_); wait(); }
        up_.reset();
        for (IUnknown* u : std::initializer_list<IUnknown*>{rb_, out_, cmd_, alloc_, fence_, qheap_, qrb_, queue_, dev_, adapter_}) if (u) u->Release();
        if (event_) CloseHandle(event_);
        gdl::upscale::streamline::shutdown();
    }
    DeviceBinding binding() const { DeviceBinding b; b.device = dev_; b.queue = queue_; return b; }
    uint32_t render_width() const { return render_w_; }
    uint32_t render_height() const { return render_h_; }
    const std::string& description() const { return description_; }
    uint64_t rr_frames() const { return rr_frames_; }
    double last_gpu_ms() const { return gpu_ms_; }

    // After the renderer has rendered (sync) into colour / motion / depth (RENDER_TARGET, RENDER_TARGET, DEPTH_WRITE):
    // upscales into the output and returns its RGBA8 pixels.
    bool evaluate(ID3D12Resource* colour, ID3D12Resource* motion, ID3D12Resource* depth, const FrameInfo& info, bool reset, std::vector<uint8_t>& rgba) {
        if (!up_) create();
        D3D12_RESOURCE_STATES rd = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        ck(alloc_->Reset(), "alloc reset");
        ck(cmd_->Reset(alloc_, nullptr), "list reset");
        D3D12_RESOURCE_BARRIER b[3] = {tr(colour, D3D12_RESOURCE_STATE_RENDER_TARGET, rd), tr(motion, D3D12_RESOURCE_STATE_RENDER_TARGET, rd),
                                       tr(depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, rd)};
        cmd_->ResourceBarrier(3, b);
        gdl::upscale::Resources r;
        r.colour = colour; r.motion = motion; r.depth = depth; r.output = out_;
        r.inputState = rd; r.outputState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        gdl::upscale::FrameData f;
        f.frameIndex = frame_++;
        f.jitterX = info.jitter_x; f.jitterY = info.jitter_y;
        camera(info, f);
        f.reset = reset || frame_ == 1;
        gdl::rt::RrGuides g;
        if (rr_ && gdl::rt::take(g, serial_) && g.width == render_w_ && g.height == render_h_) {
            r.normals = g.normals; r.normalsState = g.normals_state;
            r.diffuseAlbedo = g.diffuse_albedo; r.diffuseAlbedoState = g.diffuse_state;
            r.specularAlbedo = g.specular_albedo; r.specularAlbedoState = g.specular_state;
            std::memcpy(f.worldToView, g.world_to_view, sizeof f.worldToView);
        }
        cmd_->EndQuery(qheap_, D3D12_QUERY_TYPE_TIMESTAMP, 0);
        const bool ok = up_->evaluate(cmd_, r, f);
        cmd_->EndQuery(qheap_, D3D12_QUERY_TYPE_TIMESTAMP, 1);
        cmd_->ResolveQueryData(qheap_, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, qrb_, 0);
        if (ok && up_->rayReconstructionLast()) ++rr_frames_;
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd_->ResourceBarrier(3, b);
        D3D12_RESOURCE_BARRIER o = tr(out_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmd_->ResourceBarrier(1, &o);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = rb_; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp_;
        src.pResource = out_; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        std::swap(o.Transition.StateBefore, o.Transition.StateAfter);
        cmd_->ResourceBarrier(1, &o);
        ck(cmd_->Close(), "close");
        ID3D12CommandList* lists[] = {cmd_};
        queue_->ExecuteCommandLists(1, lists);
        ++fv_;
        queue_->Signal(fence_, fv_);
        wait();
        uint64_t* t = nullptr;
        UINT64 freq = 0;
        if (SUCCEEDED(queue_->GetTimestampFrequency(&freq)) && freq && SUCCEEDED(qrb_->Map(0, nullptr, reinterpret_cast<void**>(&t)))) {
            gpu_ms_ = static_cast<double>(t[1] - t[0]) * 1000.0 / static_cast<double>(freq);
            qrb_->Unmap(0, nullptr);
        }
        uint8_t* p = nullptr;
        ck(rb_->Map(0, nullptr, reinterpret_cast<void**>(&p)), "map");
        rgba.resize(static_cast<size_t>(out_w_) * out_h_ * 4);
        for (uint32_t y = 0; y < out_h_; ++y) std::memcpy(rgba.data() + static_cast<size_t>(y) * out_w_ * 4, p + fp_.Offset + static_cast<size_t>(y) * fp_.Footprint.RowPitch, out_w_ * 4u);
        rb_->Unmap(0, nullptr);
        return ok;
    }

private:
    static void ck(HRESULT hr, const char* what) { if (FAILED(hr)) { char b[96]; std::snprintf(b, sizeof b, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr)); throw std::runtime_error(b); } }
    static D3D12_RESOURCE_BARRIER tr(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES c) {
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = a; b.Transition.StateAfter = c;
        return b;
    }
    void wait() {
        if (fence_->GetCompletedValue() < fv_) { fence_->SetEventOnCompletion(fv_, event_); WaitForSingleObject(event_, INFINITE); }
    }
    // FrameData from the renderer's camera (as runtime/upscale/upscale_stage.cpp cameraToFrame)
    static void mul4(const double* a, const double* b, double* o) {
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { double s = 0; for (int k = 0; k < 4; ++k) s += a[i * 4 + k] * b[k * 4 + j]; o[i * 4 + j] = s; }
    }
    static bool inv4(const double* m, double* out) {
        double a[4][8];
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i ? 1.0 : 0.0);
        for (int c = 0; c < 4; ++c) {
            int p = c;
            for (int r = c + 1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
            if (std::fabs(a[p][c]) < 1e-12) return false;
            for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[p][j]);
            const double d = a[c][c];
            for (int j = 0; j < 8; ++j) a[c][j] /= d;
            for (int r = 0; r < 4; ++r) if (r != c) { const double k = a[r][c]; for (int j = 0; j < 8; ++j) a[r][j] -= k * a[c][j]; }
        }
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) out[i * 4 + j] = a[i][j + 4];
        return true;
    }
    static void camera(const FrameInfo& c, gdl::upscale::FrameData& f) {
        double v[16] = {}, pv[16] = {}, p[16], pp[16], a[16], b[16], inv[16], ctp[16];
        for (int i = 0; i < 12; ++i) { v[i] = c.view[i]; pv[i] = c.prev_view[i]; }
        v[15] = pv[15] = 1.0;
        for (int i = 0; i < 16; ++i) { p[i] = c.projection[i]; pp[i] = c.prev_projection[i]; }
        mul4(p, v, a); mul4(pp, pv, b);
        if (!inv4(a, inv)) for (int i = 0; i < 16; ++i) inv[i] = i % 5 == 0 ? 1.0 : 0.0;
        mul4(b, inv, ctp);
        for (int i = 0; i < 16; ++i) { f.viewToClip[i] = c.projection[i]; f.clipToPrevClip[i] = static_cast<float>(ctp[i]); }
        for (int k = 0; k < 3; ++k) { f.cameraPos[k] = c.camera_position[k]; f.cameraRight[k] = c.view[k]; f.cameraUp[k] = c.view[4 + k]; f.cameraForward[k] = c.view[8 + k]; }
        f.nearPlane = c.near_z;
        f.fovY = 2.0f * std::atan(1.0f / c.projection[5]);
        f.aspect = c.projection[5] / c.projection[0];
    }
    void create() {
        gdl::upscale::CreateParams cp;
        cp.device = dev_; cp.queue = queue_; cp.adapterLuid = &luid_; cp.vendorId = vendor_;
        cp.technique = gdl::upscale::Technique::Dlss; cp.quality = q_;
        cp.renderW = render_w_; cp.renderH = render_h_; cp.outW = out_w_; cp.outH = out_h_;
        cp.flags = rr_ ? gdl::upscale::kFlagRayReconstruction : gdl::upscale::kFlagNone;
        std::string err;
        up_ = gdl::upscale::Upscaler::create(cp, &err);
        if (!up_) throw std::runtime_error("DLSS: " + err);
        description_ = up_->description();
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = out_w_; d.Height = out_h_; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ck(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&out_)), "output");
        UINT64 total = 0;
        dev_->GetCopyableFootprints(&d, 0, 1, 0, &fp_, nullptr, nullptr, &total);
        D3D12_HEAP_PROPERTIES rp{}; rp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ck(dev_->CreateCommittedResource(&rp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&rb_)), "readback");
        bd.Width = 16;
        ck(dev_->CreateCommittedResource(&rp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&qrb_)), "query readback");
        D3D12_QUERY_HEAP_DESC qh{}; qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 2;
        ck(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&qheap_)), "query heap");
        ck(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&alloc_)), "allocator");
        ck(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc_, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&cmd_)), "list");
        cmd_->Close();
        ck(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence_)), "fence");
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    bool rr_;
    gdl::upscale::Quality q_;
    uint32_t out_w_, out_h_, render_w_ = 0, render_h_ = 0;
    IDXGIAdapter1* adapter_ = nullptr;
    ID3D12Device* dev_ = nullptr;
    ID3D12CommandQueue* queue_ = nullptr;
    LUID luid_{};
    uint32_t vendor_ = 0;
    std::unique_ptr<gdl::upscale::Upscaler> up_;
    ID3D12Resource *out_ = nullptr, *rb_ = nullptr, *qrb_ = nullptr;
    ID3D12QueryHeap* qheap_ = nullptr;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp_{};
    ID3D12CommandAllocator* alloc_ = nullptr;
    ID3D12GraphicsCommandList* cmd_ = nullptr;
    ID3D12Fence* fence_ = nullptr;
    HANDLE event_ = nullptr;
    uint64_t fv_ = 0, serial_ = 0, rr_frames_ = 0;
    uint32_t frame_ = 0;
    double gpu_ms_ = 0;
    std::string description_;
};

} // namespace gdl::scene_render
