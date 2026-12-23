#pragma once
// Shared Direct3D 12 helpers of the special_fx L3 particle and L6 decal layers (owned by fxlayers_a): shader compile with
// the on-disk cache, root signatures, the effect atlases (assets/fx/*.png, loaded once with WIC, box-filtered to 1024²
// with 4 mips so both atlases stay inside the 12 MB standard GPU budget of §7), the one-time texture upload recorded on
// the first frame, and the GPU timestamp pair of a layer.

#include "shader_disk_cache.h"
#include "spfx_api.h"
#include "frame_contexts.h"

#include <d3dcompiler.h>
#include <wincodec.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace gdl::spfx::fxa {

template <class T> inline void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

inline void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) { char t[200]; std::snprintf(t, sizeof t, "special fx: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr)); throw std::runtime_error(t); }
}

inline D3D12_RESOURCE_DESC buffer_desc(uint64_t size, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = flags;
    return d;
}
inline ID3D12Resource* committed(ID3D12Device* dev, const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
    ID3D12Resource* r = nullptr;
    check(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), what);
    return r;
}
inline void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
    cmd->ResourceBarrier(1, &b);
}

inline ID3D12RootSignature* serialize_root(ID3D12Device* dev, const D3D12_ROOT_SIGNATURE_DESC& rd, const char* what) {
    ID3DBlob *blob = nullptr, *error = nullptr;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
        std::string m = std::string(what) + ": " + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
        rel(error);
        throw std::runtime_error(m);
    }
    ID3D12RootSignature* root = nullptr;
    const HRESULT hr = dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root));
    blob->Release();
    check(hr, what);
    return root;
}

