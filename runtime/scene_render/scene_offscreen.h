#pragma once
// Off-screen output targets with read-back, and the PNG writer, shared by the offline tools
// (gdl_scene_render, gdl_scene_play). A caller of SceneRenderer like the presenter will be.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>

#include "scene_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace gdl::scene_render {

inline uint32_t crc32_update(uint32_t c, const uint8_t* p, size_t n) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) { uint32_t v = i; for (int k = 0; k < 8; ++k) v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1; table[i] = v; }
        init = true;
    }
    for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}

// PNG, 8-bit RGB or RGBA, stored (uncompressed) deflate blocks.
inline void write_png(const std::string& path, const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h, bool alpha = false) {
    const unsigned ch = alpha ? 4 : 3;
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(h) * (w * ch + 1));
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        for (uint32_t x = 0; x < w; ++x) { const uint8_t* p = &rgba[(static_cast<size_t>(y) * w + x) * 4]; raw.insert(raw.end(), p, p + ch); }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw.size();) {
        const size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n == raw.size() ? 1 : 0);
        z.push_back(n & 0xFF); z.push_back(n >> 8); z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
        z.insert(z.end(), raw.begin() + off, raw.begin() + off + n);
        for (size_t i = 0; i < n; ++i) { a += raw[off + i]; if (a >= 65521) a -= 65521; b += a; if (b >= 65521) b -= 65521; }
        off += n;
    }
    z.push_back(b >> 8); z.push_back(b & 0xFF); z.push_back(a >> 8); z.push_back(a & 0xFF);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); std::exit(1); }
    auto be32 = [](uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; };
    auto chunk = [&](const char* type, const uint8_t* data, size_t n) {
        uint8_t len[4], crc[4];
        be32(len, static_cast<uint32_t>(n));
        std::fwrite(len, 1, 4, f); std::fwrite(type, 1, 4, f);
        if (n) std::fwrite(data, 1, n, f);
        uint32_t c = crc32_update(0xFFFFFFFFu, reinterpret_cast<const uint8_t*>(type), 4);
        c = crc32_update(c, data, n) ^ 0xFFFFFFFFu;
        be32(crc, c);
        std::fwrite(crc, 1, 4, f);
    };
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::fwrite(sig, 1, 8, f);
    uint8_t ihdr[13];
    be32(ihdr, w); be32(ihdr + 4, h); ihdr[8] = 8; ihdr[9] = alpha ? 6 : 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    chunk("IHDR", ihdr, 13);
    chunk("IDAT", z.data(), z.size());
    chunk("IEND", nullptr, 0);
    std::fclose(f);
}

inline void write_raw(const std::string& path, const void* p, size_t n) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); std::exit(1); }
    std::fwrite(p, 1, n, f);
    std::fclose(f);
}

inline float half_to_float(uint16_t h) {
    const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v;
    if (e == 0) v = std::ldexp(static_cast<float>(m), -24);
    else if (e == 31) v = m ? NAN : INFINITY;
    else v = std::ldexp(static_cast<float>(m | 1024), static_cast<int>(e) - 25);
    return s ? -v : v;
}

inline void hr(HRESULT r, const char* what) { if (FAILED(r)) throw std::runtime_error(std::string("offscreen: ") + what); }

