#pragma once
// Direct3D 12 side of the GPU effects (docs/scene_render.md, "GPU effects"):
//   * a pooled, compute-simulated smoke / fire / ember / spell-wisp particle system (CSSim), drawn as camera-facing
//     instanced quads that are lit by the scene lights and softened against scene depth (VSParticle / PSParticle);
//   * projected decals: one oriented box per decal, the surface it lands on is found from the scene depth, the
//     result is multiplied into the colour with an optional additive glow / wet highlight (VSDecal / PSDecal,
//     dual-source blending).
// The class owns only its own resources; it records into the renderer's command list and reads the scene depth
// (and, with ray-traced lighting, the G-buffer) through descriptors of the renderer's heap. Nothing in here is
// created when both effects are off.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "shader_disk_cache.h"
#include "scene_pso.h"
#include "frame_contexts.h"
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include "gpu_fx_shaders.h"
#include "scene_fx_core.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace gdl::scene_render {

struct FxGroup {                  // HLSL Group, 96 bytes
    float pos_radius[4] = {};
    float vel_spread[4] = {};
    float col_heat[4] = {};
    float size_life[4] = {};      // size, life, rise, drag
    float extra[4] = {};          // opacity, pre-warm, weather layer half-height, weather kind
    uint32_t kcfs[4] = {};        // kind, count, first, seed
};
static_assert(sizeof(FxGroup) == 96);

struct FxDecalGpu {               // HLSL Decal, 112 bytes
    float c[4] = {}, ax[4] = {}, ay[4] = {}, az[4] = {}, col[4] = {}, prm[4] = {}, ext[4] = {};
};
static_assert(sizeof(FxDecalGpu) == 112);

struct FxConstants {              // HLSL FxCB, 800 bytes
    float vrow[3][4] = {};
    float vproj[4] = {}, scr[4] = {}, tgt[4] = {}, tm[4] = {}, simp[4] = {}, misc[4] = {}, upv[4] = {};
    uint32_t cnt[4] = {};
    float amb[4] = {};
    float lights[32][4] = {};
    float storm[4] = {};          // weather kind, gust, lightning, intensity
    float cloud[4][4] = {};       // clouds of explosions: view position, half size (0 = none)
    float part[4] = {};           // 0 = the whole pool, 1 = what stands behind a cloud, 2 = the rest; -, -, -
};
static_assert(sizeof(FxConstants) == 800);

enum FxKind : uint32_t { kFxSmoke = 0, kFxFlame = 1, kFxEmber = 2, kFxWisp = 3, kFxMote = 4, kFxAsh = 5, kFxRain = 6, kFxShock = 8, kFxFlash = 9,
                         kFxDarkSmoke = 10, kFxDarkStreak = 11, kFxGhostWisp = 12, kFxBloodMist = 13, kFxTeleportMist = 14, kFxTeleportArc = 15 };
// Texture-name classes of effect surfaces (low 4 bits; bit 4: acid/cold variant; bit 5: big explosion / chimney plume).
enum FxClass : uint8_t { kFxNone = 0, kFxTorch = 1, kFxLava = 2, kFxSmokeSrc = 3, kFxExplosion = 4, kFxMagic = 5, kFxBlood = 6,
                         kFxSplash = 7, kFxFireball = 8, kFxHazard = 9, kFxFireHit = 10, kFxFuse = 11, kFxHeldMagic = 12 };

struct FxViews {                  // descriptors of the renderer's shader-visible heap
    D3D12_GPU_DESCRIPTOR_HANDLE depth{}, gbuffer{}, material{};
    D3D12_GPU_VIRTUAL_ADDRESS frame_cb = 0;
};

class GpuFx {
public:
    static constexpr uint32_t kMaxGroups = 1024, kMaxDecals = 256;
    static constexpr uint32_t kCbStride = 1024;      // blocks: the pool (or its part behind a cloud), decals, the rest of the pool
    static_assert(sizeof(FxConstants) <= kCbStride);

