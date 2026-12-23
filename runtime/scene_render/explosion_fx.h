#pragma once
// Direct3D 12 side of the explosions (docs/scene_render.md, "Explosions"): the films of simulated fire and smoke as texture arrays,
// and the draws that use them: dust, film cards, the fire behind burning pieces, sparks, flash. It owns only its own resources, records into the renderer's
// command list and reads the scene depth through a descriptor of the renderer's heap. The files and shaders are made ready on a
// worker thread; until then the arcade's own card is shown.

#include "gpu_fx.h"
#include "gore_kit.h"
#include "explosion_debris.h"
#include "explosion_events.h"
#include "explosion_shaders.h"

#include <future>

namespace gdl::scene_render {

struct BlastCard {                // HLSL Card, 144 bytes
    float c[4] = {}, ax[4] = {}, ay[4] = {}, a[4] = {}, b[4] = {}, k[4] = {}, smoke[4] = {}, heat[4] = {}, cool[4] = {};
};
static_assert(sizeof(BlastCard) == 144);
struct BlastGpu {                 // HLSL Blast, 96 bytes
    float pos[4] = {}, prm[4] = {}, spark[4] = {}, dust[4] = {}, flash[4] = {};
    uint32_t seed[4] = {};
};
static_assert(sizeof(BlastGpu) == 96);
struct BlastPuff { float p[4] = {}, k[4] = {}, v[4] = {}; };      // HLSL Puff, 48 bytes

class ExplosionFx {
public:
    static constexpr unsigned kSlots = 4;             // descriptors in the renderer's heap: fire, light, back, motion
    static constexpr unsigned kMax = 24;              // cards, blasts per picture
    static constexpr unsigned kPuffs = 1024;
    static constexpr unsigned kViews = 4;             // split-screen panes that record into one frame

    struct Setup {
        ID3D12Device* device = nullptr;
        unsigned msaa = 1;
        std::string cache_dir;
        std::vector<std::string> folders;             // where fx/explosion may be
        D3D12_CPU_DESCRIPTOR_HANDLE cpu{};            // first of kSlots descriptors
        D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
        unsigned srv_inc = 0;
    };
    struct Draw {                                     // one picture (or pane)
        std::vector<BlastCard> cards;                 // farthest first
        std::vector<BlastGpu> blasts;
        std::vector<uint32_t> sparks;                 // per blast
        std::vector<BlastPuff> puffs;                 // the first `behind` of them lie behind the nearest card
        uint32_t behind = 0;
        void clear() { cards.clear(); blasts.clear(); sparks.clear(); puffs.clear(); behind = 0; }
        bool empty() const { return cards.empty() && blasts.empty() && puffs.empty(); }
    };

    explicit ExplosionFx(Setup s) : s_(std::move(s)) {
        s_.device->AddRef();
        work_ = std::async(std::launch::async, [this] { load(); build(); });
    }
    ~ExplosionFx() {
        if (work_.valid()) work_.wait();
        release_all();
    }
    ExplosionFx(const ExplosionFx&) = delete;
    ExplosionFx& operator=(const ExplosionFx&) = delete;

