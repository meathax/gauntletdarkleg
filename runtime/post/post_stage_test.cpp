// post_stage_test: drives gdl::post::PresenterPostStage exactly as the
// presenter does (runtime/gpu/presenter.cpp render_and_present): one open
// direct command list per displayed frame, FrameTime for display time T,
// GpuImage of source A (picture in the top-left of a larger exchange texture)
// or source B (high-resolution, wide), a RenderTarget in RENDER_TARGET state,
// new_image only when the image is fresh, at most three frames in flight.
//
//   post_stage_test --runtime-dir DIR --preset-dir DIR [--a FILE ...] [--b FILE ...]
//                   --look off|clean|arcade_cabinet|consumer_tv|custom [--custom FILE]
//                   --source a|b --out-size WxH --display-hz HZ --frames N
//                   [--beam] [--crt-source native|highres|asis] [--shot FRAME --shot-out PNG --crop X,Y,W,H]
//                   [--switch-at FRAME --switch-look LOOK]
//   post_stage_test --runtime-dir DIR --hdr-check
//   post_stage_test --runtime-dir DIR --preset-dir DIR --held-check
//
// Prints one RESULT line per run: GPU time per frame (timestamp queries
// around PostStage::frame), CPU time of frame(), stage status.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wincodec.h>

#include "post_stage.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace gdl::post;
namespace gpu = gdl::gpu;

namespace {

template <class T> struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    Com(Com&& o) noexcept : p(o.p) { o.p = nullptr; }
    Com& operator=(Com&& o) noexcept { if (this != &o) { if (p) p->Release(); p = o.p; o.p = nullptr; } return *this; }
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
    T** put() { if (p) { p->Release(); p = nullptr; } return &p; }
    T* get() const { return p; }
};

void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[160];
        snprintf(text, sizeof text, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
}

struct Image { uint32_t w = 0, h = 0; std::vector<uint8_t> rgba; };

std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

Image load_ppm(const std::string& path) {
    std::ifstream in(fs::path(widen(path)), std::ios::binary);
    std::string magic; in >> magic;
    if (magic != "P6") throw std::runtime_error("not a P6 PPM: " + path);
    auto next = [&]() { std::string t; while (in >> t) { if (t[0] == '#') { std::string r; std::getline(in, r); continue; } return std::stoul(t); } throw std::runtime_error("PPM header"); };
    Image img; img.w = static_cast<uint32_t>(next()); img.h = static_cast<uint32_t>(next()); next(); in.get();
    std::vector<uint8_t> rgb(size_t(img.w) * img.h * 3);
    in.read(reinterpret_cast<char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    img.rgba.resize(size_t(img.w) * img.h * 4);
    for (size_t i = 0; i < size_t(img.w) * img.h; ++i) { for (int c = 0; c < 3; ++c) img.rgba[i * 4 + c] = rgb[i * 3 + c]; img.rgba[i * 4 + 3] = 255; }
    return img;
}

IWICImagingFactory* wic() {
    static IWICImagingFactory* f = nullptr;
    if (!f) { CoInitializeEx(nullptr, COINIT_MULTITHREADED); check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)), "WIC"); }
    return f;
}

Image load_image(const std::string& path) {
    const std::string ext = fs::path(path).extension().string();
    if (ext == ".ppm" || ext == ".PPM") return load_ppm(path);
    Com<IWICBitmapDecoder> dec;
    check(wic()->CreateDecoderFromFilename(widen(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put()), ("open " + path).c_str());
    Com<IWICBitmapFrameDecode> frame; check(dec->GetFrame(0, frame.put()), "GetFrame");
    Com<IWICFormatConverter> conv; check(wic()->CreateFormatConverter(conv.put()), "converter");
    check(conv->Initialize(frame.get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom), "convert");
    Image img; check(conv->GetSize(&img.w, &img.h), "GetSize");
    img.rgba.resize(size_t(img.w) * img.h * 4);
    check(conv->CopyPixels(nullptr, img.w * 4, static_cast<UINT>(img.rgba.size()), img.rgba.data()), "CopyPixels");
    for (size_t i = 3; i < img.rgba.size(); i += 4) img.rgba[i] = 255;
    return img;
}

void save_png(const std::string& path, const Image& img) {
    Com<IWICStream> stream; check(wic()->CreateStream(stream.put()), "CreateStream");
    check(stream->InitializeFromFilename(widen(path).c_str(), GENERIC_WRITE), ("create " + path).c_str());
    Com<IWICBitmapEncoder> enc; check(wic()->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.put()), "encoder");
    check(enc->Initialize(stream.get(), WICBitmapEncoderNoCache), "encoder init");
    Com<IWICBitmapFrameEncode> frame; check(enc->CreateNewFrame(frame.put(), nullptr), "frame");
    check(frame->Initialize(nullptr), "frame init");
    check(frame->SetSize(img.w, img.h), "size");
    std::vector<uint8_t> bgr(size_t(img.w) * img.h * 3);
    for (size_t i = 0; i < size_t(img.w) * img.h; ++i) { bgr[i * 3] = img.rgba[i * 4 + 2]; bgr[i * 3 + 1] = img.rgba[i * 4 + 1]; bgr[i * 3 + 2] = img.rgba[i * 4]; }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR; check(frame->SetPixelFormat(&fmt), "pixel format");
    check(frame->WritePixels(img.h, img.w * 3, static_cast<UINT>(bgr.size()), bgr.data()), "write");
    check(frame->Commit(), "commit"); check(enc->Commit(), "commit");
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER x{}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r;
    x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; x.Transition.StateBefore = a; x.Transition.StateAfter = b; return x;
}