// The output targets of a caller of SceneRenderer, with read-back for the tool.
class Offscreen {
public:
    Offscreen(ID3D12Device* device, ID3D12CommandQueue* queue, uint32_t w, uint32_t h) : dev_(device), queue_(queue), w_(w), h_(h) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 4;
        hr(dev_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtv_)), "rtv heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; hd.NumDescriptors = 1;
        hr(dev_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&dsv_)), "dsv heap");
        const UINT inc = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        const DXGI_FORMAT formats[5] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R8_UNORM};
        for (int k = 0; k < 5; ++k) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
            d.Format = k == 3 ? DXGI_FORMAT_R32_TYPELESS : formats[k]; d.SampleDesc.Count = 1;   // depth typeless: readable by upscaler SDKs
            d.Flags = k == 3 ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE cv{}; cv.Format = formats[k];
            hr(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, k == 3 ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET,
                                             &cv, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&res_[k])), "target");
            UINT64 total = 0;
            dev_->GetCopyableFootprints(&d, 0, 1, 0, &fp_[k], nullptr, nullptr, &total);
            D3D12_HEAP_PROPERTIES rp{}; rp.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC bd{};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
            bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            hr(dev_->CreateCommittedResource(&rp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&rb_[k])), "readback");
            if (k != 3) {
                D3D12_CPU_DESCRIPTOR_HANDLE hnd = rtv_->GetCPUDescriptorHandleForHeapStart();
                hnd.ptr += static_cast<SIZE_T>(k == 4 ? 3 : k) * inc;
                dev_->CreateRenderTargetView(res_[k], nullptr, hnd);
                handle_[k] = hnd.ptr;
            } else {
                D3D12_DEPTH_STENCIL_VIEW_DESC dd{}; dd.Format = DXGI_FORMAT_D32_FLOAT; dd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
                dev_->CreateDepthStencilView(res_[k], &dd, dsv_->GetCPUDescriptorHandleForHeapStart());
                handle_[k] = dsv_->GetCPUDescriptorHandleForHeapStart().ptr;
            }
        }
        hr(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&alloc_)), "allocator");
        hr(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc_, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&cmd_)), "list");
        cmd_->Close();
        hr(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence_)), "fence");
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    ~Offscreen() {
        for (auto* r : res_) if (r) r->Release();
        for (auto* r : rb_) if (r) r->Release();
        if (cmd_) cmd_->Release();
        if (alloc_) alloc_->Release();
        if (fence_) fence_->Release();
        if (rtv_) rtv_->Release();
        if (dsv_) dsv_->Release();
        if (event_) CloseHandle(event_);
    }
    // 0 colour, 1 motion, 2 2D layer, 3 depth (R32_TYPELESS, D32_FLOAT view), 4 particle mask
    ID3D12Resource* resource(int k) const { return res_[k]; }
    OutputTargets targets(bool with_layer, bool with_mask = false) const {
        OutputTargets t;
        t.colour = handle_[0]; t.motion = handle_[1]; t.depth = handle_[3]; t.layer2d = with_layer ? handle_[2] : 0;
        t.particle_mask = with_mask ? handle_[4] : 0;
        return t;
    }
    // Copies all four targets to the CPU (after the renderer has finished).
    // mask: bit k set = copy target k (0 colour, 1 motion, 2 2D layer, 3 depth, 4 particle mask into *pmask, one byte per pixel);
    // the vectors of the others are left alone.
    void read(std::vector<uint8_t>& colour, std::vector<float>& motion, std::vector<float>& depth, std::vector<uint8_t>& layer, unsigned mask = 15,
              std::vector<uint8_t>* pmask = nullptr) {
        if (!pmask) mask &= 15u;
        hr(alloc_->Reset(), "reset");
        hr(cmd_->Reset(alloc_, nullptr), "reset");
        for (int k = 0; k < 5; ++k) {
            if (!(mask & (1u << k))) continue;
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = res_[k];
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = k == 3 ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmd_->ResourceBarrier(1, &b);
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = rb_[k]; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp_[k];
            src.pResource = res_[k]; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            cmd_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
            cmd_->ResourceBarrier(1, &b);
        }
        hr(cmd_->Close(), "close");
        ID3D12CommandList* lists[] = {cmd_};
        queue_->ExecuteCommandLists(1, lists);
        hr(queue_->Signal(fence_, ++value_), "signal");
        if (fence_->GetCompletedValue() < value_) {
            // a null event (CreateEventW failed) makes SetEventOnCompletion itself block until the fence is reached; a failed
            // call (device removed) would otherwise leave the wait below without anyone to signal it
            hr(fence_->SetEventOnCompletion(value_, event_), "fence wait");
            if (event_) WaitForSingleObject(event_, INFINITE);
        }
        const size_t n = static_cast<size_t>(w_) * h_;
        if (mask & 1) colour.resize(n * 4);
        if (mask & 4) layer.resize(n * 4);
        if (mask & 2) motion.resize(n * 2);
        if (mask & 8) depth.resize(n);
        if (mask & 16) pmask->resize(n);
        for (int k = 0; k < 5; ++k) {
            if (!(mask & (1u << k))) continue;
            uint8_t* p = nullptr;
            hr(rb_[k]->Map(0, nullptr, reinterpret_cast<void**>(&p)), "map");
            for (uint32_t y = 0; y < h_; ++y) {
                const uint8_t* row = p + fp_[k].Offset + static_cast<size_t>(y) * fp_[k].Footprint.RowPitch;
                if (k == 0) std::memcpy(&colour[static_cast<size_t>(y) * w_ * 4], row, static_cast<size_t>(w_) * 4);
                else if (k == 2) std::memcpy(&layer[static_cast<size_t>(y) * w_ * 4], row, static_cast<size_t>(w_) * 4);
                else if (k == 4) std::memcpy(&(*pmask)[static_cast<size_t>(y) * w_], row, w_);
                else if (k == 3) std::memcpy(&depth[static_cast<size_t>(y) * w_], row, static_cast<size_t>(w_) * 4);
                else {
                    const uint16_t* hrow = reinterpret_cast<const uint16_t*>(row);
                    for (uint32_t x = 0; x < w_ * 2; ++x) motion[static_cast<size_t>(y) * w_ * 2 + x] = half_to_float(hrow[x]);
                }
            }
            D3D12_RANGE none{0, 0};
            rb_[k]->Unmap(0, &none);
        }
    }