    GpuFx(ID3D12Device* device, unsigned msaa, unsigned pool_size, bool want_particles, bool want_decals, std::string cache_dir = {})
        : dev_(device), msaa_(msaa), pool_(pool_size), particles_(want_particles), decals_(want_decals), cache_(std::move(cache_dir)) {
        dev_->AddRef();
        try {
            build_root_signatures();
            compile_and_create();
            if (particles_) {
                D3D12_RESOURCE_DESC d = buffer_desc(static_cast<uint64_t>(pool_) * 64u);
                d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                pool_res_ = create(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "fx pool");
            }
            for (Ctx& c : ctx_) {
                c.cb_p = map(c.cb, kCbStride * 3u, "fx constants");
                if (particles_) c.groups_p = map(c.groups, sizeof(FxGroup) * kMaxGroups, "fx groups");
                if (decals_) c.decals_p = map(c.decals, sizeof(FxDecalGpu) * kMaxDecals, "fx decals");
                c.query_read = create(buffer_desc(64), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "fx timestamps");
            }
            D3D12_QUERY_HEAP_DESC qh{};
            qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 4;
            if (FAILED(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&query_)))) query_ = nullptr;
        } catch (...) {
            release_all();   // a constructor that throws never runs the destructor: the caller catches and carries on
            throw;
        }
    }
    ~GpuFx() { release_all(); }
    GpuFx(const GpuFx&) = delete;
    GpuFx& operator=(const GpuFx&) = delete;

    uint32_t pool_size() const { return pool_; }
    bool has_particles() const { return particles_; }
    bool has_decals() const { return decals_; }

    // Compute: emit the frame's groups and advance the pool by cb.tm[3] seconds (dt = 0: no step).
    void simulate(ID3D12GraphicsCommandList* cmd, unsigned ctx, FxConstants cb, const std::vector<FxGroup>& groups,
                  uint32_t new_total, uint32_t head, bool reset) {
        if (!particles_) return;
        Ctx& c = ctx_[ctx];
        const size_t ng = std::min<size_t>(groups.size(), kMaxGroups);      // the upload buffer holds kMaxGroups (callers already stop there)
        cb.cnt[0] = pool_; cb.cnt[1] = static_cast<uint32_t>(ng); cb.cnt[2] = new_total; cb.cnt[3] = head;
        c.split = cb.cloud[0][3] > 0.0f;
        cb.part[0] = c.split ? 1.0f : 0.0f;
        std::memcpy(c.cb_p, &cb, sizeof cb);
        if (c.split) { cb.part[0] = 2.0f; std::memcpy(c.cb_p + 2u * kCbStride, &cb, sizeof cb); }
        if (ng) std::memcpy(c.groups_p, groups.data(), ng * sizeof(FxGroup));
        const bool step = reset || cb.tm[3] > 0.0f || new_total > 0;
        if (!step) return;
        barrier(cmd, pool_res_, pool_state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmd->SetComputeRootSignature(cs_root_);
        cmd->SetComputeRootConstantBufferView(0, c.cb->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(1, c.groups->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(2, pool_res_->GetGPUVirtualAddress());
        cmd->SetPipelineState(reset ? pso_clear_ : pso_sim_);
        cmd->Dispatch((pool_ + 63u) / 64u, 1, 1);
        if (reset && (cb.tm[3] > 0.0f || new_total > 0)) {
            D3D12_RESOURCE_BARRIER u{};
            u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = pool_res_;
            cmd->ResourceBarrier(1, &u);
            cmd->SetPipelineState(pso_sim_);
            cmd->Dispatch((pool_ + 63u) / 64u, 1, 1);
        }
        barrier(cmd, pool_res_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        pool_state_ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }

    // Graphics: the render target (colour, no depth) is bound by the caller; scene depth is in a readable state.
    // When the constants of simulate() name clouds of explosions, the first call draws what stands behind them and the second
    // (`front`, after the clouds) the rest; without clouds the first call draws all and the second nothing.
    void draw_particles(ID3D12GraphicsCommandList* cmd, unsigned ctx, const FxViews& v, bool front = false) {
        Ctx& c = ctx_[ctx];
        if (!particles_ || (front && !c.split)) return;
        bind_graphics(cmd, c, v, front ? 2u * kCbStride : 0u);
        cmd->SetPipelineState(pso_particle_);
        cmd->SetGraphicsRootShaderResourceView(2, pool_res_->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(3, c.decals ? c.decals->GetGPUVirtualAddress() : pool_res_->GetGPUVirtualAddress());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(6, pool_, 0, 0);
    }

    // The same quads into the R8 reactive mask of an upscaler (render target bound by the caller, single sample).
    void draw_particle_mask(ID3D12GraphicsCommandList* cmd, unsigned ctx, const FxViews& v) {
        if (!particles_ || !pso_mask_) return;
        Ctx& c = ctx_[ctx];
        for (uint32_t k = 0; k < (c.split ? 2u : 1u); ++k) {
            bind_graphics(cmd, c, v, k * 2u * kCbStride);
            cmd->SetPipelineState(pso_mask_);
            cmd->SetGraphicsRootShaderResourceView(2, pool_res_->GetGPUVirtualAddress());
            cmd->SetGraphicsRootShaderResourceView(3, pool_res_->GetGPUVirtualAddress());
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->DrawInstanced(6, pool_, 0, 0);
        }
    }

    // `first`: how many decals earlier calls of this picture have already put into the buffer.
    void draw_decals(ID3D12GraphicsCommandList* cmd, unsigned ctx, FxConstants cb, const std::vector<FxDecalGpu>& list, const FxViews& v, uint32_t first = 0) {
        if (!decals_ || list.empty() || first >= kMaxDecals) return;
        Ctx& c = ctx_[ctx];
        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(list.size(), kMaxDecals - first));
        if (list.size() > n && !warned_decals_) {     // the caller limits the list to 128, so this should never happen
            warned_decals_ = true;
            std::fprintf(stderr, "gpu fx: decal list of %zu exceeds the upload buffer (%u); the farthest are not drawn\n", list.size(), kMaxDecals);
        }
        std::memcpy(c.decals_p + first * sizeof(FxDecalGpu), list.data(), n * sizeof(FxDecalGpu));
        std::memcpy(c.cb_p + kCbStride, &cb, sizeof cb);
        bind_graphics(cmd, c, v, kCbStride);
        cmd->SetPipelineState(pso_decal_);
        cmd->SetGraphicsRootShaderResourceView(2, c.decals->GetGPUVirtualAddress() + first * sizeof(FxDecalGpu));
        cmd->SetGraphicsRootShaderResourceView(3, c.decals->GetGPUVirtualAddress() + first * sizeof(FxDecalGpu));
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(36, n, 0, 0);
    }

    // Timestamps: slot 0/1 around the simulation + particle draw, 2/3 around the decals.
    void stamp(ID3D12GraphicsCommandList* cmd, unsigned slot) {
        if (query_) cmd->EndQuery(query_, D3D12_QUERY_TYPE_TIMESTAMP, slot);
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) {
        if (query_) cmd->ResolveQueryData(query_, D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, ctx_[ctx].query_read, 0);
    }
    // After the frame of `ctx` has finished: particle and decal GPU time in ms (0 when a stage did not run).
    void read(ID3D12CommandQueue* queue, unsigned ctx, double& particles_ms, double& decals_ms) {
        particles_ms = decals_ms = 0.0;
        UINT64 freq = 0;
        uint64_t* t = nullptr;
        D3D12_RANGE rr{0, 32};
        if (!query_ || FAILED(queue->GetTimestampFrequency(&freq)) || !freq ||
            FAILED(ctx_[ctx].query_read->Map(0, &rr, reinterpret_cast<void**>(&t)))) return;
        if (t[1] > t[0]) particles_ms = double(t[1] - t[0]) * 1000.0 / double(freq);
        if (t[3] > t[2]) decals_ms = double(t[3] - t[2]) * 1000.0 / double(freq);
        D3D12_RANGE none{0, 0};
        ctx_[ctx].query_read->Unmap(0, &none);
        // slots that were not written keep stale values; the caller clears them with clear_stamps
    }
    // Shader compilation (tests and the renderer). With a cache folder the bytecode is kept as fx_<entry>_<samples>_<hash>.cso,
    // keyed by the source text like the renderer's own shader cache. `more`: text behind kFxShader (explosion_shaders.h).
    static ID3DBlob* compile(const char* entry, const char* target, unsigned samples, const std::string& cache_dir = {}, const char* more = "") {
        char count[8];
        std::snprintf(count, sizeof count, "%u", samples);
        std::string cache;
        if (!cache_dir.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (const char* p = kFxShader; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            for (const char* p = more; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char name[128];
            std::snprintf(name, sizeof name, "/fx_%s_%u_%016llx.cso", entry, samples, static_cast<unsigned long long>(h));
            cache = cache_dir + name;
            if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) &&
                    std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n) &&
                    gdl::shader_cache_valid_dxbc(blob->GetBufferPointer(), static_cast<size_t>(n))) {      // (a damaged file is compiled again)
                    std::fclose(f);
                    return blob;
                }
                if (blob) blob->Release();
                std::fclose(f);
            }
        }
        D3D_SHADER_MACRO macros[] = {{"FX_SAMPLES", count}, {nullptr, nullptr}};
        ID3DBlob *code = nullptr, *error = nullptr;
        const std::string source = std::string(kFxShader) + more;
        const HRESULT hr = D3DCompile(source.data(), source.size(), "gpu_fx", macros, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
        if (FAILED(hr)) {
            std::string message = std::string("fx shader ") + entry + ": " +
                (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
            if (error) error->Release();
            throw std::runtime_error(message);
        }
        if (error) error->Release();
        if (!cache.empty())
            gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }

private:
    struct Ctx {
        ID3D12Resource *cb = nullptr, *groups = nullptr, *decals = nullptr, *query_read = nullptr;
        uint8_t *cb_p = nullptr, *groups_p = nullptr, *decals_p = nullptr;
        bool split = false;           // this picture draws the pool in two parts
    };
    template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
    void release_all() {
        for (Ctx& c : ctx_) { rel(c.cb); rel(c.groups); rel(c.decals); rel(c.query_read); }
        rel(pool_res_); rel(query_);
        rel(gfx_root_); rel(cs_root_); rel(pso_sim_); rel(pso_clear_); rel(pso_particle_); rel(pso_decal_); rel(pso_mask_);
        rel(dev_);
    }
    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) {
            char text[160];
            std::snprintf(text, sizeof text, "gpu fx: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
            throw std::runtime_error(text);
        }
    }
    static D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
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
    uint8_t* map(ID3D12Resource*& r, uint64_t size, const char* what) {
        r = create(buffer_desc(size), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, what);
        void* p = nullptr;
        check(r->Map(0, nullptr, &p), "Map");
        std::memset(p, 0, static_cast<size_t>(size));
        return static_cast<uint8_t*>(p);
    }
    static void barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
        cmd->ResourceBarrier(1, &b);
    }
    void bind_graphics(ID3D12GraphicsCommandList* cmd, Ctx& c, const FxViews& v, uint32_t cb_offset) {
        cmd->SetGraphicsRootSignature(gfx_root_);
        cmd->SetGraphicsRootConstantBufferView(0, c.cb->GetGPUVirtualAddress() + cb_offset);
        cmd->SetGraphicsRootConstantBufferView(1, v.frame_cb);
        cmd->SetGraphicsRootDescriptorTable(4, v.depth);
        cmd->SetGraphicsRootDescriptorTable(5, v.gbuffer);
        cmd->SetGraphicsRootDescriptorTable(6, v.material);
    }

    void build_root_signatures() {
        // graphics: b0 effect constants, b1 the renderer's frame constants, t0 / t1 root SRVs (particle pool, decals),
        // tables t2 depth, t3 G-buffer, t4 material
        D3D12_DESCRIPTOR_RANGE ranges[3]{};
        for (int k = 0; k < 3; ++k) { ranges[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[k].NumDescriptors = 1; ranges[k].BaseShaderRegister = 2 + k; }
        D3D12_ROOT_PARAMETER p[7]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[1].Descriptor.ShaderRegister = 1;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[2].Descriptor.ShaderRegister = 0;
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[3].Descriptor.ShaderRegister = 1;
        for (int k = 0; k < 3; ++k) {
            p[4 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[4 + k].DescriptorTable.NumDescriptorRanges = 1; p[4 + k].DescriptorTable.pDescriptorRanges = &ranges[k];
            p[4 + k].ShaderVisibility = k == 0 ? D3D12_SHADER_VISIBILITY_ALL : D3D12_SHADER_VISIBILITY_PIXEL;   // the depth is also read by the particle vertex shader (smoke key-light occlusion)
        }
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 7; rd.pParameters = p;
        gfx_root_ = serialize(rd, "fx graphics root signature");
        // compute: b0, t5 groups, u0 pool
        D3D12_ROOT_PARAMETER c[3]{};
        c[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; c[0].Descriptor.ShaderRegister = 0;
        c[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; c[1].Descriptor.ShaderRegister = 5;
        c[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; c[2].Descriptor.ShaderRegister = 0;
        D3D12_ROOT_SIGNATURE_DESC cd{};
        cd.NumParameters = 3; cd.pParameters = c;
        cs_root_ = serialize(cd, "fx compute root signature");
    }
    ID3D12RootSignature* serialize(const D3D12_ROOT_SIGNATURE_DESC& rd, const char* what) {
        ID3DBlob *blob = nullptr, *error = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
            std::string m = std::string(what) + ": " + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        ID3D12RootSignature* root = nullptr;
        const HRESULT hr = dev_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root));
        blob->Release();
        check(hr, what);
        return root;
    }
    void compile_and_create() {
        // the blobs are released on every path, a throw of a later compile or pipeline included
        struct Blob {
            ID3DBlob* b = nullptr;
            explicit Blob(ID3DBlob* blob) : b(blob) {}
            ~Blob() { if (b) b->Release(); }
            Blob(const Blob&) = delete;
            Blob& operator=(const Blob&) = delete;
        };
        if (particles_) {
            {
                Blob cs(compile("CSSim", "cs_5_0", msaa_, cache_));
                Blob clear(compile("CSClear", "cs_5_0", msaa_, cache_));
                D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
                cd.pRootSignature = cs_root_;
                cd.CS = {cs.b->GetBufferPointer(), cs.b->GetBufferSize()};
                check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_sim_)), "fx sim pipeline");
                cd.CS = {clear.b->GetBufferPointer(), clear.b->GetBufferSize()};
                check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_clear_)), "fx clear pipeline");
            }
            Blob vs(compile("VSParticle", "vs_5_0", msaa_, cache_));
            {
                Blob ps(compile("PSParticle", "ps_5_0", msaa_, cache_));
                pso_particle_ = graphics(vs.b, ps.b, false);
            }
            Blob mask(compile("PSParticleMask", "ps_5_0", msaa_, cache_));
            pso_mask_ = graphics(vs.b, mask.b, false, true);
        }
        if (decals_) {
            Blob vs(compile("VSDecal", "vs_5_0", msaa_, cache_));
            Blob ps(compile("PSDecal", "ps_5_0", msaa_, cache_));
            pso_decal_ = graphics(vs.b, ps.b, true);
        }
    }
    ID3D12PipelineState* graphics(ID3DBlob* vs, ID3DBlob* ps, bool decal, bool mask = false) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = gfx_root_;
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (mask) {
            // reactive mask: the largest coverage of any quad, into the single-sample R8 target of the caller
            b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_MAX;
            b.SrcBlend = b.DestBlend = b.SrcBlendAlpha = b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else if (decal) {
            // result = glow + destination * multiplier (SV_Target1); alpha untouched
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_SRC1_COLOR;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else {
            // premultiplied "over": flame and ember pixels carry little or no alpha and so add light
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        }
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = decal ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_NONE;   // decals: back faces only
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = mask ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = mask ? 1u : msaa_;
        ID3D12PipelineState* pso = nullptr;
        check(gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), mask ? "fx mask pipeline" : decal ? "fx decal pipeline" : "fx particle pipeline");
        return pso;
    }

    ID3D12Device* dev_ = nullptr;
    unsigned msaa_ = 1;
    uint32_t pool_ = 0;
    bool particles_ = false, decals_ = false, warned_decals_ = false;
    std::string cache_;
    ID3D12RootSignature *gfx_root_ = nullptr, *cs_root_ = nullptr;
    ID3D12PipelineState *pso_sim_ = nullptr, *pso_clear_ = nullptr, *pso_particle_ = nullptr, *pso_decal_ = nullptr, *pso_mask_ = nullptr;
    ID3D12Resource* pool_res_ = nullptr;
    D3D12_RESOURCE_STATES pool_state_ = D3D12_RESOURCE_STATE_COMMON;   // a buffer in COMMON is readable by the first draw without a barrier
    ID3D12QueryHeap* query_ = nullptr;
    Ctx ctx_[kFrameContexts];
};