// ---- a minimal "presenter": device, queue, frame slots, fence ---------------
struct Host {
    Com<ID3D12Device> device;
    Com<ID3D12CommandQueue> queue;
    Com<ID3D12Fence> fence;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    uint64_t value = 0;
    static constexpr unsigned kSlots = 3;   // as the presenter
    Com<ID3D12CommandAllocator> alloc[kSlots];
    uint64_t slot_fence[kSlots] = {};
    Com<ID3D12GraphicsCommandList> list;
    Com<ID3D12QueryHeap> qheap;
    Com<ID3D12Resource> qread;
    uint32_t max_queries = 0;
    uint64_t freq = 0;

    Host(uint32_t queries) {
        Com<IDXGIFactory6> f; check(CreateDXGIFactory2(0, IID_PPV_ARGS(f.put())), "factory");
        Com<IDXGIAdapter1> ad; check(f->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(ad.put())), "adapter");
        DXGI_ADAPTER_DESC1 desc{}; ad->GetDesc1(&desc);
        fwprintf(stderr, L"adapter: %ls\n", desc.Description);
        check(D3D12CreateDevice(ad.get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(device.put())), "device");
        D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device->CreateCommandQueue(&qd, IID_PPV_ARGS(queue.put())), "queue");
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.put())), "fence");
        for (auto& a : alloc) check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(a.put())), "allocator");
        check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0].get(), nullptr, IID_PPV_ARGS(list.put())), "list");
        list->Close();
        max_queries = queries * 2 + 2;
        D3D12_QUERY_HEAP_DESC hd{}; hd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; hd.Count = max_queries;
        check(device->CreateQueryHeap(&hd, IID_PPV_ARGS(qheap.put())), "query heap");
        qread = buffer(D3D12_HEAP_TYPE_READBACK, uint64_t(max_queries) * 8);
        queue->GetTimestampFrequency(&freq);
    }
    Com<ID3D12Resource> buffer(D3D12_HEAP_TYPE type, uint64_t bytes) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = bytes; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Com<ID3D12Resource> r;
        check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(r.put())), "buffer");
        return r;
    }
    Com<ID3D12Resource> texture(uint32_t w, uint32_t h, DXGI_FORMAT fmt, bool rt, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = fmt; d.SampleDesc.Count = 1;
        if (rt) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        Com<ID3D12Resource> r;
        check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(r.put())), "texture");
        return r;
    }
    void wait(uint64_t v) {
        if (fence->GetCompletedValue() < v) { fence->SetEventOnCompletion(v, event); WaitForSingleObject(event, INFINITE); }
    }
    ID3D12GraphicsCommandList* begin(unsigned slot) {
        wait(slot_fence[slot]);
        check(alloc[slot]->Reset(), "allocator reset");
        check(list->Reset(alloc[slot].get(), nullptr), "list reset");
        return list.get();
    }
    void submit(unsigned slot) {
        check(list->Close(), "close");
        ID3D12CommandList* l[] = {list.get()};
        queue->ExecuteCommandLists(1, l);
        check(queue->Signal(fence.get(), ++value), "signal");
        slot_fence[slot] = value;
    }
    void idle() { check(queue->Signal(fence.get(), ++value), "signal"); wait(value); }

    // Upload an RGBA8 image into the top-left of a (possibly larger) texture, left in PIXEL_SHADER_RESOURCE.
    Com<ID3D12Resource> upload(const Image& img, uint32_t tw, uint32_t th) {
        Com<ID3D12Resource> tex = texture(tw, th, DXGI_FORMAT_R8G8B8A8_UNORM, false, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_RESOURCE_DESC d = tex->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{}; UINT64 total = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
        Com<ID3D12Resource> up = buffer(D3D12_HEAP_TYPE_UPLOAD, total);
        uint8_t* map = nullptr; check(up->Map(0, nullptr, reinterpret_cast<void**>(&map)), "map");
        // Fill the unused area with magenta: it must never show.
        for (uint32_t y = 0; y < th; ++y)
            for (uint32_t x = 0; x < tw; ++x) {
                uint8_t* p = map + fp.Offset + size_t(y) * fp.Footprint.RowPitch + size_t(x) * 4;
                if (x < img.w && y < img.h) std::memcpy(p, &img.rgba[(size_t(y) * img.w + x) * 4], 4);
                else { p[0] = 255; p[1] = 0; p[2] = 255; p[3] = 255; }
            }
        up->Unmap(0, nullptr);
        auto* cmd = begin(0);
        D3D12_TEXTURE_COPY_LOCATION dst{}; dst.pResource = tex.get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{}; src.pResource = up.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        auto b = transition(tex.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &b);
        submit(0); idle();
        return tex;
    }
    // Read back a render target (RENDER_TARGET state, left so). Raw rows, tightly packed.
    std::vector<uint8_t> readback(ID3D12Resource* rt, uint32_t& bpp) {
        idle();
        D3D12_RESOURCE_DESC d = rt->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{}; UINT64 total = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
        Com<ID3D12Resource> rb = buffer(D3D12_HEAP_TYPE_READBACK, total);
        auto* cmd = begin(0);
        auto b = transition(rt, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE); cmd->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION dst{}; dst.pResource = rb.get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp;
        D3D12_TEXTURE_COPY_LOCATION src{}; src.pResource = rt; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        b = transition(rt, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET); cmd->ResourceBarrier(1, &b);
        submit(0); idle();
        bpp = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
        std::vector<uint8_t> out(size_t(d.Width) * d.Height * bpp);
        uint8_t* map = nullptr; check(rb->Map(0, nullptr, reinterpret_cast<void**>(&map)), "map rb");
        for (uint32_t y = 0; y < d.Height; ++y) std::memcpy(&out[size_t(y) * d.Width * bpp], map + fp.Offset + size_t(y) * fp.Footprint.RowPitch, size_t(d.Width) * bpp);
        rb->Unmap(0, nullptr);
        return out;
    }
};