private:
    ID3D12Device* dev_;
    ID3D12CommandQueue* queue_;
    uint32_t w_, h_;
    ID3D12DescriptorHeap *rtv_ = nullptr, *dsv_ = nullptr;
    ID3D12Resource* res_[5] = {};       // colour, motion, 2D layer, depth, particle mask
    ID3D12Resource* rb_[5] = {};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp_[5]{};
    size_t handle_[5] = {};
    ID3D12CommandAllocator* alloc_ = nullptr;
    ID3D12GraphicsCommandList* cmd_ = nullptr;
    ID3D12Fence* fence_ = nullptr;
    HANDLE event_ = nullptr;
    uint64_t value_ = 0;
};

// DAC gamma table as the renderer applies it (33 entries, linear between).
inline void apply_gamma(std::vector<uint8_t>& rgba, const float gamma[3]) {
    uint8_t lut[3][256];
    for (int ch = 0; ch < 3; ++ch) {
        float ent[33];
        for (int k = 0; k < 33; ++k) ent[k] = std::min(255.0f, std::floor(std::pow(std::min(k * 8, 255) / 255.0f, 1.0f / gamma[ch]) * 255.0f + 0.5f));
        ent[32] = 255.0f;
        for (int v = 0; v < 256; ++v) { const int i = std::min(v / 8, 31); const float fr = static_cast<float>(v - i * 8); lut[ch][v] = static_cast<uint8_t>((ent[i] * (8 - fr) + ent[i + 1] * fr) / 8.0f + 0.5f); }
    }
    for (size_t i = 0; i < rgba.size(); i += 4) for (int ch = 0; ch < 3; ++ch) rgba[i + ch] = lut[ch][rgba[i + ch]];
}

// 8-bit single-channel picture as a grey RGB PNG.
inline void write_png_grey(const std::string& path, const std::vector<uint8_t>& grey, uint32_t w, uint32_t h) {
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 255);
    for (size_t i = 0; i < static_cast<size_t>(w) * h && i < grey.size(); ++i) rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = grey[i];
    write_png(path, rgba, w, h);
}

// The .json of an exported frame set (PREFIX.json next to PREFIX.png, _3d.png, _2d.png, _depth.f32, _motion.f32,
// _mask.png): sizes, conventions as text, jitter and the matrices of FrameInfo. reset: the frame starts a new history.
inline void write_frame_json(const std::string& prefix, uint32_t W, uint32_t H, const FrameInfo& info, bool gamma_applied, const char* label,
                             bool reset = false) {
    FILE* j = std::fopen((prefix + ".json").c_str(), "wb");
    if (!j) { std::fprintf(stderr, "cannot write %s.json\n", prefix.c_str()); std::exit(1); }
    std::fprintf(j, "{\"width\":%u,\"height\":%u,\"colour\":\"%s.png (RGB8, DAC gamma %s)\",\n"
                    "\"depth\":\"_depth.f32: float32 little-endian, row-major from the top row; reverse-Z, depth = near / view z, 0 = nothing drawn\",\n"
                    "\"motion\":\"_motion.f32: 2 x float32 per pixel (x, y); previous minus current position in pixels, x right, y down; particles write none\",\n"
                    "\"mask\":\"_mask.png: particle coverage 0..255 (alpha of blended particles, darkening of multiply smoke)\",\n"
                    "\"near\":%.9g,\"game_width\":%.9g,\"jitter_pixels\":[%.9g,%.9g],\"jitter_index\":%u,\"reset_history\":%s,\n"
                    "\"jitter\":\"the picture is shifted by (+x, +y) pixels (x right, y down): ndc += (2x/width, -2y/height); motion vectors exclude jitter\",\n"
                    "\"label\":\"%s\",\n",
                 W, H, prefix.substr(prefix.find_last_of("/\\") + 1).c_str(), gamma_applied ? "applied" : "not applied",
                 info.near_z, info.game_width, info.jitter_x, info.jitter_y, info.jitter_index, reset ? "true" : "false", label);
    auto arr = [&](const char* name, const float* p, int n) {
        std::fprintf(j, "\"%s\":[", name);
        for (int k = 0; k < n; ++k) std::fprintf(j, "%s%.9g", k ? "," : "", p[k]);
        std::fprintf(j, "],\n");
    };
    std::fprintf(j, "\"jitter_phases\":%u,\"window_ltrb\":[%u,%u,%u,%u],\n", info.jitter_phases, info.window[0], info.window[1], info.window[2], info.window[3]);
    arr("view", info.view, 12); arr("prev_view", info.prev_view, 12);
    arr("projection", info.projection, 16); arr("prev_projection", info.prev_projection, 16);
    arr("camera_position", info.camera_position, 3); arr("prev_camera_position", info.prev_camera_position, 3);
    std::fprintf(j, "\"tan_half_fov\":[%.9g,%.9g],\n"
                    "\"matrices\":\"view: world to view, 3x4 row-major, view space x right, y up, z forward; projection: 4x4 row-major for column vectors, "
                    "unjittered, clip.w = view z, depth = near / view z; window_ltrb: the 3D window in pixels, outside it is the HUD strip\"}\n",
                 info.tan_half_fov_x, info.tan_half_fov_y);
    std::fclose(j);
}

} // namespace gdl::scene_render