    // True once everything is there (block: waits for it); throws what the worker threw.
    bool ready(bool block) {
        if (!work_.valid()) return true;
        if (!block && work_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        work_.get();
        return true;
    }
    const BlastFilm& film() const { return film_; }
    unsigned cell() const { return cell_; }           // texels across one film frame

    // Copies the films to the GPU, at most about `budget` bytes with one picture, long before the first blast needs them: no picture
    // of a fight pays for them. Command list open. The upload buffers go to `retire`, which takes the reference. True: all there.
    template <class Retire> bool record_uploads(ID3D12GraphicsCommandList* cmd, uint64_t budget, Retire&& retire) {
        uint64_t sent = 0;
        for (Sheet& t : sheets_) {
            if (!t.up) continue;
            for (; t.next < t.footprints.size(); ++t.next) {
                if (sent >= budget) return false;
                D3D12_TEXTURE_COPY_LOCATION d{}, from{};
                d.pResource = t.res; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.SubresourceIndex = t.next;
                from.pResource = t.up; from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; from.PlacedFootprint = t.footprints[t.next];
                cmd->CopyTextureRegion(&d, 0, 0, 0, &from, nullptr);
                sent += static_cast<uint64_t>(from.PlacedFootprint.Footprint.RowPitch) * ((from.PlacedFootprint.Footprint.Height + 3) / 4);
            }
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = t.res;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            cmd->ResourceBarrier(1, &b);
            retire(t.up);
            t.up = nullptr;
        }
        return true;
    }

    // The render target (colour, no depth) is bound by the caller; the scene depth is readable. mask: into the R8 reactive mask.
    void draw(ID3D12GraphicsCommandList* cmd, unsigned ctx, unsigned view, const FxConstants& cb, const Draw& d, const FxViews& v, bool mask) {
        const uint32_t cards = static_cast<uint32_t>(std::min<size_t>(d.cards.size(), kMax)), blasts = static_cast<uint32_t>(std::min<size_t>(d.blasts.size(), kMax));
        const uint32_t puffs = static_cast<uint32_t>(std::min<size_t>(d.puffs.size(), kPuffs)), behind = std::min(d.behind, puffs);
        if (!cards && !blasts && !puffs) return;
        uint8_t* p = ring_p_[ctx] + kViewBytes * (view % kViews);
        const D3D12_GPU_VIRTUAL_ADDRESS at = ring_[ctx]->GetGPUVirtualAddress() + kViewBytes * (view % kViews);
        if (!mask) {                                  // the mask pass of the same picture finds the same data
            std::memcpy(p, &cb, sizeof cb);
            if (cards) std::memcpy(p + kCardsAt, d.cards.data() + (d.cards.size() - cards), cards * sizeof(BlastCard));
            if (blasts) std::memcpy(p + kBlastsAt, d.blasts.data(), blasts * sizeof(BlastGpu));
            if (puffs) std::memcpy(p + kPuffsAt, d.puffs.data(), puffs * sizeof(BlastPuff));
        }
        cmd->SetGraphicsRootSignature(root_);
        cmd->SetGraphicsRootConstantBufferView(0, at);
        cmd->SetGraphicsRootConstantBufferView(1, v.frame_cb);
        cmd->SetGraphicsRootShaderResourceView(3, at + kCardsAt);
        cmd->SetGraphicsRootShaderResourceView(4, at + kBlastsAt);
        cmd->SetGraphicsRootDescriptorTable(5, v.depth);
        cmd->SetGraphicsRootDescriptorTable(6, s_.gpu);
        cmd->SetGraphicsRootDescriptorTable(7, v.gbuffer);
        cmd->SetGraphicsRootShaderResourceView(8, at + kPuffsAt);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const auto which = [&](uint32_t i, uint32_t puff = 0) { const uint32_t w[4] = {i, film_.grid, puff, 0}; cmd->SetGraphicsRoot32BitConstants(2, 4, w, 0); };
        const auto licks = [&](uint32_t from, uint32_t n) { if (n) { which(0, from); cmd->SetPipelineState(pso_[mask ? kPuffMask : kPuff]); cmd->DrawInstanced(6, n, 0, 0); } };
        which(0);
        if (!mask) {
            cmd->SetPipelineState(pso_[kDust]);
            for (uint32_t i = 0; i < blasts; ++i) if (d.blasts[i].dust[2] > 0.0f) { which(i); cmd->DrawInstanced(36, 1, 0, 0); }
        }
        licks(0, behind);
        if (cards) { cmd->SetPipelineState(pso_[mask ? kCardMask : kCard]); cmd->DrawInstanced(18, cards, 0, 0); }
        licks(behind, puffs - behind);
        cmd->SetPipelineState(pso_[mask ? kSparkMask : kSpark]);
        for (uint32_t i = 0; i < blasts; ++i) if (d.sparks[i]) { which(i); cmd->DrawInstanced(6, d.sparks[i], 0, 0); }
        if (!mask) {
            cmd->SetPipelineState(pso_[kFlash]);
            for (uint32_t i = 0; i < blasts; ++i) if (d.blasts[i].flash[0] > 0.0f) { which(i); cmd->DrawInstanced(6, 1, 0, 0); }
        }
    }

private:
    enum Pso { kDust, kCard, kCardMask, kPuff, kPuffMask, kSpark, kSparkMask, kFlash, kPsoCount };
    static constexpr uint32_t kCardsAt = 1024, kBlastsAt = kCardsAt + ((kMax * sizeof(BlastCard) + 255) & ~255u);
    static constexpr uint32_t kPuffsAt = (kBlastsAt + kMax * static_cast<uint32_t>(sizeof(BlastGpu)) + 255) & ~255u;
    static constexpr uint32_t kViewBytes = (kPuffsAt + kPuffs * static_cast<uint32_t>(sizeof(BlastPuff)) + 255) & ~255u;
    static_assert(sizeof(FxConstants) <= kCardsAt);
    struct Sheet {
        ID3D12Resource *res = nullptr, *up = nullptr;
        UINT next = 0;                                // subresource the upload goes on with
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints;
    };

    template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
    void release_all() {
        for (Sheet& t : sheets_) { rel(t.res); rel(t.up); }
        for (ID3D12Resource*& r : ring_) rel(r);
        for (ID3D12PipelineState*& p : pso_) rel(p);
        rel(root_); rel(s_.device);
    }
    static void check(HRESULT hr, const char* what) {
        if (SUCCEEDED(hr)) return;
        char text[160];
        std::snprintf(text, sizeof text, "explosions: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
    ID3D12Resource* create(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        ID3D12Resource* r = nullptr;
        check(s_.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), what);
        return r;
    }
    ID3D12Resource* upload(uint64_t size, uint8_t*& p, const char* what) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ID3D12Resource* r = create(d, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, what);
        const HRESULT hr = r->Map(0, nullptr, reinterpret_cast<void**>(&p));
        if (FAILED(hr)) { r->Release(); check(hr, "Map"); }
        return r;
    }

    void load() {
        std::vector<uint8_t> file;
        std::string folder;
        for (const std::string& f : s_.folders) if (read_whole_file(f + "/blasts.txt", file)) { folder = f; break; }
        if (folder.empty() || !film_.parse(std::string(file.begin(), file.end()))) throw std::runtime_error("no films (fx/explosion/blasts.txt)");
        static const char* const kinds[kSlots] = {"fire", "light", "back", "motion"};
        const UINT slices = static_cast<UINT>(film_.names.size());
        for (unsigned k = 0; k < kSlots; ++k) {
            Sheet& t = sheets_[k];
            uint8_t* p = nullptr;
            GoreTexture first;
            std::vector<UINT> rows;
            std::vector<UINT64> row_bytes;
            for (UINT s = 0; s < slices; ++s) {
                const std::string name = folder + "/blast_" + film_.names[s] + "_" + kinds[k] + ".gtex";
                GoreTexture g;
                if (!read_whole_file(name, file) || !g.parse(file)) throw std::runtime_error("no film " + name);
                if (s == 0) {
                    first.width = g.width; first.height = g.height; first.mips = g.mips; first.format = g.format;
                    D3D12_RESOURCE_DESC d{};
                    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = g.width; d.Height = g.height; d.DepthOrArraySize = static_cast<UINT16>(slices);
                    d.MipLevels = static_cast<UINT16>(g.mips); d.Format = static_cast<DXGI_FORMAT>(g.format); d.SampleDesc.Count = 1;
                    const UINT n = slices * g.mips;
                    t.footprints.resize(n); rows.resize(n); row_bytes.resize(n);
                    UINT64 total = 0;
                    s_.device->GetCopyableFootprints(&d, 0, n, 0, t.footprints.data(), rows.data(), row_bytes.data(), &total);
                    t.res = create(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, "film");
                    t.up = upload(total, p, "film upload");
                    if (k == 0) cell_ = g.width / film_.grid;
                } else if (g.width != first.width || g.height != first.height || g.mips != first.mips || g.format != first.format) {
                    throw std::runtime_error("films of different size: " + name);
                }
                const uint8_t* src = g.blocks.data();
                for (UINT m = 0; m < g.mips; ++m) {
                    const UINT i = s * g.mips + m;
                    for (UINT y = 0; y < rows[i]; ++y, src += row_bytes[i])
                        std::memcpy(p + t.footprints[i].Offset + static_cast<size_t>(y) * t.footprints[i].Footprint.RowPitch, src, static_cast<size_t>(row_bytes[i]));
                }
            }
            t.up->Unmap(0, nullptr);
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.Format = static_cast<DXGI_FORMAT>(first.format); v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            v.Texture2DArray.MipLevels = first.mips; v.Texture2DArray.ArraySize = slices;
            D3D12_CPU_DESCRIPTOR_HANDLE h = s_.cpu;
            h.ptr += static_cast<SIZE_T>(k) * s_.srv_inc;
            s_.device->CreateShaderResourceView(t.res, &v, h);
        }
        for (unsigned c = 0; c < kFrameContexts; ++c) ring_[c] = upload(static_cast<uint64_t>(kViewBytes) * kViews, ring_p_[c], "constants");
    }

    void build() {
        // b0 effect constants, b1 the renderer's frame constants, b2 which blast, t6 cards, t7 blasts, t12 puffs, tables: t2 depth, t8..t11 films, t3 G-buffer
        D3D12_DESCRIPTOR_RANGE r[3]{};
        const UINT first[3] = {2, 8, 3}, count[3] = {1, kSlots, 1};
        for (int k = 0; k < 3; ++k) { r[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[k].NumDescriptors = count[k]; r[k].BaseShaderRegister = first[k]; }
        D3D12_ROOT_PARAMETER p[9]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[1].Descriptor.ShaderRegister = 1;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[2].Constants.ShaderRegister = 2; p[2].Constants.Num32BitValues = 4;
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[3].Descriptor.ShaderRegister = 6;
        p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[4].Descriptor.ShaderRegister = 7;
        for (int k = 0; k < 3; ++k) {
            p[5 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[5 + k].DescriptorTable.NumDescriptorRanges = 1; p[5 + k].DescriptorTable.pDescriptorRanges = &r[k];
        }
        p[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[8].Descriptor.ShaderRegister = 12;
        D3D12_STATIC_SAMPLER_DESC smp{};
        smp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; smp.AddressU = smp.AddressV = smp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        smp.MaxLOD = D3D12_FLOAT32_MAX; smp.ShaderRegister = 5; smp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 9; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &smp;
        ID3DBlob *blob = nullptr, *error = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
            std::string m = std::string("explosions: root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        const HRESULT hr = s_.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        blob->Release();
        check(hr, "root signature");
        struct Shaders { const char *vs, *ps; bool mask, box; };
        static constexpr Shaders list[kPsoCount] = {{"VSDust", "PSDust", false, true}, {"VSCard", "PSCard", false, false}, {"VSCard", "PSCardMask", true, false},
                                                    {"VSPuff", "PSPuff", false, false}, {"VSPuff", "PSPuffMask", true, false}, {"VSSpark", "PSSpark", false, false}, {"VSSpark", "PSSparkMask", true, false}, {"VSFlash", "PSFlash", false, false}};
        for (int i = 0; i < kPsoCount; ++i) pso_[i] = pipeline(list[i].vs, list[i].ps, list[i].mask, list[i].box);
    }
    ID3D12PipelineState* pipeline(const char* vs_name, const char* ps_name, bool mask, bool box) {
        struct Blob {
            ID3DBlob* b;
            ~Blob() { if (b) b->Release(); }
        };
        const Blob vs{GpuFx::compile(vs_name, "vs_5_0", s_.msaa, s_.cache_dir, kBlastShader)};
        const Blob ps{GpuFx::compile(ps_name, "ps_5_0", s_.msaa, s_.cache_dir, kBlastShader)};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_;
        d.VS = {vs.b->GetBufferPointer(), vs.b->GetBufferSize()};
        d.PS = {ps.b->GetBufferPointer(), ps.b->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        b.BlendOp = b.BlendOpAlpha = mask ? D3D12_BLEND_OP_MAX : D3D12_BLEND_OP_ADD;
        b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = mask ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA;
        b.SrcBlendAlpha = mask ? D3D12_BLEND_ONE : D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = box ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_NONE;      // the far sides of the dust box: the camera may stand in it
        d.RasterizerState.DepthClipEnable = box ? FALSE : TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = mask ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = mask ? 1u : s_.msaa;
        ID3D12PipelineState* pso = nullptr;
        check(gdl::pso::create_graphics(s_.device, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), ps_name);
        return pso;
    }

    Setup s_;
    std::future<void> work_;
    BlastFilm film_;
    unsigned cell_ = 512;
    Sheet sheets_[kSlots];
    ID3D12Resource* ring_[kFrameContexts] = {};
    uint8_t* ring_p_[kFrameContexts] = {};
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_[kPsoCount] = {};
};

} // namespace gdl::scene_render
