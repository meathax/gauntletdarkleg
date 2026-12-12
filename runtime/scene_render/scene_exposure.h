#pragma once
// Auto exposure option (`auto_exposure`: off | on; GDL_SCENE_AUTO_EXPOSURE; docs/NEXTGEN_OPTIONS_exposure.md).
//
// The renderer has no scene-referred picture: the scene target is 8-bit and display-referred from the first draw (it is
// the arcade frame buffer, before the DAC table of the delivery), and so is everything the presenter gets. This stage
// therefore sits where the emissive bloom sits, after every 3D pass and before the 2D draws, and does its work on
// display-linear light it derives itself (scene_exposure_shaders.h):
//   * a histogram meter of the 3D window, weighted towards the centre of the playfield, with the adaptation in the same
//     compute dispatch (state in a small GPU buffer, so a single rendered frame is already adapted and nothing is read
//     back to steer the picture),
//   * exposure as a filmic curve that keeps black and white in place (a shoulder when the picture is lifted, a toe for
//     the darkest values; the identity at exposure 1 without the toe), and a bloom whose bright pass is cut in exposed linear light
//     (what exceeds display white glows; it uses the renderer's quarter-size bloom targets and is on only while the
//     existing bloom is),
//   * the result written back as scene codes, so upscalers, motion blur, the 2D layer, the picture controls and the
//     SDR / HDR10 / scRGB mapping of the presenter all work on it unchanged.
// With the option off none of this exists and the frame is the renderer's own, byte for byte.
// The class owns its GPU objects and records into the renderer's command list with its own root signature; it reads the
// renderer's colour copy and writes the renderer's bloom targets through descriptors of the renderer's heap.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "shader_disk_cache.h"
#include "scene_pso.h"
#include "frame_contexts.h"
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include "scene_exposure_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace gdl::scene_render {

// auto_exposure: "off|on|0|1"; unset / unknown = -1 (caller decides: off)
inline int auto_exposure_parse(const char* text) {
    if (!text || !*text) return -1;
    const std::string s(text);
    if (s == "off" || s == "0") return 0;
    if (s == "on" || s == "1") return 1;
    return -1;
}

// What the lighting of the level allows the exposure to do. HAND-OVER to the lighting mood (W1 `relight`,
// scene_relight.h): SceneRenderer::Impl::exposure_mood is this struct; set it per frame (or per level) before the
// bloom site of render() is reached. The defaults are the arcade look measured on the 63 gameplay snapshots
// (docs/NEXTGEN_OPTIONS_exposure.md has the table). Stops are log2 of the exposure factor on display-linear light.
struct ExposureMood {
    float ev_min = -0.35f;     // bright scenes are darkened at most this much
    float ev_max = 0.50f;      // dark scenes are lifted at most this much: a dark room stays dark
    float key = 0.17f;         // display-linear luminance the metered part of the picture is steered towards
    float strength = 0.50f;    // share of the distance to the key that is compensated (1 = every scene at the key)
    float toe = 0.25f;         // 0..0.9: how much the darkest values are deepened (0 = no toe)
    float bloom = 1.0f;        // scale of the glow of light above display white (the bloom option still decides on / off)
};

// The fixed part of the look. Development overrides: GDL_SCENE_EXPOSURE_<NAME> (see ExposureTuning::from_environment).
struct ExposureTuning {
    float percentile_low = 0.50f, percentile_high = 0.95f;   // metered population among the pixels that are not black
    float tau_up = 0.9f, tau_down = 0.6f;                    // seconds: towards a brighter exposure (into the dark) / a darker one
    float flash_step = 0.30f, flash_hold = 2.0f;             // a jump of the metered target beyond this many stops waits this long
    float toe_pivot = 0.012f, overflow = 0.5f;               // tone curve: toe pivot (display-linear light), spill of light above white
    float bloom = 0.55f, bloom_threshold = 1.0f, bloom_knee = 0.25f, bloom_white = 0.35f;
    float bloom_halo = 0.7f;                                 // [art-light2] share of the glow withheld over already bright light
    float dither = 0.75f, headroom = 1.5f, bias = 0.0f, corner = 0.20f;
    float fixed_ev = 1e9f;                                   // test: this exposure instead of the metered one (stops)