// Per-renderer state of the effects (one member of SceneRenderer::Impl).
struct FxRuntime {
    std::unique_ptr<GpuFx> gpu;
    DecalPool decals{64};
    FxSpawnBook book;
    FootprintTracker feet;
    std::vector<FxGroup> groups;
    std::vector<FxDecalGpu> decal_gpu;
    std::unordered_set<uint64_t> converted_marks;
    std::unordered_map<uint32_t, std::vector<uint8_t>> kinds;     // texture model -> emitting class per texture index
    uint64_t epoch = 0;
    uint32_t frame = 0, head = 0, spawned = 0, decals_drawn = 0, light_count = 0;
    uint32_t soot_frame = 0, soot_count = 0;      // the view whose soot is already down (fx_soot), and how many marks that were
    uint32_t last_weather = 0;    // pre-warm on entering weather even when the particle clock is continuous
    float last_time = -1.0e9f, dt = 0.0f, now = 0.0f, live_until = -1.0e9f;
    // Split screen: `dt` moves the particles once per picture (0 in the later panes); `spawn_dt` is the picture's step in
    // every pane, so a source only a later pane shows still emits (FxSpawnBook keeps one emission per picture).
    float spawn_dt = 0.0f;
    bool prime_picture = false;                          // this picture restarted the pool: weather fills in every pane
    uint32_t prime_weather = 0;                          // weather kind of the picture before
    float pane_focus[4][2] = {};                         // weather / living air: focus of the panes that emitted in this picture
    unsigned pane_focus_count = 0;
    float pane_distance = 0.0f;                          // this pane's focus to the nearest of them (diagnostic)
    uint32_t pictures = 0;                               // whole pictures; `frame` counts the panes
    bool reset_pool = true, debug = false, debug_names = false, test_decals = false;
    float test_dt = 0.0f;                                // GDL_SCENE_FX_TEST_DT=s: the effect clock advances s per rendered frame (offline warm-up with gdl_scene_render --warm)
    unsigned test_reps = 1;                              // GDL_SCENE_FX_TEST=N repeats the synthetic decal set N times (decal stress)
    float boost = 1.0f;                                  // GDL_SCENE_FX_BOOST: spawn rate multiplier (stress tests of the pool and the overdraw bound)
    std::unordered_set<uint32_t> named;                  // debug: texture ids already listed
    std::unordered_set<uint64_t> replaced;               // (node << 8 | batch) of flat torch flames the GPU flames stand in for
    std::unordered_map<uint64_t, std::pair<float, uint32_t>> torch_age;   // replace key -> (effect time first emitting, frame last seen): the flat flame is dropped only once the GPU flame has grown
    uint32_t ran[kFrameContexts] = {};                            // per frame context: bit 0 particles or explosions, bit 1 decals, bit 2 the pool drawn
    float lights[32][4] = {};

    // A level flush can reuse both the capture epoch and the simulation time.
    // Defer the GPU clear to simulate(), where the command list is open.
    void invalidate_history() {
        last_time = -1.0e9f;
        // Emission seeds and the offline clock are local to the level.
        frame = pictures = soot_frame = soot_count = last_weather = 0;
    }

    void begin_time(float time, uint64_t level_epoch) {
        const float delta = time - last_time;
        reset_pool = last_time <= -1.0e8f || level_epoch != epoch || delta < -1.0f || delta > 2.0f;
        dt = reset_pool ? 0.0f : std::clamp(delta, 0.0f, 0.05f);
        epoch = level_epoch;
        now = last_time = time;
        if (reset_pool) {
            head = 0;
            live_until = time;
            decals.clear();
            converted_marks.clear();
            feet.clear();
            book.clear();
            torch_age.clear();
        }
    }
};

} // namespace gdl::scene_render

#include "explosion_fx.h"      // the filmed explosions: they use the classes above