struct Target {
    Com<ID3D12Resource> res;
    Com<ID3D12DescriptorHeap> heap;
    gpu::RenderTarget rt;
    Target(Host& h, uint32_t w, uint32_t hgt, DXGI_FORMAT fmt) {
        res = h.texture(w, hgt, fmt, true, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 1;
        check(h.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(heap.put())), "rtv heap");
        rt.resource = res.get(); rt.rtv = heap->GetCPUDescriptorHandleForHeapStart(); rt.format = fmt; rt.width = w; rt.height = hgt;
        rt.color_space = fmt == DXGI_FORMAT_R10G10B10A2_UNORM ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : fmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
        h.device->CreateRenderTargetView(res.get(), nullptr, rt.rtv);
    }
};

float half_to_float(uint16_t h) {
    const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m | 1024), int(e) - 25);
    return s ? -v : v;
}
double nits_to_pq(double n) {
    const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    const double y = std::pow(std::clamp(n / 10000.0, 0.0, 1.0), m1);
    return std::pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
}
double pq_to_nits(double e) {
    const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    const double p = std::pow(e, 1.0 / m2);
    return 10000.0 * std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
}

struct Options {
    std::wstring runtime_dir;
    std::string preset_dir = "presets";
    std::vector<std::string> a_files, b_files;
    Look look = Look::Off, switch_look = Look::Off;
    std::string custom;
    char source = 'a';
    uint32_t ow = 3840, oh = 2160;
    double display_hz = 120.0, source_hz = 60.386;
    uint32_t frames = 600, switch_at = 0, drop_every = 0;
    bool beam = false, hdr_check = false, held_check = false, no_pad = false, realtime = false;
    CrtSource crt_source = CrtSource::Native;
    int64_t shot = -1;
    std::string shot_out;
    uint32_t cx = 0, cy = 0, cw = 0, ch = 0;
    std::string hdr_mode = "sdr";
    float paper = 200, peak = 1000;
};

[[noreturn]] void usage() {
    std::puts("see the comment at the top of post_stage_test.cpp");
    std::exit(2);
}

void percentile_line(const char* label, std::vector<double> v) {
    if (v.empty()) { std::printf("%s n=0\n", label); return; }
    std::sort(v.begin(), v.end());
    auto q = [&](double f) { return v[std::min(v.size() - 1, size_t(f * double(v.size())))]; };
    double mean = 0; for (double x : v) mean += x; mean /= double(v.size());
    std::printf("%s n=%zu mean=%.3f median=%.3f p95=%.3f max=%.3f ms\n", label, v.size(), mean, q(0.5), q(0.95), v.back());
}