// D3DCompile of `src` with SP_SAMPLES = msaa, cached as <dir>/<tag>_<entry>_<msaa>_<hash>.cso when a cache folder is set.
inline ID3DBlob* compile(const char* src, const char* tag, const char* entry, const char* target, unsigned msaa, const std::string& cache_dir) {
    char count[8];
    std::snprintf(count, sizeof count, "%u", msaa);
    std::string cache;
    if (!cache_dir.empty()) {
        uint64_t h = 1469598103934665603ull;
        for (const char* p = src; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
        char name[160];
        std::snprintf(name, sizeof name, "/%s_%s_%u_%016llx.cso", tag, entry, msaa, static_cast<unsigned long long>(h));
        cache = cache_dir + name;
        if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
            std::fseek(f, 0, SEEK_END);
            const long n = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            ID3DBlob* blob = nullptr;
            if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) && std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n) &&
                gdl::shader_cache_valid_dxbc(blob->GetBufferPointer(), static_cast<size_t>(n))) { std::fclose(f); return blob; }      // (a damaged file is compiled again)
            rel(blob);
            std::fclose(f);
        }
    }
    D3D_SHADER_MACRO macros[] = {{"SP_SAMPLES", count}, {nullptr, nullptr}};
    ID3DBlob *code = nullptr, *error = nullptr;
    const HRESULT hr = D3DCompile(src, std::strlen(src), tag, macros, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
    if (FAILED(hr)) {
        std::string m = std::string("special fx shader ") + tag + "/" + entry + ": " + (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
        rel(error);
        throw std::runtime_error(m);
    }
    rel(error);
    if (!cache.empty()) gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
    return code;
}

// ------------------------------------------------------------------------------------------------ atlas files
inline std::string exe_dir() {
    char p[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, p, MAX_PATH);
    std::string s(p, n);
    const size_t k = s.find_last_of("\\/");
    return k == std::string::npos ? std::string(".") : s.substr(0, k);
}
inline bool file_exists(const std::string& f) { const DWORD a = GetFileAttributesA(f.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
// GDL_SPFX_ASSETS=<dir>, <exe>/fx (package), assets/fx (repository, cwd), then assets/fx above the executable (builds).
inline std::string find_asset(const char* name) {
    std::vector<std::string> c;
    if (const char* e = std::getenv("GDL_SPFX_ASSETS")) if (*e) c.push_back(std::string(e) + "/" + name);
    const std::string exe = exe_dir();
    c.push_back(exe + "/fx/" + name);
    c.push_back(std::string("assets/fx/") + name);
    std::string d = exe;
    for (int up = 0; up < 6; ++up) {
        c.push_back(d + "/assets/fx/" + name);
        const size_t k = d.find_last_of("\\/");
        if (k == std::string::npos) break;
        d = d.substr(0, k);
    }
    for (const std::string& f : c) if (file_exists(f)) return f;
    return {};
}

struct Image { uint32_t w = 0, h = 0; std::vector<uint8_t> rgba; };
inline Image load_png(const std::string& file) {
    Image img;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* f = nullptr;
    IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* frame = nullptr; IWICFormatConverter* conv = nullptr;
    std::wstring w;   // UTF-8 path (falls back to the ANSI page): widening bytes one by one garbled any non-ASCII install folder
    for (UINT cp : {static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP)}) {
        const int n = MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, file.data(), static_cast<int>(file.size()), nullptr, 0);
        if (n > 0) { w.resize(static_cast<size_t>(n)); MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, file.data(), static_cast<int>(file.size()), w.data(), n); break; }
    }
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr)) hr = f->CreateDecoderFromFilename(w.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec);
    if (SUCCEEDED(hr)) hr = dec->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = f->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) hr = conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    UINT iw = 0, ih = 0;
    if (SUCCEEDED(hr)) hr = conv->GetSize(&iw, &ih);
    if (SUCCEEDED(hr) && iw && ih) {
        img.w = iw; img.h = ih;
        img.rgba.resize(static_cast<size_t>(iw) * ih * 4);
        hr = conv->CopyPixels(nullptr, iw * 4, static_cast<UINT>(img.rgba.size()), img.rgba.data());
        if (FAILED(hr)) img = Image{};
    }
    rel(conv); rel(frame); rel(dec); rel(f);
    if (SUCCEEDED(co)) CoUninitialize();
    return img;
}
// 2x2 box filter (premultiplied particles filter correctly; the straight decal masks are close enough at these sizes)
inline Image half(const Image& s) {
    Image d; d.w = std::max(1u, s.w / 2); d.h = std::max(1u, s.h / 2);
    d.rgba.resize(static_cast<size_t>(d.w) * d.h * 4);
    for (uint32_t y = 0; y < d.h; ++y)
        for (uint32_t x = 0; x < d.w; ++x)
            for (int c = 0; c < 4; ++c) {
                const auto at = [&](uint32_t xx, uint32_t yy) { return static_cast<uint32_t>(s.rgba[(static_cast<size_t>(std::min(yy, s.h - 1)) * s.w + std::min(xx, s.w - 1)) * 4 + c]); };
                d.rgba[(static_cast<size_t>(y) * d.w + x) * 4 + c] = static_cast<uint8_t>((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
            }
    return d;
}

// An RGBA8 atlas texture with its mips, uploaded on the first frame that records (the init context has no command list).
class Atlas {
public:
    static constexpr uint32_t kMips = 4;
    bool load(ID3D12Device* dev, const char* name, uint32_t size) {
        const std::string file = find_asset(name);
        if (file.empty()) return false;
        Image img = load_png(file);
        if (!img.w) return false;
        while (img.w > size) img = half(img);
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = img.w; td.Height = img.h; td.DepthOrArraySize = 1;
        td.MipLevels = static_cast<UINT16>(kMips); td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
        tex_ = committed(dev, td, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, "atlas texture");
        UINT64 total = 0;
        dev->GetCopyableFootprints(&td, 0, kMips, 0, fp_, nullptr, nullptr, &total);
        up_ = committed(dev, buffer_desc(total), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "atlas upload");
        uint8_t* p = nullptr;
        check(up_->Map(0, nullptr, reinterpret_cast<void**>(&p)), "Map atlas upload");
        Image m = std::move(img);
        for (uint32_t k = 0; k < kMips; ++k) {
            if (k) m = half(m);
            for (uint32_t y = 0; y < m.h; ++y) std::memcpy(p + fp_[k].Offset + static_cast<size_t>(y) * fp_[k].Footprint.RowPitch, m.rgba.data() + static_cast<size_t>(y) * m.w * 4, static_cast<size_t>(m.w) * 4);
        }
        up_->Unmap(0, nullptr);
        w_ = static_cast<uint32_t>(td.Width);
        bytes_ = total;
        return true;
    }
    // First record(): copy, make it readable and write its SRV into the layer's descriptor; later frames free the upload.
    void ready(ID3D12GraphicsCommandList* cmd, ID3D12Device* dev, D3D12_CPU_DESCRIPTOR_HANDLE srv) {
        if (!uploaded_) {
            for (uint32_t k = 0; k < kMips; ++k) {
                D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                dst.pResource = tex_; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = k;
                src.pResource = up_; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp_[k];
                cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            }
            transition(cmd, tex_, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.Texture2D.MipLevels = kMips;
            dev->CreateShaderResourceView(tex_, &sd, srv);
            uploaded_ = true;
            up_tick_ = GetTickCount64();
        } else if (up_ && ++frames_ > 4 && GetTickCount64() - up_tick_ > 2000) {   // split-screen calls this once per pane: also wait real time for the copy
            rel(up_);   // frames in flight are 2: the copy has long finished
        }
    }
    void release() { rel(tex_); rel(up_); }
    uint32_t width() const { return w_; }
    uint64_t bytes() const { return bytes_; }
private:
    ID3D12Resource* tex_ = nullptr;
    ID3D12Resource* up_ = nullptr;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp_[kMips] = {};
    bool uploaded_ = false;
    uint32_t frames_ = 0, w_ = 0;
    uint64_t up_tick_ = 0;
    uint64_t bytes_ = 0;
};

// Two timestamps per frame context around a layer's work.
class Timer {
public:
    void init(ID3D12Device* dev) {
        D3D12_QUERY_HEAP_DESC qh{}; qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 2 * kFrameContexts;
        if (FAILED(dev->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&q_)))) { q_ = nullptr; return; }
        for (auto& r : read_) r = committed(dev, buffer_desc(16), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "layer timestamps");
    }
    void stamp(ID3D12GraphicsCommandList* cmd, unsigned ctx, unsigned k) { if (q_) { cmd->EndQuery(q_, D3D12_QUERY_TYPE_TIMESTAMP, (ctx & (kFrameContexts - 1u)) * 2 + k); if (k) written_[ctx & (kFrameContexts - 1u)] = true; } }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) {
        if (q_ && written_[ctx & (kFrameContexts - 1u)]) { cmd->ResolveQueryData(q_, D3D12_QUERY_TYPE_TIMESTAMP, (ctx & (kFrameContexts - 1u)) * 2, 2, read_[ctx & (kFrameContexts - 1u)], 0); resolved_[ctx & (kFrameContexts - 1u)] = true; }
        written_[ctx & (kFrameContexts - 1u)] = false;
    }
    double read_ms(ID3D12CommandQueue* queue, unsigned ctx) {
        if (!q_ || !resolved_[ctx & (kFrameContexts - 1u)]) return 0.0;
        resolved_[ctx & (kFrameContexts - 1u)] = false;
        UINT64 freq = 0; uint64_t* t = nullptr; D3D12_RANGE rr{0, 16};
        if (FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(read_[ctx & (kFrameContexts - 1u)]->Map(0, &rr, reinterpret_cast<void**>(&t)))) return 0.0;
        const double ms = t[1] > t[0] ? double(t[1] - t[0]) * 1000.0 / double(freq) : 0.0;
        D3D12_RANGE none{0, 0};
        read_[ctx & (kFrameContexts - 1u)]->Unmap(0, &none);
        return ms;
    }
    void release() { rel(q_); for (auto& r : read_) rel(r); }
private:
    ID3D12QueryHeap* q_ = nullptr;
    ID3D12Resource* read_[kFrameContexts] = {};
    bool written_[kFrameContexts] = {}, resolved_[kFrameContexts] = {};
};

inline uint32_t pack_rgb(const float c[3]) {
    auto q = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return q(c[0]) | (q(c[1]) << 8) | (q(c[2]) << 16);
}
inline uint32_t hash32(uint64_t v) { v ^= v >> 33; v *= 0xff51afd7ed558ccdull; v ^= v >> 33; v *= 0xc4ceb9fe1a85ec53ull; v ^= v >> 33; return static_cast<uint32_t>(v); }
// Environment: GDL_SPFX_TEST_DT=s advances the effect clock s per rendered frame when the game clock stands still
// (offline captures and benches with gdl_scene_render GDL_SCENE_WARM / --bench).
inline float test_dt() {
    static const float v = [] { const char* e = std::getenv("GDL_SPFX_TEST_DT"); return e ? std::clamp(static_cast<float>(std::atof(e)), 0.0f, 0.05f) : 0.0f; }();
    return v;
}

} // namespace gdl::spfx::fxa
