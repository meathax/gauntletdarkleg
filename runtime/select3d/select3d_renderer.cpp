// The select-screen hero renderer (presenter thread): the heroes of the overlay's request drawn by a private
// SceneRenderer (the port's own scene renderer with the Enhancements of the request) into one band of the arcade
// picture, then reduced to display size with straight alpha (coverage from the depth buffer of a supersampled render)
// for the overlay (presenter_stages.h OverlayTextureSource). Reads only the private hero RAM (hero_rig.h) and the disk.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include "select3d_bridge.h"
#include "hero_rig.h"
#include "select3d_scene.h"
#include "../scene/hero_perform.h"
#include "../scene/hero_perform_folder.h"
#include "gpu/gpu_context.h"
#include "gpu/presenter_stages.h"
#include "scene_fsys_adapter.h"
#include "scene_renderer.h"
#include "fsys.h"
#include "../shader_disk_cache.h"
#include "../scene_render/scene_pso.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <cstring>
#include <string>
#include <vector>

namespace gdl::select3d {
namespace {

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void ok(HRESULT r, const char* what) { if (FAILED(r)) throw std::runtime_error(std::string("select3d: ") + what); }
template <class T> void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

constexpr char kShader[] = R"hlsl(
Texture2D<float4> colour : register(t0);
Texture2D<float> depth : register(t1);
cbuffer C : register(b0) { float ss; float iw; float ih; float taps; };
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 ps(float4 pos : SV_Position) : SV_Target {
    // the footprint of this output pixel in the supersampled render: taps x taps samples
    float2 base = floor(pos.xy) * ss;
    float3 sum = 0; float cover = 0; float n = 0;
    for (float y = 0; y < taps; ++y)
        for (float x = 0; x < taps; ++x) {
            int2 at = int2(min(base + (float2(x, y) + 0.5) * ss / taps, float2(iw - 1, ih - 1)));
            sum += colour.Load(int3(at, 0)).rgb;
            cover += depth.Load(int3(at, 0)) > 0 ? 1.0 : 0.0;
            n += 1;
        }
    sum /= n; cover /= n;
    // straight alpha over a black clear; light without coverage (glows) keeps its brightness as alpha
    float a = max(cover, min(1.0, max(sum.r, max(sum.g, sum.b))));
    return a > 0 ? float4(sum / a, a) : float4(0, 0, 0, 0);
}
)hlsl";

class Renderer final : public gpu::OverlayTextureSource {
public:
    void frame(uint32_t, uint32_t) override {
        note_presenter_frame(now_s());
        std::lock_guard lock(mutex_);
        try { step(false); }
        catch (const std::exception& e) { fail(e); }
    }
    // Without the Direct3D 12 presenter (SDL presenter, headless runs): the UI thread renders and reads the band back.
    bool cpu_frame(std::vector<uint32_t>& rgba, uint32_t& w, uint32_t& h) {
        std::lock_guard lock(mutex_);
        try {
            if (!step(true)) return false;
            wait_idle();
            uint8_t* mapped = nullptr;
            ok(readback_->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "map");
            w = ow_; h = oh_;
            rgba.resize(size_t(w) * h);
            for (uint32_t y = 0; y < h; ++y)
                std::memcpy(&rgba[size_t(y) * w], mapped + footprint_.Offset + size_t(y) * footprint_.Footprint.RowPitch, size_t(w) * 4);
            D3D12_RANGE none{0, 0};
            readback_->Unmap(0, &none);
            return true;
        } catch (const std::exception& e) { fail(e); return false; }
    }
    ID3D12Resource* texture(uint64_t id) override { return id == kBandTextureId && shown_ ? out_ : nullptr; }

private:
    void fail(const std::exception& e) {
        if (status_.error.empty()) std::fprintf(stderr, "SELECT3D: %s (3D heroes off for this session)\n", e.what());
        status_.error = e.what(); status_.ready = false; broken_ = true; publish_status(status_);
    }
    // ---- state
    std::mutex mutex_;                            // frame() (presenter thread) and cpu_frame() (UI thread, no presenter)
    bool broken_ = false, shown_ = false;
    ID3D12Resource* readback_ = nullptr;          // cpu_frame() only
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint_{};
    Status status_;
    double last_request_ = 0;
    std::string disk_path_;
    std::future<std::unique_ptr<FsysDisk>> disk_job_;
    std::unique_ptr<FsysDisk> disk_;
    std::unique_ptr<scene::FsysFileSource> files_;
    std::unique_ptr<scene::TextureSource> textures_;
    std::unique_ptr<HeroStore> store_;
    scene::HeroPerformer performer_;              // the heroes' own performances
    std::filesystem::path performer_folder_;
    std::unique_ptr<scene_render::SceneRenderer> renderer_;
    std::future<std::unique_ptr<scene_render::SceneRenderer>> job_;
    RenderSettings job_settings_{};
    uint32_t renderer_w_ = 0, renderer_h_ = 0, job_w_ = 0, job_h_ = 0;
    RenderSettings settings_{};
    uint32_t iw_ = 0, ih_ = 0, ow_ = 0, oh_ = 0;
    float ss_ = 1;
    // GPU objects (the shared device)
    ID3D12Device* device_ = nullptr;
    ID3D12CommandQueue* queue_ = nullptr;
    ID3D12Resource *colour_ = nullptr, *motion_ = nullptr, *depth_ = nullptr, *out_ = nullptr;
    ID3D12DescriptorHeap *rtv_ = nullptr, *dsv_ = nullptr, *srv_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    ID3D12CommandAllocator* alloc_[2] = {};
    ID3D12GraphicsCommandList* list_ = nullptr;
    ID3D12Fence* fence_ = nullptr;
    HANDLE event_ = nullptr;
    uint64_t fence_value_ = 0, submitted_[2] = {};
    unsigned list_index_ = 0;
    bool out_readable_ = false;      // out_ is in PIXEL_SHADER_RESOURCE