int run(const Options& o) {
    Host host(o.frames);
    std::vector<Com<ID3D12Resource>> a_tex, b_tex;
    std::vector<Image> a_img, b_img;
    for (const auto& f : o.a_files) { a_img.push_back(load_image(f)); }
    for (const auto& f : o.b_files) { b_img.push_back(load_image(f)); }
    // Source A: the exchange texture is larger than the picture (after a resolution change).
    for (const auto& i : a_img) a_tex.push_back(host.upload(i, i.w + (o.no_pad ? 0 : 129), i.h + (o.no_pad ? 0 : 96)));
    for (const auto& i : b_img) b_tex.push_back(host.upload(i, i.w, i.h));
    if ((o.source == 'a' && a_tex.empty()) || (o.source == 'b' && b_tex.empty())) throw std::runtime_error("no input images for the source");

    DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (o.hdr_mode == "hdr10") fmt = DXGI_FORMAT_R10G10B10A2_UNORM;
    if (o.hdr_mode == "scrgb") fmt = DXGI_FORMAT_R16G16B16A16_FLOAT;
    Target target(host, o.ow, o.oh, fmt);

    PresenterPostStage::Init init;
    init.runtime_dir = o.runtime_dir;
    init.preset_dir = o.preset_dir;
    init.settings.look = o.look;
    init.settings.custom_preset = o.custom;
    init.settings.crt_source = o.crt_source;
    init.settings.chain.beam.enabled = o.beam;
    init.settings.chain.paper_white_nits = o.paper;
    init.settings.chain.peak_nits = o.peak;
    init.settings.chain.source_fps = static_cast<float>(o.source_hz);
    PresenterPostStage stage(host.device.get(), host.queue.get(), init);

    // Prime: one frame starts the preset build (the presenter would keep presenting meanwhile).
    std::vector<double> cpu_ms, gpu_ms, cpu_switch_ms;
    std::vector<uint32_t> gpu_skip;
    double clock_err_min = 1e9, clock_err_max = -1e9;
    uint64_t seq_prev = ~0ull;
    const double t0 = 0.0;
    double load_wait_s = 0;
    bool waited = false;
    std::string active_seen;
    const auto wall0 = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < o.frames; ++i) {
        const unsigned slot = i % Host::kSlots;
        gpu::FrameTime time;
        time.frame_index = i; time.display_hz = o.display_hz; time.display_interval = 1.0 / o.display_hz;
        time.display_time = t0 + double(i) / o.display_hz; time.vsync_locked = true;
        // The newest scanout at this display time (source A cadence) or the
        // interpolated scene time (source B, a new picture every refresh).
        gpu::GpuImage img;
        bool fresh = false;
        if (o.source == 'a') {
            const uint64_t seq = static_cast<uint64_t>(std::floor(time.display_time * o.source_hz));
            const size_t pick = size_t(seq / 2) % a_tex.size();     // the game swaps every second scanout
            img.color = a_tex[pick].get(); img.width = a_img[pick].w; img.height = a_img[pick].h;
            const D3D12_RESOURCE_DESC d = img.color->GetDesc();
            img.texture_width = uint32_t(d.Width); img.texture_height = d.Height;
            img.aspect = 4.0f / 3.0f; img.base_width = 511; img.base_height = 384;
            img.sequence = seq; img.source_time = double(seq);
            fresh = seq != seq_prev; seq_prev = seq;
        } else {
            const double fields = time.display_time * o.source_hz;
            const size_t pick = size_t(i) % b_tex.size();
            img.color = b_tex[pick].get(); img.width = img.texture_width = b_img[pick].w; img.height = img.texture_height = b_img[pick].h;
            img.aspect = float(img.width) / float(img.height);
            img.base_height = 384; img.base_width = uint32_t(std::lround(384.0 * img.aspect));
            img.sequence = i; img.source_time = fields; fresh = true;
        }
        img.fresh = fresh;
        img.target_width = o.ow; img.target_height = o.oh;

        if (o.switch_at && i == o.switch_at) {
            StageSettings s = stage.configuration(); s.look = o.switch_look; stage.configure(s);
        }
        if (o.realtime) {
            const auto due = wall0 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(time.display_time + load_wait_s));
            std::this_thread::sleep_until(due);
        }
        if (o.drop_every && i > 60 && i % o.drop_every == 0) { gpu_skip.push_back(i); continue; }   // presenter missed this refresh
        auto* cmd = host.begin(slot);
        cmd->EndQuery(host.qheap.get(), D3D12_QUERY_TYPE_TIMESTAMP, i * 2);
        const auto c0 = std::chrono::steady_clock::now();
        stage.frame(time, cmd, fresh ? &img : nullptr, img, target.rt);
        const double cms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        cmd->EndQuery(host.qheap.get(), D3D12_QUERY_TYPE_TIMESTAMP, i * 2 + 1);
        cmd->ResolveQueryData(host.qheap.get(), D3D12_QUERY_TYPE_TIMESTAMP, i * 2, 2, host.qread.get(), uint64_t(i) * 16);
        host.submit(slot);
        if (o.switch_at && i >= o.switch_at && i < o.switch_at + 120) cpu_switch_ms.push_back(cms);
        // Wait for the first preset before measuring (a real presenter just keeps going).
        if (i == 0 && !waited) {
            const auto w0 = std::chrono::steady_clock::now();
            stage.wait_until_loaded(30.0);
            load_wait_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
            waited = true;
        }
        if (i >= 60) cpu_ms.push_back(cms);
        if (o.switch_at) {
            const auto st = stage.status();
            if (st.active_preset != active_seen) { std::printf("  frame %u: active preset now '%s'\n", i, st.active_preset.c_str()); active_seen = st.active_preset; }
        }
        if (o.beam && fresh && i >= 120) {
            const auto st = stage.status();
            const double err = st.source_clock - img.source_time;
            clock_err_min = std::min(clock_err_min, err); clock_err_max = std::max(clock_err_max, err);
        }
        if (o.shot >= 0 && i == uint32_t(o.shot)) {
            uint32_t bpp = 0;
            std::vector<uint8_t> px = host.readback(target.res.get(), bpp);
            if (bpp == 4 && fmt == DXGI_FORMAT_R8G8B8A8_UNORM) {
                const uint32_t cw = o.cw ? o.cw : o.ow, chh = o.ch ? o.ch : o.oh;
                Image out; out.w = cw; out.h = chh; out.rgba.resize(size_t(cw) * chh * 4);
                for (uint32_t y = 0; y < chh; ++y) std::memcpy(&out.rgba[size_t(y) * cw * 4], &px[(size_t(y + o.cy) * o.ow + o.cx) * 4], size_t(cw) * 4);
                save_png(o.shot_out, out);
                // Source A: the magenta outside the valid region must never reach the output.
                uint64_t magenta = 0;
                for (size_t p = 0; p < size_t(o.ow) * o.oh; ++p) if (px[p * 4] > 200 && px[p * 4 + 1] < 40 && px[p * 4 + 2] > 200) {
                    if (magenta < 4) std::printf("  magenta-like pixel at %zu,%zu\n", p % o.ow, p / o.ow);
                    ++magenta;
                }
                std::printf("SHOT %s %ux%u at %u,%u; magenta pixels in the whole output: %llu\n", o.shot_out.c_str(), cw, chh, o.cx, o.cy, (unsigned long long)magenta);
            }
        }
    }
    host.idle();
    uint64_t* ts = nullptr;
    check(host.qread->Map(0, nullptr, reinterpret_cast<void**>(&ts)), "map ts");
    for (uint32_t i = 60; i < o.frames; ++i) if (std::find(gpu_skip.begin(), gpu_skip.end(), i) == gpu_skip.end()) gpu_ms.push_back(double(ts[i * 2 + 1] - ts[i * 2]) * 1000.0 / double(host.freq));
    host.qread->Unmap(0, nullptr);
    const auto st = stage.status();
    std::printf("RESULT look=%s source=%c out=%ux%u display=%.3fHz beam=%d crt_source=%u fmt=%s\n", look_name(o.look), o.source, o.ow, o.oh,
                o.display_hz, int(o.beam), unsigned(o.crt_source), o.hdr_mode.c_str());
    std::printf("  runtime: %s (%s); active preset: '%s'; wanted: '%s'; loads=%llu failures=%llu; error='%s'; first load wait %.3f s\n",
                st.runtime_available ? "yes" : "no", st.runtime_version.c_str(), st.active_preset.c_str(), st.wanted_preset.c_str(),
                (unsigned long long)st.preset_loads, (unsigned long long)st.preset_failures, st.last_error.c_str(), load_wait_s);
    std::printf("  chain %ux%u fmt=%d beam_active=%d beam_refreshes=%llu source_frames=%llu presents=%llu params=%zu auto_fixes=%u\n",
                st.chain.chain_width, st.chain.chain_height, int(st.chain.chain_format), int(st.chain.beam_active),
                (unsigned long long)st.chain.beam_refreshes, (unsigned long long)st.chain.source_frames, (unsigned long long)st.chain.presents,
                st.parameters.size(), st.chain.auto_fixes);
    percentile_line("  GPU per frame:", gpu_ms);
    percentile_line("  CPU frame():  ", cpu_ms);
    if (!cpu_switch_ms.empty()) percentile_line("  CPU frame() during preset switch:", cpu_switch_ms);
    if (o.beam) std::printf("  beam clock: span=%.5f clock-sequence at new images min %.3f max %.3f (target %.3f) resyncs=%llu missed=%llu\n",
                            st.span, clock_err_min, clock_err_max, 0.5, (unsigned long long)st.clock_resyncs, (unsigned long long)st.missed_refreshes);
    return 0;
}