    static float number(const char* name, float fallback) {
        const char* v = std::getenv(name);
        return v && *v ? std::strtof(v, nullptr) : fallback;
    }
    void from_environment() {
        percentile_low = number("GDL_SCENE_EXPOSURE_P_LOW", percentile_low);
        percentile_high = number("GDL_SCENE_EXPOSURE_P_HIGH", percentile_high);
        tau_up = number("GDL_SCENE_EXPOSURE_TAU_UP", tau_up);
        tau_down = number("GDL_SCENE_EXPOSURE_TAU_DOWN", tau_down);
        flash_step = number("GDL_SCENE_EXPOSURE_FLASH_STEP", flash_step);
        flash_hold = number("GDL_SCENE_EXPOSURE_FLASH_HOLD", flash_hold);
        toe_pivot = number("GDL_SCENE_EXPOSURE_TOE_PIVOT", toe_pivot);
        overflow = number("GDL_SCENE_EXPOSURE_OVERFLOW", overflow);
        bloom = number("GDL_SCENE_EXPOSURE_BLOOM", bloom);
        bloom_threshold = number("GDL_SCENE_EXPOSURE_BLOOM_THRESHOLD", bloom_threshold);
        bloom_knee = number("GDL_SCENE_EXPOSURE_BLOOM_KNEE", bloom_knee);
        bloom_white = number("GDL_SCENE_EXPOSURE_BLOOM_WHITE", bloom_white);
        bloom_halo = number("GDL_SCENE_EXPOSURE_BLOOM_HALO", bloom_halo);
        dither = number("GDL_SCENE_EXPOSURE_DITHER", dither);
        headroom = number("GDL_SCENE_EXPOSURE_HEADROOM", headroom);
        bias = number("GDL_SCENE_EXPOSURE_BIAS", bias);
        corner = number("GDL_SCENE_EXPOSURE_CORNER", corner);
        fixed_ev = number("GDL_SCENE_EXPOSURE_FIXED", fixed_ev);
    }
};

struct ExposureConstants {      // HLSL ExposureCB
    float window[4] = {}, size[4] = {}, meter[4] = {}, range[4] = {}, adapt[4] = {}, curve[4] = {}, bloom[4] = {}, misc[4] = {};
    float cinema[4] = {};
};

// The tables of the shaders (xp_table) from the 33 x 3 knots of the delivery's DAC table (FrameCB::gam, 0..255; a scene
// code c shows as the straight line between the knots around c / 8, gamma1() of the scene shader). Per channel 256
// entries each: fwd scene code -> display-linear light, inv display value (0..255) -> scene code 0..1.
inline void exposure_tables(const float* knots, float* fwd, float* inv) {
    for (int ch = 0; ch < 3; ++ch) {
        const float* k = knots + ch * 33;
        for (int i = 0; i < 256; ++i) {
            const int seg = std::min(i / 8, 31);
            const double fr = i - seg * 8;
            const double d = (k[seg] * (8.0 - fr) + k[seg + 1] * fr) / 8.0 / 255.0;
            fwd[ch * 256 + i] = static_cast<float>(std::pow(std::max(d, 0.0), 2.2));
        }
        for (int i = 0; i < 256; ++i) {
            int lo = 0;                                  // last knot at or below the value (the table never falls)
            for (int step = 16; step > 0; step >>= 1) if (k[lo + step] <= static_cast<float>(i)) lo += step;
            const double a = k[lo], b = k[lo + 1];
            const double fr = b > a ? std::clamp((i - a) / (b - a), 0.0, 1.0) * 8.0 : 0.0;
            inv[ch * 256 + i] = static_cast<float>(std::clamp((lo * 8.0 + fr) / 255.0, 0.0, 1.0));
        }
    }
}

// What the meter left in its state buffer (ExposurePass::read_back).
struct ExposureReading {
    float ev = 0, goal = 0, held = 0, metered = 0, target = 0, lit = 0;
    uint32_t frames = 0;
    bool valid = false;
};

class ExposurePass {
public:
    static constexpr uint32_t kCbStride = 256;
    static constexpr uint32_t kTableBytes = 1536 * 4;        // xp_table: fwd[768], inv[768]
    static constexpr uint32_t kStateWords = 9;               // [art-light] + [8]: the unclamped goal of the effect guard
    static constexpr uint32_t kSlots = 5;                    // adaptation states: the whole picture, split-screen panes 0..3
    static constexpr DXGI_FORMAT kGlowFormat = DXGI_FORMAT_R11G11B10_FLOAT;   // the renderer's bloom targets