    void wait_idle() {
        if (!fence_ || !queue_) return;
        ok(queue_->Signal(fence_, ++fence_value_), "signal");
        if (fence_->GetCompletedValue() < fence_value_) { fence_->SetEventOnCompletion(fence_value_, event_); WaitForSingleObject(event_, INFINITE); }
    }
    void free_targets() {
        wait_idle();
        release(colour_); release(motion_); release(depth_); release(out_); release(readback_);
        iw_ = ih_ = ow_ = oh_ = 0; shown_ = false; out_readable_ = false;
    }
    void free_all() {
        free_targets();
        if (job_.valid()) { try { (void)job_.get(); } catch (...) {} }   // it holds the texture source
        renderer_.reset(); renderer_w_ = renderer_h_ = 0;
        store_.reset(); textures_.reset(); files_.reset(); disk_.reset(); disk_path_.clear();
        status_ = Status{}; publish_status(status_);
    }

    static std::string canonical_scene_cache_dir() {
        std::error_code ec;
        const wchar_t* root = _wgetenv(L"GDL_DATA_ROOT");
        if (!root || !*root) root = _wgetenv(L"RECOMPLAUNCHER_DATA");
        const auto cache = (root && *root)
            ? (std::filesystem::path(root) / "cache" / "scene")
            : (std::filesystem::temp_directory_path(ec) / "gdl_scene_shaders");
        if (ec) return {};
        std::filesystem::create_directories(cache, ec);
        if (ec) return {};
        const auto u8 = cache.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    }