// HDR10 / scRGB encode on a known ramp: numbers, not looks.
int hdr_check(const Options& o) {
    Host host(4);
    Image ramp; ramp.w = 512; ramp.h = 384; ramp.rgba.resize(size_t(512) * 384 * 4);
    for (uint32_t y = 0; y < 384; ++y)
        for (uint32_t x = 0; x < 512; ++x) {
            uint8_t* p = &ramp.rgba[(size_t(y) * 512 + x) * 4];
            const uint8_t v = uint8_t(x / 2);
            if (y < 256) { p[0] = p[1] = p[2] = v; }                 // grey ramp 0..255
            else if (y < 300) { p[0] = v; p[1] = 0; p[2] = 0; }      // red ramp
            else if (y < 340) { p[0] = 0; p[1] = v; p[2] = 0; }      // green ramp
            else { p[0] = 0; p[1] = 0; p[2] = v; }                   // blue ramp
            p[3] = 255;
        }
    Com<ID3D12Resource> tex = host.upload(ramp, 512 + 64, 384 + 32);
    int failures = 0;
    struct Case { const char* name; DXGI_FORMAT fmt; float paper, peak, gamma; };
    const Case cases[] = {
        {"hdr10", DXGI_FORMAT_R10G10B10A2_UNORM, 200, 1000, 2.2f},
        {"hdr10", DXGI_FORMAT_R10G10B10A2_UNORM, 600, 400, 2.2f},     // peak below paper white: limited
        {"hdr10", DXGI_FORMAT_R10G10B10A2_UNORM, 203, 1000, 0.0f},    // sRGB decode curve
        {"scrgb", DXGI_FORMAT_R16G16B16A16_FLOAT, 200, 1000, 2.2f},
        {"scrgb", DXGI_FORMAT_R16G16B16A16_FLOAT, 600, 400, 2.2f},
        {"sdr",   DXGI_FORMAT_R8G8B8A8_UNORM, 200, 1000, 2.2f},
    };
    const double m709to2020[3][3] = {{0.627404, 0.329283, 0.043313}, {0.069097, 0.919540, 0.011362}, {0.016391, 0.088013, 0.895595}};
    for (const Case& c : cases) {
        Target target(host, 512, 384, c.fmt);
        PresenterPostStage::Init init;
        init.runtime_dir = o.runtime_dir; init.preset_dir = o.preset_dir;
        init.settings.look = Look::Off;
        init.settings.chain.passthrough_filter = PassThroughFilter::Nearest;
        init.settings.chain.paper_white_nits = c.paper; init.settings.chain.peak_nits = c.peak;
        init.settings.chain.sdr_decode_gamma = c.gamma;
        PresenterPostStage stage(host.device.get(), host.queue.get(), init);
        gpu::GpuImage img;
        img.color = tex.get(); img.width = 512; img.height = 384; img.texture_width = 576; img.texture_height = 416;
        img.aspect = 4.0f / 3.0f; img.base_width = 512; img.base_height = 384; img.fresh = true;
        gpu::FrameTime time; time.display_hz = 60; time.display_interval = 1.0 / 60;
        auto* cmd = host.begin(0);
        stage.frame(time, cmd, &img, img, target.rt);
        host.submit(0);
        uint32_t bpp = 0;
        std::vector<uint8_t> px = host.readback(target.res.get(), bpp);
        const auto cs = stage.status().color_space;
        double worst = 0, worst_rel = 0; int checked = 0, worst_code = 0;
        double white = 0, mid_expect = 0, mid_got = 0;
        for (uint32_t y : {100u, 280u, 320u, 360u}) {
            const int channel = y < 256 ? -1 : y < 300 ? 0 : y < 340 ? 1 : 2;
            for (uint32_t x = 1; x < 512; x += 2) {
                const double v = double(x / 2) / 255.0;
                const double lin_in = c.gamma > 0 ? std::pow(v, double(c.gamma))
                                    : (v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
                double rgb709[3] = {0, 0, 0};
                for (int k = 0; k < 3; ++k) rgb709[k] = (channel < 0 || channel == k) ? lin_in : 0.0;
                double expect[3], got[3];
                const size_t idx = size_t(y) * 512 + x;
                if (c.fmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
                    uint32_t w; std::memcpy(&w, &px[idx * 4], 4);
                    const uint32_t e[3] = {w & 1023, (w >> 10) & 1023, (w >> 20) & 1023};
                    for (int k = 0; k < 3; ++k) {
                        double r2020 = 0; for (int j = 0; j < 3; ++j) r2020 += m709to2020[k][j] * rgb709[j];
                        expect[k] = std::min(r2020 * c.paper, double(c.peak));
                        got[k] = pq_to_nits(double(e[k]) / 1023.0);
                        const int want_code = int(std::lround(nits_to_pq(expect[k]) * 1023.0));
                        worst_code = std::max(worst_code, std::abs(int(e[k]) - want_code));
                    }
                } else if (c.fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                    uint16_t hh[4]; std::memcpy(hh, &px[idx * 8], 8);
                    for (int k = 0; k < 3; ++k) { expect[k] = std::min(rgb709[k] * c.paper, double(c.peak)); got[k] = double(half_to_float(hh[k])) * 80.0; }
                } else {
                    for (int k = 0; k < 3; ++k) { expect[k] = ((channel < 0 || channel == k) ? v : 0.0) * 255.0; got[k] = px[idx * 4 + k]; }
                }
                for (int k = 0; k < 3; ++k) {
                    const double err = std::fabs(got[k] - expect[k]);
                    // Quantisation allowance: one 10-bit PQ step (about 0.9% of the value), FP16 (0.1%), one 8-bit step.
                    const double rel = expect[k] > 0.5 ? err / expect[k] : 0.0;
                    worst = std::max(worst, err);
                    if (expect[k] > 0.5) worst_rel = std::max(worst_rel, rel);
                    const double allow = c.fmt == DXGI_FORMAT_R10G10B10A2_UNORM ? std::max(0.012 * expect[k], 0.02)
                                       : c.fmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? std::max(0.002 * expect[k], 0.002) : 0.51;
                    if (err > allow) {
                        if (failures < 8) std::printf("  FAIL %s x=%u y=%u ch=%d expect %.4f got %.4f\n", c.name, x, y, k, expect[k], got[k]);
                        ++failures;
                    }
                    ++checked;
                }
                if (channel < 0 && x == 511) white = got[0];
                if (channel < 0 && x == 255) { mid_expect = expect[0]; mid_got = got[0]; }
            }
        }
        if (c.fmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
            std::printf("HDR %s: largest difference from the exactly rounded 10-bit PQ code: %d code(s)\n", c.name, worst_code);
            if (worst_code > 1) ++failures;
        }
        std::printf("HDR %s fmt=%d paper=%.0f peak=%.0f decode=%s stage_cs=%u: %d values, max abs err %.4f %s, max rel err %.4f; "
                    "white %.2f (expect %.2f); level 127 %.4f (expect %.4f)\n",
                    c.name, int(c.fmt), c.paper, c.peak, c.gamma > 0 ? "gamma2.2" : "sRGB", unsigned(cs), checked, worst,
                    c.fmt == DXGI_FORMAT_R8G8B8A8_UNORM ? "codes" : "nits", worst_rel, white,
                    c.fmt == DXGI_FORMAT_R8G8B8A8_UNORM ? 255.0 : std::min<double>(c.paper, c.peak), mid_got, mid_expect);
    }
    std::printf("HDR check: %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}

// A picture held by a paused game (no new image) while the target changes: a CRT look must be made again for the new size
// and colour space, exactly as if the picture had arrived on that target, not stretched from the one made for the old one.
int held_check(const Options& o) {
    Host host(4);
    Image pic; pic.w = 512; pic.h = 384; pic.rgba.resize(size_t(512) * 384 * 4);
    for (uint32_t y = 0; y < 384; ++y)
        for (uint32_t x = 0; x < 512; ++x) {
            uint8_t* p = &pic.rgba[(size_t(y) * 512 + x) * 4];
            const bool on = ((x / 32) ^ (y / 32)) & 1;
            p[0] = on ? 230 : uint8_t(x / 2); p[1] = on ? 180 : 60; p[2] = on ? 90 : uint8_t(y / 2); p[3] = 255;
        }
    Com<ID3D12Resource> tex = host.upload(pic, 512, 384);
    int failures = 0;
    struct Size { uint32_t w, h; DXGI_FORMAT fmt; };
    struct Case { const char* name; Look look; const char* custom; Size from, to; };
    const DXGI_FORMAT sdr = DXGI_FORMAT_R8G8B8A8_UNORM, scrgb = DXGI_FORMAT_R16G16B16A16_FLOAT;
    const std::string hdr_preset = o.preset_dir + "/../third_party/slang-shaders/hdr/crt-sony-megatron-default-hdr.slangp";
    const Case cases[] = {
        {"larger window", Look::ConsumerTV, "", {960, 720, sdr}, {1440, 1080, sdr}},
        {"smaller window", Look::ConsumerTV, "", {1440, 1080, sdr}, {960, 720, sdr}},
        {"SDR to HDR, HDR-aware preset", Look::Custom, hdr_preset.c_str(), {960, 720, sdr}, {960, 720, scrgb}},
    };
    for (const Case& c : cases) {
        std::vector<uint8_t> shot[2];
        for (int held = 0; held < 2; ++held) {
            const Size sizes[2] = {held ? c.from : c.to, c.to};
            PresenterPostStage::Init init;
            init.runtime_dir = o.runtime_dir; init.preset_dir = o.preset_dir;
            init.settings.look = c.look; init.settings.custom_preset = c.custom;
            PresenterPostStage stage(host.device.get(), host.queue.get(), init);
            gpu::GpuImage img;
            img.color = tex.get(); img.width = img.texture_width = 512; img.height = img.texture_height = 384;
            img.aspect = 4.0f / 3.0f; img.base_width = 512; img.base_height = 384; img.fresh = true; img.sequence = 1;
            gpu::FrameTime time; time.display_hz = 60; time.display_interval = 1.0 / 60;
            for (int part = 0; part < 2; ++part) {
                Target target(host, sizes[part].w, sizes[part].h, sizes[part].fmt);
                const auto show = [&](bool fresh) { auto* cmd = host.begin(0); stage.frame(time, cmd, fresh ? &img : nullptr, img, target.rt); host.submit(0); host.idle(); };
                show(part == 0);
                for (int k = 0; k < 6000 && (stage.status().loading || stage.status().active_preset != stage.status().wanted_preset); ++k) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); show(false); }
                if (stage.status().active_preset.empty()) { std::printf("  FAIL %s: no preset (%s)\n", c.name, stage.status().last_error.c_str()); ++failures; }
                show(false);
                uint32_t bpp = 0;
                if (part) shot[held] = host.readback(target.res.get(), bpp);
            }
        }
        size_t different = 0; int worst = 0;
        for (size_t i = 0; i < shot[0].size() && i < shot[1].size(); ++i) { const int d = std::abs(int(shot[0][i]) - int(shot[1][i])); different += d > 2; worst = std::max(worst, d); }
        std::printf("held picture, %s: %zu of %zu bytes differ from a fresh one (largest %d)\n", c.name, different, shot[0].size(), worst);
        if (shot[0].empty() || shot[0].size() != shot[1].size() || different) ++failures;
    }
    std::printf("held check: %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    auto need = [&](int& i) -> const char* { if (i + 1 >= argc) usage(); return argv[++i]; };
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--runtime-dir") { const std::string d = need(i); o.runtime_dir = widen(d); }
        else if (a == "--preset-dir") o.preset_dir = need(i);
        else if (a == "--a") o.a_files.push_back(need(i));
        else if (a == "--b") o.b_files.push_back(need(i));
        else if (a == "--look") { if (!parse_look(need(i), o.look)) usage(); }
        else if (a == "--switch-look") { if (!parse_look(need(i), o.switch_look)) usage(); }
        else if (a == "--switch-at") o.switch_at = uint32_t(atoi(need(i)));
        else if (a == "--custom") o.custom = need(i);
        else if (a == "--source") o.source = need(i)[0];
        else if (a == "--out-size") { if (sscanf(need(i), "%ux%u", &o.ow, &o.oh) != 2) usage(); }
        else if (a == "--display-hz") o.display_hz = atof(need(i));
        else if (a == "--source-hz") o.source_hz = atof(need(i));
        else if (a == "--frames") o.frames = uint32_t(atoi(need(i)));
        else if (a == "--beam") o.beam = true;
        else if (a == "--crt-source") { const std::string s = need(i); o.crt_source = s == "highres" ? CrtSource::HighRes : s == "asis" ? CrtSource::AsIs : CrtSource::Native; }
        else if (a == "--shot") o.shot = atoi(need(i));
        else if (a == "--shot-out") o.shot_out = need(i);
        else if (a == "--crop") { if (sscanf(need(i), "%u,%u,%u,%u", &o.cx, &o.cy, &o.cw, &o.ch) != 4) usage(); }
        else if (a == "--hdr") o.hdr_mode = need(i);
        else if (a == "--paper-white") o.paper = float(atof(need(i)));
        else if (a == "--peak") o.peak = float(atof(need(i)));
        else if (a == "--hdr-check") o.hdr_check = true;
        else if (a == "--held-check") o.held_check = true;
        else if (a == "--no-pad") o.no_pad = true;
        else if (a == "--drop-every") o.drop_every = uint32_t(atoi(need(i)));
        else if (a == "--realtime") o.realtime = true;
        else usage();
    }
    try {
        return o.held_check ? held_check(o) : o.hdr_check ? hdr_check(o) : run(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