    ExposurePass(ID3D12Device* device, unsigned msaa, std::string cache_dir = {}) : dev_(device), msaa_(msaa), cache_(std::move(cache_dir)) {
        dev_->AddRef();
        try {
            build_root();
            create_pipelines();
            D3D12_RESOURCE_DESC d = buffer(kStateWords * 4 * kSlots);
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            state_ = create(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "exposure state");
            tables_ = create(buffer(kTableBytes), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "exposure tables");
            for (Ctx& c : ctx_) {
                c.cb = create(buffer(kCbStride + kTableBytes), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "exposure constants");
                void* p = nullptr;
                check(c.cb->Map(0, nullptr, &p), "Map");
                c.cb_p = static_cast<uint8_t*>(p);
                c.readback = create(buffer(kStateWords * 4), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "exposure readback");
            }
        } catch (...) {
            release();
            throw;
        }
    }
    ~ExposurePass() { release(); }
    ExposurePass(const ExposurePass&) = delete;
    ExposurePass& operator=(const ExposurePass&) = delete;

    // Which adaptation state the next meter / bind / finish use (0: the whole picture, 1 + k: split-screen pane k).
    void set_slot(unsigned s) { slot_ = s < kSlots ? s : 0; }
    // Meter and adapt (compute). colour_copy: descriptor of the single-sample copy of the 3D picture so far.
    // tables: the 1536 floats of exposure_tables() when they changed (or were never sent), else null. They live in a
    // buffer in video memory: per-pixel lookups in a table of the upload heap cost several times as much.
    void meter(ID3D12GraphicsCommandList* cmd, unsigned c, const ExposureConstants& k, D3D12_GPU_DESCRIPTOR_HANDLE colour_copy, const float* tables) {
        Ctx& x = ctx_[c];
        static_assert(sizeof(ExposureConstants) <= kCbStride);
        std::memcpy(x.cb_p, &k, sizeof k);
        x.used = true;
        const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        if (tables) {
            std::memcpy(x.cb_p + kCbStride, tables, kTableBytes);
            transition(cmd, tables_, tables_now_, D3D12_RESOURCE_STATE_COPY_DEST);
            cmd->CopyBufferRegion(tables_, 0, x.cb, kCbStride, kTableBytes);
        }
        transition(cmd, tables_, tables_now_, read);
        cmd->SetComputeRootSignature(root_);
        cmd->SetComputeRootConstantBufferView(0, x.cb->GetGPUVirtualAddress());
        cmd->SetComputeRootDescriptorTable(1, colour_copy);
        cmd->SetComputeRootShaderResourceView(6, tables_->GetGPUVirtualAddress());
        transition(cmd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmd->SetComputeRootUnorderedAccessView(4, state_->GetGPUVirtualAddress() + slot_ * kStateWords * 4);
        cmd->SetPipelineState(pso_meter_);
        cmd->Dispatch(1, 1, 1);
        transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    // The graphics passes below: the caller binds the target, viewport and scissor. bind() first, once.
    void bind(ID3D12GraphicsCommandList* cmd, unsigned c, D3D12_GPU_DESCRIPTOR_HANDLE colour_copy, D3D12_GPU_DESCRIPTOR_HANDLE glow) {
        cmd->SetGraphicsRootSignature(root_);
        cmd->SetGraphicsRootConstantBufferView(0, ctx_[c].cb->GetGPUVirtualAddress());
        cmd->SetGraphicsRootDescriptorTable(1, colour_copy);
        cmd->SetGraphicsRootDescriptorTable(2, glow);
        cmd->SetGraphicsRootShaderResourceView(3, state_->GetGPUVirtualAddress() + slot_ * kStateWords * 4);
        cmd->SetGraphicsRootShaderResourceView(6, tables_->GetGPUVirtualAddress());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    // Bright pass into a quarter-size glow target (exposed linear light above display white).
    void bright(ID3D12GraphicsCommandList* cmd) {
        mode(cmd, 0, 0.0f, 0.0f, 0.0f);
        cmd->SetPipelineState(pso_bright_);
        cmd->DrawInstanced(3, 1, 0, 0);
    }
    // One direction of the separable blur: reads `source` (a glow target), writes the bound one. step: tap spacing scale.
    void blur(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE source, bool vertical, float step) {
        cmd->SetGraphicsRootDescriptorTable(2, source);
        mode(cmd, 0, vertical ? 0.0f : 1.0f, vertical ? 1.0f : 0.0f, step);
        cmd->SetPipelineState(pso_blur_);
        cmd->DrawInstanced(3, 1, 0, 0);
    }
    // Exposure, glow and tone curve into the scene colour target (inside the scissor of the caller).
    void tone(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE glow, bool has_glow) {
        cmd->SetGraphicsRootDescriptorTable(2, glow);
        if (msaa_ == 1) {
            cmd->SetPipelineState(pso_tone_);
            cmd->DrawInstanced(3, 1, 0, 0);
            return;
        }
        cmd->SetPipelineState(pso_ratio_);
        cmd->DrawInstanced(3, 1, 0, 0);
        if (!has_glow) return;
        cmd->SetPipelineState(pso_add_);
        cmd->DrawInstanced(3, 1, 0, 0);
    }
    // After the last pass of the frame: the state goes to the context's readback buffer (when wanted) and the buffer rests.
    void finish(ID3D12GraphicsCommandList* cmd, unsigned c, bool copy) {
        if (copy) {
            transition(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE);
            cmd->CopyBufferRegion(ctx_[c].readback, 0, state_, slot_ * kStateWords * 4, kStateWords * 4);
            ctx_[c].copied = true;
        }
        transition(cmd, D3D12_RESOURCE_STATE_COMMON);
        transition(cmd, tables_, tables_now_, D3D12_RESOURCE_STATE_COMMON);
    }
    // The state a finished frame of this context left (finish(copy = true)). False when there is none.
    bool read_back(unsigned c, ExposureReading& r) {
        Ctx& x = ctx_[c];
        if (!x.copied) return false;
        void* p = nullptr;
        const D3D12_RANGE range{0, kStateWords * 4};
        if (FAILED(x.readback->Map(0, &range, &p))) return false;
        uint32_t w[kStateWords];
        std::memcpy(w, p, sizeof w);
        const D3D12_RANGE none{0, 0};
        x.readback->Unmap(0, &none);
        const auto f = [&](int i) { float v; std::memcpy(&v, &w[i], 4); return v; };
        r.ev = f(0); r.goal = f(1); r.held = f(2); r.metered = f(3); r.target = f(4); r.lit = f(6);
        r.frames = w[7];
        r.valid = w[5] == 0x31505845u;
        x.copied = false;
        return r.valid;
    }

private:
    struct Ctx {
        ID3D12Resource *cb = nullptr, *readback = nullptr;
        uint8_t* cb_p = nullptr;
        bool used = false, copied = false;
    };
    template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
    void release() {
        for (Ctx& c : ctx_) { rel(c.cb); rel(c.readback); }
        rel(state_); rel(tables_);
        rel(pso_meter_); rel(pso_bright_); rel(pso_blur_); rel(pso_tone_); rel(pso_ratio_); rel(pso_add_); rel(root_);
        rel(dev_);
    }
    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) {
            char text[160];
            std::snprintf(text, sizeof text, "exposure: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
            throw std::runtime_error(text);
        }
    }
    static D3D12_RESOURCE_DESC buffer(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return d;
    }
    ID3D12Resource* create(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        ID3D12Resource* r = nullptr;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), what);
        return r;
    }
    void transition(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES to) { transition(cmd, state_, state_now_, to); }
    static void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES& now, D3D12_RESOURCE_STATES to) {
        if (now == to) return;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = now; b.Transition.StateAfter = to;
        cmd->ResourceBarrier(1, &b);
        now = to;
    }
    void mode(ID3D12GraphicsCommandList* cmd, uint32_t m, float ax, float ay, float step) {
        uint32_t w[4] = {m, 0, 0, 0};
        std::memcpy(&w[1], &ax, 4); std::memcpy(&w[2], &ay, 4); std::memcpy(&w[3], &step, 4);
        cmd->SetGraphicsRoot32BitConstants(5, 4, w, 0);
    }

    void build_root() {
        // b0 constants, t0 colour copy (table), t1 glow (table), t2 state (root SRV), u0 state (root UAV), b1 blur constants,
        // t3 code / light tables (root SRV), s0 linear clamp
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        for (int k = 0; k < 2; ++k) { ranges[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[k].NumDescriptors = 1; ranges[k].BaseShaderRegister = k; }
        D3D12_ROOT_PARAMETER p[7]{};
        p[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[6].Descriptor.ShaderRegister = 3;
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        for (int k = 0; k < 2; ++k) {
            p[1 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[1 + k].DescriptorTable.NumDescriptorRanges = 1; p[1 + k].DescriptorTable.pDescriptorRanges = &ranges[k];
        }
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[3].Descriptor.ShaderRegister = 2;
        p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; p[4].Descriptor.ShaderRegister = 0;
        p[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[5].Constants.ShaderRegister = 1; p[5].Constants.Num32BitValues = 4;
        D3D12_STATIC_SAMPLER_DESC s{};
        s.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = 0; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 7; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &s;
        ID3DBlob *blob = nullptr, *error = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
            std::string m = std::string("exposure root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        const HRESULT hr = dev_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        blob->Release();
        check(hr, "root signature");
    }

    ID3DBlob* compile(const char* entry, const char* target, int variant = 0) {
        const std::string source(kExposureHlsl);
        std::string cache;
        if (!cache_.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (char ch : source) { h ^= static_cast<uint8_t>(ch); h *= 1099511628211ull; }
            char name[128];
            std::snprintf(name, sizeof name, "/exposure_%s_%d_%016llx.cso", entry, variant, static_cast<unsigned long long>(h));
            cache = cache_ + name;
            if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) &&
                    std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) {
                    std::fclose(f);
                    return blob;
                }
                if (blob) blob->Release();
                std::fclose(f);
            }
        }
        ID3DBlob *code = nullptr, *error = nullptr;
        const D3D_SHADER_MACRO macros[2] = {{"XP_MODE", variant == 2 ? "2" : variant == 1 ? "1" : "0"}, {nullptr, nullptr}};
        const HRESULT hr = D3DCompile(source.data(), source.size(), "scene_exposure", macros, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
        if (FAILED(hr)) {
            std::string message = std::string("exposure shader ") + entry + ": " +
                (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
            if (error) error->Release();
            throw std::runtime_error(message);
        }
        if (error) error->Release();
        if (!cache.empty()) gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }

    void create_pipelines() {
        ID3DBlob* vs = compile("VSExposure", "vs_5_0");
        ID3DBlob* bright = compile("PSExposureBright", "ps_5_0");
        ID3DBlob* blur = compile("PSExposureBlur", "ps_5_0");
        ID3DBlob* tone = compile("PSExposureTone", "ps_5_0", msaa_ == 1 ? 0 : 1);
        ID3DBlob* tone_add = msaa_ == 1 ? nullptr : compile("PSExposureTone", "ps_5_0", 2);
        ID3DBlob* cs = compile("CSExposureMeter", "cs_5_0");
        try {
            pso_bright_ = graphics(vs, bright, kGlowFormat, 1, 0, "bright pipeline");
            pso_blur_ = graphics(vs, blur, kGlowFormat, 1, 0, "blur pipeline");
            if (msaa_ == 1) pso_tone_ = graphics(vs, tone, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0, "tone pipeline");
            else {
                pso_ratio_ = graphics(vs, tone, DXGI_FORMAT_R8G8B8A8_UNORM, msaa_, 1, "tone ratio pipeline");
                pso_add_ = graphics(vs, tone_add, DXGI_FORMAT_R8G8B8A8_UNORM, msaa_, 2, "tone glow pipeline");
            }
            D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
            cd.pRootSignature = root_;
            cd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
            check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_meter_)), "meter pipeline");
        } catch (...) {
            vs->Release(); bright->Release(); blur->Release(); tone->Release(); cs->Release();
            if (tone_add) tone_add->Release();
            throw;
        }
        vs->Release(); bright->Release(); blur->Release(); tone->Release(); cs->Release();
        if (tone_add) tone_add->Release();
    }
    // blend: 0 write, 1 destination * source * 2, 2 additive
    ID3D12PipelineState* graphics(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT format, unsigned samples, int blend, const char* what) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_;
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        if (blend) {
            b.BlendEnable = TRUE;
            b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.SrcBlend = blend == 1 ? D3D12_BLEND_DEST_COLOR : D3D12_BLEND_ONE;
            b.DestBlend = blend == 1 ? D3D12_BLEND_SRC_COLOR : D3D12_BLEND_ONE;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        }
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = format;
        d.SampleDesc.Count = samples;
        ID3D12PipelineState* pso = nullptr;
        check(gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), what);
        return pso;
    }

    ID3D12Device* dev_ = nullptr;
    unsigned msaa_ = 1;
    std::string cache_;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState *pso_meter_ = nullptr, *pso_bright_ = nullptr, *pso_blur_ = nullptr, *pso_tone_ = nullptr, *pso_ratio_ = nullptr, *pso_add_ = nullptr;
    ID3D12Resource *state_ = nullptr, *tables_ = nullptr;
    uint32_t slot_ = 0;                                    // set_slot
    D3D12_RESOURCE_STATES state_now_ = D3D12_RESOURCE_STATE_COMMON, tables_now_ = D3D12_RESOURCE_STATE_COMMON;
    Ctx ctx_[kFrameContexts];
};

} // namespace gdl::scene_render