    void ensure_pipeline() {
        if (pso_) return;
        gpu::GpuContext& context = gpu::shared_context();
        device_ = context.device; queue_ = context.queue;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 3;
        ok(device_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtv_)), "rtv heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; hd.NumDescriptors = 1;
        ok(device_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&dsv_)), "dsv heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = 2; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        ok(device_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&srv_)), "srv heap");
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; params[0].Constants.Num32BitValues = 4;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &range; params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd{2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ID3DBlob *blob = nullptr, *err = nullptr;
        ok(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err), "root signature");
        ok(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_)), "root");
        release(blob); release(err);
        const std::string cache_dir = canonical_scene_cache_dir();
        auto compile_cached = [&](const char* entry, const char* target) -> ID3DBlob* {
            ID3DBlob* code = nullptr;
            std::string cpath;
            if (!cache_dir.empty()) {
                uint64_t h = 1469598103934665603ull;
                auto mix = [&](const char* s, size_t n) { for (size_t i = 0; i < n; ++i) { h ^= static_cast<uint8_t>(s[i]); h *= 1099511628211ull; } };
                mix(kShader, sizeof kShader - 1); mix(entry, std::strlen(entry) + 1); mix(target, std::strlen(target) + 1);
                char nm[96];
                std::snprintf(nm, sizeof nm, "/select3d_%s_%016llx.cso", entry, static_cast<unsigned long long>(h));
                cpath = cache_dir + nm;
                std::string bytes;
                if (gdl::shader_cache_read(cpath, bytes) && gdl::shader_cache_valid_dxbc(bytes) &&
                    SUCCEEDED(D3DCreateBlob(bytes.size(), &code))) {
                    std::memcpy(code->GetBufferPointer(), bytes.data(), bytes.size());
                    return code;
                }
            }
            ID3DBlob* cerr = nullptr;
            ok(D3DCompile(kShader, sizeof kShader - 1, "select3d", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &cerr), entry);
            release(cerr);
            if (!cpath.empty()) gdl::shader_cache_store(cpath, code->GetBufferPointer(), code->GetBufferSize());
            return code;
        };
        ID3DBlob* vs = compile_cached("vs", "vs_5_0");
        ID3DBlob* ps = compile_cached("ps", "ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root_;
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}; pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1; pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; pd.SampleDesc.Count = 1;
        {
            gdl::pso::BuildScope build_scope;
            ok(gdl::pso::create_graphics(device_, &pd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_)), "pso");
        }
        release(vs); release(ps);
        for (auto*& a : alloc_) ok(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&a)), "allocator");
        ok(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc_[0], nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&list_)), "list");
        list_->Close();
        ok(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence_)), "fence");
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    ID3D12Resource* texture2d(uint32_t w, uint32_t h, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
                              DXGI_FORMAT clear_format) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = format; d.SampleDesc.Count = 1; d.Flags = flags;
        D3D12_CLEAR_VALUE cv{}; cv.Format = clear_format;
        ID3D12Resource* r = nullptr;
        ok(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, &cv, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), "texture");
        return r;
    }

    void ensure_targets(uint32_t ow, uint32_t oh) {
        // supersampling: 2x at 1080p, 1.5x at 1440p, 1.25x at 4K (the internal band stays near 1900 rows at most)
        const float ss = oh <= 800 ? 2.0f : oh <= 1200 ? 1.5f : 1.25f;
        const uint32_t iw = uint32_t(std::lround(ow * ss)), ih = uint32_t(std::lround(oh * ss));
        if (ow == ow_ && oh == oh_ && colour_) return;
        free_targets();
        renderer_.reset();             // its size is fixed at construction
        ow_ = ow; oh_ = oh; iw_ = iw; ih_ = ih; ss_ = ss;
        colour_ = texture2d(iw, ih, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_R8G8B8A8_UNORM);
        motion_ = texture2d(iw, ih, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_R16G16_FLOAT);
        depth_ = texture2d(iw, ih, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, DXGI_FORMAT_D32_FLOAT);
        out_ = texture2d(ow, oh, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_R8G8B8A8_UNORM);
        const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_->GetCPUDescriptorHandleForHeapStart();
        device_->CreateRenderTargetView(colour_, nullptr, h); h.ptr += inc;
        device_->CreateRenderTargetView(motion_, nullptr, h); h.ptr += inc;
        device_->CreateRenderTargetView(out_, nullptr, h);
        D3D12_DEPTH_STENCIL_VIEW_DESC dd{}; dd.Format = DXGI_FORMAT_D32_FLOAT; dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device_->CreateDepthStencilView(depth_, &dd, dsv_->GetCPUDescriptorHandleForHeapStart());
        const UINT sinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE s = srv_->GetCPUDescriptorHandleForHeapStart();
        device_->CreateShaderResourceView(colour_, nullptr, s); s.ptr += sinc;
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{}; sd.Format = DXGI_FORMAT_R32_FLOAT; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(depth_, &sd, s);
    }

    // The scene renderer for these settings and the target size. It is built on a worker (shader compilation would stall
    // the presenter); until it exists the previous one keeps drawing, or (none yet) nothing is drawn. False: none ready.
    bool ensure_renderer(const RenderSettings& rs) {
        if (renderer_ && rs == settings_ && renderer_w_ == iw_ && renderer_h_ == ih_) return true;
        if (job_.valid()) {
            if (job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return renderer_ != nullptr && renderer_w_ == iw_ && renderer_h_ == ih_;
            std::unique_ptr<scene_render::SceneRenderer> built;
            try { built = job_.get(); } catch (const std::exception& e) { throw std::runtime_error(std::string("hero renderer: ") + e.what()); }
            if (job_settings_ == rs && job_w_ == iw_ && job_h_ == ih_) {
                if (renderer_) wait_idle();
                renderer_ = std::move(built); settings_ = rs; renderer_w_ = iw_; renderer_h_ = ih_;
                return true;
            }
            // settings or size changed while it was built: build again (the stale one was never used)
        }
        job_settings_ = rs; job_w_ = iw_; job_h_ = ih_;
        scene_render::RenderOptions ro;
        ro.width = iw_; ro.height = ih_; ro.aspect = float(iw_) / float(ih_);
        ro.msaa = 1; ro.aniso = unsigned(std::clamp(rs.anisotropy, 1, 16)); ro.mips = true; ro.hud = false; ro.particles = false; ro.fog = false;
        ro.character_shading = rs.character_shading; ro.material_model = unsigned(rs.material_model);
        ro.pbr_texture_detail = unsigned(rs.pbr_texture_detail); ro.environment_lighting = unsigned(rs.environment_lighting);
        ro.geometry_detail = unsigned(rs.geometry_detail);
        // no ray tracing, path tracing or screen effects: three small figures on a painted backdrop
        ro.rt_level = 0; ro.rt_gi_level = 0; ro.path_tracing = 0; ro.rt_volumetrics = 0; ro.contact_shadows = 0;
        ro.material_maps = 0; ro.parallax_relief = 0; ro.water_quality = 0; ro.sky_quality = 0; ro.draw_distance = 0;
        ro.precreate_states = true; ro.gamma = true;
        ro.shader_cache_dir = canonical_scene_cache_dir();
        scene_render::DeviceBinding binding;
        binding.device = device_; binding.queue = queue_;
        scene::TextureSource* textures = textures_.get();
        job_ = std::async(std::launch::async, [ro, textures, binding] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            return std::make_unique<scene_render::SceneRenderer>(ro, textures, binding);
        });
        return renderer_ != nullptr && renderer_w_ == iw_ && renderer_h_ == ih_;
    }

    // Draws the newest request into out_ (and with `readback` copies it to readback_). False: nothing drawn.
    bool step(bool readback) {
        if (broken_) return false;
        Request rq;
        const double now = now_s();
        const bool fresh = take_request(rq);
        if (fresh) last_request_ = now;
        if (!fresh || rq.pic_w < 64 || rq.pic_h < 48) {
            if (store_ && now - last_request_ > 20.0) free_all();          // not on the select screen any more: give the memory back
            else if (shown_ && now - last_request_ > 0.5) { shown_ = false; status_.ready = false; publish_status(status_); }
            return false;
        }
        // the disk image: opened on a worker (indexing takes a moment), the overlay keeps the arcade art meanwhile
        if (!disk_ || rq.disk != disk_path_) {
            if (!disk_job_.valid()) {
                if (rq.disk != disk_path_) { free_all(); disk_path_ = rq.disk; }
                const std::string path = rq.disk;
                disk_job_ = std::async(std::launch::async, [path]() -> std::unique_ptr<FsysDisk> {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                    try { return std::make_unique<FsysDisk>(std::filesystem::u8path(path)); } catch (...) { return nullptr; }
                });
            }
            if (disk_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
            disk_ = disk_job_.get();
            if (!disk_) throw std::runtime_error("cannot read the disk image " + rq.disk);
            files_ = std::make_unique<scene::FsysFileSource>(*disk_);
            textures_ = std::make_unique<scene::TextureSource>(files_.get());
            store_ = std::make_unique<HeroStore>();
            performer_folder_ = scene::performance_folder();
            renderer_.reset();
        }
        ensure_pipeline();
        const uint32_t ow = rq.pic_w, oh = uint32_t(std::lround(rq.pic_h * (kBandBottom - kBandTop) / 384.0f));
        ensure_targets(ow, oh);
        if (!ensure_renderer(rq.settings)) return false;

        // ---- the stage: one camera, a hero per column (select3d_scene.cpp, shared with the off-screen tool)
        scene::SceneFrame f;
        Status out = status_;
        performer_.open(scene::performances_wanted(std::getenv("GDL_HD_HEROES"), std::getenv("GDL_HERO_MOTION")) ? performer_folder_ : std::filesystem::path{});
        build_stage_frame(*store_, *files_, rq.columns, renderer_->game_width(), f, out.shown_class, &performer_);
        out.error = store_->error();

        // ---- record: the scene renderer submits its own list; then the reduction to display size
        scene_render::OutputTargets targets;
        const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        targets.colour = rtv_->GetCPUDescriptorHandleForHeapStart().ptr;
        targets.motion = targets.colour + inc;
        targets.depth = dsv_->GetCPUDescriptorHandleForHeapStart().ptr;
        renderer_->render(store_->guest(), f, nullptr, nullptr, targets, nullptr);

        const unsigned li = list_index_; list_index_ ^= 1;
        if (submitted_[li] && fence_->GetCompletedValue() < submitted_[li]) { fence_->SetEventOnCompletion(submitted_[li], event_); WaitForSingleObject(event_, INFINITE); }
        ok(alloc_[li]->Reset(), "allocator reset");
        ok(list_->Reset(alloc_[li], pso_), "list reset");
        auto barrier = [](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
            D3D12_RESOURCE_BARRIER x{}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r;
            x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; x.Transition.StateBefore = a; x.Transition.StateAfter = b; return x;
        };
        D3D12_RESOURCE_BARRIER pre[3] = {barrier(colour_, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                         barrier(depth_, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                         barrier(out_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        list_->ResourceBarrier(out_readable_ ? 3 : 2, pre);
        D3D12_CPU_DESCRIPTOR_HANDLE o = rtv_->GetCPUDescriptorHandleForHeapStart(); o.ptr += 2 * inc;
        list_->OMSetRenderTargets(1, &o, FALSE, nullptr);
        const D3D12_VIEWPORT vp{0, 0, float(ow_), float(oh_), 0, 1};
        const D3D12_RECT sc{0, 0, LONG(ow_), LONG(oh_)};
        list_->RSSetViewports(1, &vp); list_->RSSetScissorRects(1, &sc);
        list_->SetGraphicsRootSignature(root_);
        ID3D12DescriptorHeap* heaps[] = {srv_};
        list_->SetDescriptorHeaps(1, heaps);
        const float k[4] = {ss_, float(iw_), float(ih_), ss_ >= 1.9f ? 2.0f : 3.0f};
        list_->SetGraphicsRoot32BitConstants(0, 4, k, 0);
        list_->SetGraphicsRootDescriptorTable(1, srv_->GetGPUDescriptorHandleForHeapStart());
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list_->DrawInstanced(3, 1, 0, 0);
        D3D12_RESOURCE_BARRIER post[3] = {barrier(colour_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                                          barrier(depth_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE),
                                          barrier(out_, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
        list_->ResourceBarrier(3, post);
        if (readback) {
            if (!readback_) {
                D3D12_RESOURCE_DESC d = out_->GetDesc();
                UINT64 total = 0;
                device_->GetCopyableFootprints(&d, 0, 1, 0, &footprint_, nullptr, nullptr, &total);
                D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC bd{};
                bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
                bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                ok(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource),
                                                    reinterpret_cast<void**>(&readback_)), "readback");
            }
            D3D12_RESOURCE_BARRIER c = barrier(out_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list_->ResourceBarrier(1, &c);
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = readback_; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = footprint_;
            src.pResource = out_; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            c = barrier(out_, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            list_->ResourceBarrier(1, &c);
        }
        ok(list_->Close(), "list close");
        ID3D12CommandList* lists[] = {list_};
        queue_->ExecuteCommandLists(1, lists);
        ok(queue_->Signal(fence_, ++fence_value_), "signal");
        submitted_[li] = fence_value_;
        out_readable_ = true;
        shown_ = true;
        out.serial = rq.serial; out.rendered_at = now; out.ready = true; out.width = ow_; out.height = oh_;
        out.gpu_ms = renderer_->stats().gpu_ms;
        status_ = out;
        publish_status(status_);
        return true;
    }
};

// Registered with the presenter when this file is linked (the Windows game build).
struct Register {
    Register() {
        static Renderer* renderer = new Renderer;   // never destroyed: the presenter thread may outlive static destruction
        gpu::set_overlay_texture_source(renderer);
        set_cpu_renderer([](std::vector<uint32_t>& rgba, uint32_t& w, uint32_t& h) { return renderer->cpu_frame(rgba, w, h); });
        set_renderer_available(true);
    }
} register_renderer;

} // namespace
} // namespace gdl::select3d
