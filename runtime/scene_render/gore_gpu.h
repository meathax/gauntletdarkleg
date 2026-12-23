#pragma once
// Direct3D 12 side of the GPU gore pass (docs/NEXTGEN_GORE.md section 12): the modelled gore kits (gore_kit.h) as instanced,
// textured, G-buffer-writing geometry, liquid in the air (drops, jets, simulated splashes) as solid surfaces, and liquid on the
// floor and walls as one accumulated film. The shaders are in gore_gpu_shaders.h, the scene side (what is drawn) in
// gore_gpu.inl.
//
// Files, shaders and pipelines are made on a worker thread at start; the first picture with gore waits for it if it has to.
// Everything is optional: without the asset folder, or when anything fails, SceneRenderer keeps the older gore drawing.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "shader_disk_cache.h"
#include "scene_pso.h"
#include "frame_contexts.h"
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include "gore_gpu_shaders.h"
#include "gore_kit.h"
#include "../scene/scene_gore.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <stdexcept>
#include <string>
#include <vector>

namespace gdl::scene_render {

struct GoreInst {                 // HLSL Inst, 192 bytes
    float w[3][4] = {}, p[3][4] = {};
    float tint[4] = {}, hide[4] = {}, look[4] = {}, fx[4] = {0.0f, 0.0f, 1.0f, 0.0f}, env[4] = {-1.0e9f, 0.0f, 0.0f, 0.0f}, drag[4] = {};
};
static_assert(sizeof(GoreInst) == 192);
struct GoreNode { float p[4] = {}, q[4] = {}, n[4] = {}, b[4] = {}; };
static_assert(sizeof(GoreNode) == 64);
struct GoreSeg { uint32_t node = 0, inst = 0; };
struct GoreSplat {                // HLSL Splat, 128 bytes
    float c[4] = {}, ax[4] = {}, ay[4] = {}, az[4] = {}, cell[4] = {}, grow[4] = {}, col[4] = {}, misc[4] = {};
};
static_assert(sizeof(GoreSplat) == 128);
struct GoreConstants {
    float wv[3][4] = {}, pwv[3][4] = {}, vw[3][4] = {};
    float time[4] = {}, px[4] = {}, liquid[4] = {};
};
static_assert(sizeof(GoreConstants) == 192);

enum GoreKitId : uint8_t { kKitMeat, kKitOrgans, kKitStumps, kKitClot, kKitDebris, kKitCount };

class GoreGpu {
public:
    static constexpr unsigned kSlots = 40;      // descriptors in the renderer's heap
    static constexpr uint32_t kRingBytes = 6u << 20, kCapBytes = 12u << 20;
    enum Slot : unsigned { kSlotKit = 0 /* 3 per kit */, kSlotBowel = 3 * kKitCount, kSlotSplat = kSlotBowel + 3 /* shape, edge, skin */,
                           kSlotScene = kSlotSplat + 3 /* depth, picture, albedo, acc0, acc1, acc2 */, kSlotUsed = kSlotScene + 6 };
    static_assert(kSlotUsed <= kSlots);

    struct Setup {
        ID3D12Device* device = nullptr;
        unsigned msaa = 1;
        uint32_t width = 0, height = 0;
        bool rt = false;                        // the G-buffer exists
        std::string cache_dir;
        std::vector<std::string> folders;       // where fx/gore may be
        ID3D12Resource *depth = nullptr, *picture = nullptr, *albedo = nullptr;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu{};      // first of kSlots descriptors
        D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
        unsigned srv_inc = 0;
    };
    // Parts of one use share the start of their name: meat_00, meat_01 ... The clot kit is used as a whole.
    enum class WoundKind : uint8_t { kGash, kHole, kTear, kChip, kCrack, kCount };
    enum class PartKind : uint8_t { kMeat, kStrip, kSinew, kBone, kRib, kJoint, kWood, kStone, kChitin, kIce, kClot, kCount };
    struct KitBatch { uint8_t kit; uint8_t lod; uint16_t part; uint32_t first, count; };
    struct SimDraw { uint32_t frame, inst; };
    struct CapDraw { uint64_t at; uint32_t vertex_bytes, index_count, inst; };

    explicit GoreGpu(Setup s) : s_(std::move(s)) {
        s_.device->AddRef();
        work_ = std::async(std::launch::async, [this] {
            const gdl::pso::BuildScope scope;
            load_assets();
            build_pipelines();
        });
    }
    ~GoreGpu() {
        if (work_.valid()) work_.wait();
        release_all();
    }
    GoreGpu(const GoreGpu&) = delete;
    GoreGpu& operator=(const GoreGpu&) = delete;

    // True once everything is there (block: waits for it); throws what the worker threw.
    bool ready(bool block) {
        if (!work_.valid()) return true;
        if (!block && work_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        work_.get();
        return true;
    }
    const GoreKit& kit(unsigned k) const { return kits_[k]; }
    const std::vector<KitRest>& rest(unsigned k) const { return rest_[k]; }
    const std::vector<uint16_t>& parts(PartKind k) const { return parts_[static_cast<size_t>(k)]; }
    const std::vector<uint16_t>& wounds(WoundKind k) const { return wounds_[static_cast<size_t>(k)]; }   // in the stumps kit
    bool has_wounds() const { return !wounds(WoundKind::kGash).empty(); }
    int organ_part(gdl::scene::Organ o, uint32_t seed) const {       // index in the organs kit, -1 when it has none
        const auto& list = organs_[static_cast<size_t>(o)];
        return list.empty() ? -1 : list[(seed * 0x9E3779B1u >> 16) % list.size()];      // the seeds of one body's organs are close to each other
    }
    const SplatAtlas& atlas() const { return atlas_; }
    uint32_t ring_used() const { return ring_used_; }
    const SplashKit& splashes() const { return sim_; }
    const SimClip* clip(std::string_view name) const {
        for (const SimClip& c : sim_.clips) if (name == c.name) return &c;
        return nullptr;
    }
    bool has_bowel() const { return bowel_[0].res && bowel_[1].res && bowel_[2].res; }
    bool has_stumps() const { return !kits_[kKitStumps].parts.empty(); }
    bool has_splats() const { return splat_[0].res && splat_[1].res && !atlas_.of(SplatKind::kPool).empty(); }
    const std::string& folder() const { return folder_; }

    // First use, command list open: copies the assets to the GPU. The upload buffers go to `retire`.
    template <class Retire> void record_uploads(ID3D12GraphicsCommandList* cmd, Retire&& retire) {
        if (uploaded_) return;
        uploaded_ = true;
        std::vector<D3D12_RESOURCE_BARRIER> b;
        for (Upload& u : uploads_) {
            if (u.buffer_bytes) cmd->CopyBufferRegion(u.dst, 0, u.up, 0, u.buffer_bytes);
            else for (UINT m = 0; m < u.footprints.size(); ++m) {
                D3D12_TEXTURE_COPY_LOCATION d{}, s{};
                d.pResource = u.dst; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.SubresourceIndex = m;
                s.pResource = u.up; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = u.footprints[m];
                cmd->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
            }
            b.push_back(change(u.dst, D3D12_RESOURCE_STATE_COPY_DEST, u.after));
            retire(u.up);           // takes the reference
            u.up = nullptr;
        }
        uploads_.clear();
        if (!b.empty()) cmd->ResourceBarrier(static_cast<UINT>(b.size()), b.data());
    }

    // ---- per picture
    void begin(ID3D12GraphicsCommandList* cmd, unsigned ctx, const GoreConstants& c, D3D12_GPU_VIRTUAL_ADDRESS frame_cb) {
        cmd_ = cmd; ctx_ = ctx; frame_cb_ = frame_cb;
        ring_used_ = 0;
        cb_ = write(&c, sizeof c, 256);
    }
    // Room in this picture's upload memory (write only); null when it does not fit.
    void* alloc(size_t bytes, D3D12_GPU_VIRTUAL_ADDRESS& address, uint32_t align = 16) {
        const uint32_t at = (ring_used_ + align - 1) & ~(align - 1);
        if (!bytes || at + bytes > kRingBytes) return nullptr;
        ring_used_ = at + static_cast<uint32_t>(bytes);
        address = ring_[ctx_].res->GetGPUVirtualAddress() + at;
        return ring_[ctx_].p + at;
    }
    D3D12_GPU_VIRTUAL_ADDRESS write(const void* data, size_t bytes, uint32_t align = 16) {
        D3D12_GPU_VIRTUAL_ADDRESS address = 0;
        if (void* p = alloc(bytes, address, align)) std::memcpy(p, data, bytes);
        return address;
    }
    void bind(D3D12_GPU_VIRTUAL_ADDRESS insts, D3D12_GPU_VIRTUAL_ADDRESS nodes, D3D12_GPU_VIRTUAL_ADDRESS segs, D3D12_GPU_VIRTUAL_ADDRESS splats) {
        const D3D12_GPU_VIRTUAL_ADDRESS none = cb_;       // any valid buffer for a list that is empty
        cmd_->SetGraphicsRootSignature(root_);
        cmd_->SetGraphicsRootConstantBufferView(0, cb_);
        cmd_->SetGraphicsRootConstantBufferView(1, frame_cb_);
        cmd_->SetGraphicsRootShaderResourceView(3, insts ? insts : none);
        cmd_->SetGraphicsRootShaderResourceView(4, nodes ? nodes : none);
        cmd_->SetGraphicsRootShaderResourceView(5, segs ? segs : none);
        cmd_->SetGraphicsRootShaderResourceView(6, splats ? splats : none);
        cmd_->SetGraphicsRootDescriptorTable(7, slot(kSlotSplat));
        cmd_->SetGraphicsRootDescriptorTable(8, slot(kSlotScene));
        cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    void draw_kits(const std::vector<KitBatch>& list, bool rt) {
        int bound = -1;
        for (const KitBatch& b : list) {
            if (!b.count) continue;
            if (bound != b.kit) {
                if (bound < 0) cmd_->SetPipelineState(pso_[rt].kit);
                bound = b.kit;
                cmd_->SetGraphicsRootDescriptorTable(7, slot(kSlotKit + 3 * b.kit));
                cmd_->IASetVertexBuffers(0, 1, &kit_vb_[b.kit]);
                cmd_->IASetIndexBuffer(&kit_ib_[b.kit]);
            }
            const KitPart& p = kits_[b.kit].parts[b.part];
            args(b.first);
            cmd_->DrawIndexedInstanced(p.index_count[b.lod], b.count, p.first_index[b.lod], static_cast<INT>(p.first_vertex), 0);
        }
    }
    void draw_caps(const std::vector<CapDraw>& list, bool rt) {
        if (list.empty()) return;
        cmd_->SetPipelineState(pso_[rt].kit);
        cmd_->SetGraphicsRootDescriptorTable(7, slot(kSlotKit + 3 * kKitStumps));
        for (const CapDraw& c : list) {
            const D3D12_GPU_VIRTUAL_ADDRESS base = caps_.res->GetGPUVirtualAddress() + c.at % kCapBytes;
            const D3D12_VERTEX_BUFFER_VIEW vb{base, c.vertex_bytes, sizeof(KitVertex)};
            const D3D12_INDEX_BUFFER_VIEW ib{base + c.vertex_bytes, c.index_count * 2, DXGI_FORMAT_R16_UINT};
            cmd_->IASetVertexBuffers(0, 1, &vb);
            cmd_->IASetIndexBuffer(&ib);
            args(c.inst);
            cmd_->DrawIndexedInstanced(c.index_count, 1, 0, 0, 0);
        }
    }
    static constexpr uint32_t kBowelRing = 12, kJetRing = 7;
    void draw_bowels(uint32_t first, uint32_t count, bool rt) {
        if (!count) return;
        cmd_->SetPipelineState(pso_[rt].bowel);
        cmd_->SetGraphicsRootDescriptorTable(7, slot(kSlotBowel));
        args(first);
        cmd_->DrawInstanced(kBowelRing * 6, count, 0, 0);
    }
    void draw_jets(uint32_t first, uint32_t count, bool rt) {
        if (!count) return;
        cmd_->SetPipelineState(pso_[rt].jet);
        args(first);
        cmd_->DrawInstanced(kJetRing * 6, count, 0, 0);
    }
    // near: the finer ball
    void draw_drops(uint32_t first, uint32_t count, bool near_, bool rt) {
        if (!count) return;
        cmd_->SetPipelineState(pso_[rt].drop);
        cmd_->IASetVertexBuffers(0, 1, &ball_vb_);
        cmd_->IASetIndexBuffer(&ball_ib_);
        args(first);
        cmd_->DrawIndexedInstanced(ball_indices_[near_], count, near_ ? ball_indices_[0] : 0, 0, 0);
    }
    void draw_sims(const std::vector<SimDraw>& list, bool rt) {
        if (list.empty() || !sim_vb_.BufferLocation) return;
        cmd_->SetPipelineState(pso_[rt].sim);
        cmd_->IASetVertexBuffers(0, 1, &sim_vb_);
        cmd_->IASetIndexBuffer(&sim_ib_);
        for (const SimDraw& d : list) {
            const SimFrame& f = sim_.frames[d.frame];
            if (!f.index_count) continue;
            args(d.inst);
            cmd_->DrawIndexedInstanced(f.index_count, 1, f.first_index, static_cast<INT>(f.first_vertex), 0);
        }
    }
    // ---- liquid film. The caller has put depth, picture copy (and albedo) into a readable state.
    void accumulate(uint32_t first, uint32_t count, const D3D12_RECT& rect) {
        make_targets();
        D3D12_RESOURCE_BARRIER b[3];
        for (int k = 0; k < 3; ++k) b[k] = change(acc_[k], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd_->ResourceBarrier(3, b);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv[3];
        const float zero[4] = {};
        for (int k = 0; k < 3; ++k) { rtv[k] = acc_rtv(k); cmd_->ClearRenderTargetView(rtv[k], zero, 1, &rect); }
        cmd_->OMSetRenderTargets(3, rtv, FALSE, nullptr);
        cmd_->SetPipelineState(pso_splat_);
        cmd_->SetGraphicsRootDescriptorTable(7, slot(kSlotSplat));
        args(first);
        cmd_->DrawInstanced(36, count, 0, 0);
        for (int k = 0; k < 3; ++k) std::swap(b[k].Transition.StateBefore, b[k].Transition.StateAfter);
        cmd_->ResourceBarrier(3, b);
    }
    void resolve(bool rt) { cmd_->SetPipelineState(pso_[rt].resolve); cmd_->DrawInstanced(3, 1, 0, 0); }
    void resolve_albedo() { cmd_->SetPipelineState(pso_albedo_); cmd_->DrawInstanced(3, 1, 0, 0); }

    // ---- stump meshes built per severed piece: a ring; a mesh whose memory has been used again is written again
    bool cap_alive(uint64_t at, uint64_t bytes) const { return bytes && at + kCapBytes >= cap_head_ + kCapBytes / 4 && at + bytes <= cap_head_; }
    uint64_t write_cap(const std::vector<KitVertex>& v, const std::vector<uint16_t>& i, uint32_t& vertex_bytes, uint32_t& total) {
        vertex_bytes = static_cast<uint32_t>(v.size() * sizeof(KitVertex) + 3) & ~3u;
        total = (vertex_bytes + static_cast<uint32_t>(i.size() * 2) + 15) & ~15u;
        uint64_t at = cap_head_;
        if (at % kCapBytes + total > kCapBytes) at += kCapBytes - at % kCapBytes;
        std::memcpy(caps_.p + at % kCapBytes, v.data(), v.size() * sizeof(KitVertex));
        std::memcpy(caps_.p + at % kCapBytes + vertex_bytes, i.data(), i.size() * 2);
        cap_head_ = at + total;
        return at;
    }

    // GDL_GORE_HLSL=<file>: this shader text instead of the built-in one (tuning without a new build)
    static const std::string& source() {
        static const std::string text = [] {
            std::vector<uint8_t> file;
            const char* e = std::getenv("GDL_GORE_HLSL");
            return e && *e && read_whole_file(e, file) ? std::string(file.begin(), file.end()) : std::string(kGoreShader);
        }();
        return text;
    }
    static ID3DBlob* compile(const char* entry, const char* target, bool rt, unsigned samples, unsigned ring, const std::string& cache_dir) {
        char n[3][8];
        std::snprintf(n[0], 8, "%u", samples); std::snprintf(n[1], 8, "%u", rt ? 1u : 0u); std::snprintf(n[2], 8, "%u", ring);
        std::string cache;
        if (!cache_dir.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (const char c : source()) { h ^= static_cast<uint8_t>(c); h *= 1099511628211ull; }
            char name[160];
            std::snprintf(name, sizeof name, "/gore_%s_%s_%s_%s_%016llx.cso", entry, n[0], n[1], n[2], static_cast<unsigned long long>(h));
            cache = cache_dir + name;
            if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long size = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;
                const bool ok = size > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(size), &blob)) &&
                                std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(size), f) == static_cast<size_t>(size) &&
                                gdl::shader_cache_valid_dxbc(blob->GetBufferPointer(), static_cast<size_t>(size));
                std::fclose(f);
                if (ok) return blob;
                if (blob) blob->Release();
            }
        }
        const D3D_SHADER_MACRO macros[] = {{"GORE_SAMPLES", n[0]}, {"GORE_RT", n[1]}, {"RING", n[2]}, {nullptr, nullptr}};
        ID3DBlob *code = nullptr, *error = nullptr;
        const HRESULT hr = D3DCompile(source().data(), source().size(), "gore_gpu", macros, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
        if (FAILED(hr)) {
            std::string m = std::string("gore shader ") + entry + ": " +
                            (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        if (error) error->Release();
        if (!cache.empty()) gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }

private:
    struct Mapped { ID3D12Resource* res = nullptr; uint8_t* p = nullptr; };
    struct Texture { ID3D12Resource* res = nullptr; uint32_t width = 0, height = 0; };
    struct Upload {
        ID3D12Resource *up = nullptr, *dst = nullptr;
        uint64_t buffer_bytes = 0;
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints;
        D3D12_RESOURCE_STATES after = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    };
    struct Set { ID3D12PipelineState *kit = nullptr, *bowel = nullptr, *jet = nullptr, *drop = nullptr, *sim = nullptr, *resolve = nullptr; };

    template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
    void release_all() {
        for (Upload& u : uploads_) rel(u.up);
        for (Mapped& m : ring_) rel(m.res);
        rel(caps_.res);
        for (auto& t : kit_tex_) for (Texture& x : t) rel(x.res);
        for (Texture& t : bowel_) rel(t.res);
        for (Texture& t : splat_) rel(t.res);
        for (ID3D12Resource*& r : geometry_) rel(r);
        for (ID3D12Resource*& r : acc_) rel(r);
        for (Set& s : pso_) { rel(s.kit); rel(s.bowel); rel(s.jet); rel(s.drop); rel(s.sim); rel(s.resolve); }
        rel(pso_splat_); rel(pso_albedo_); rel(root_); rel(acc_heap_);
        rel(s_.device);
    }
    static void check(HRESULT hr, const char* what) {
        if (SUCCEEDED(hr)) return;
        char text[160];
        std::snprintf(text, sizeof text, "gore: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
    static D3D12_RESOURCE_BARRIER change(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
        return b;
    }
    ID3D12Resource* create(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what, const D3D12_CLEAR_VALUE* clear = nullptr) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        ID3D12Resource* r = nullptr;
        check(s_.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, clear, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), what);
        return r;
    }
    static D3D12_RESOURCE_DESC buffer(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return d;
    }
    static D3D12_RESOURCE_DESC texture(uint32_t w, uint32_t h, DXGI_FORMAT f, unsigned mips, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1;
        d.MipLevels = static_cast<UINT16>(mips); d.Format = f; d.SampleDesc.Count = 1; d.Flags = flags;
        return d;
    }
    Mapped mapped(uint64_t size, const char* what) {
        Mapped m;
        m.res = create(buffer(size), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, what);
        check(m.res->Map(0, nullptr, reinterpret_cast<void**>(&m.p)), "Map");
        return m;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE slot_cpu(unsigned i) const { D3D12_CPU_DESCRIPTOR_HANDLE h = s_.cpu; h.ptr += static_cast<SIZE_T>(i) * s_.srv_inc; return h; }
    D3D12_GPU_DESCRIPTOR_HANDLE slot(unsigned i) const { D3D12_GPU_DESCRIPTOR_HANDLE h = s_.gpu; h.ptr += static_cast<UINT64>(i) * s_.srv_inc; return h; }
    D3D12_CPU_DESCRIPTOR_HANDLE acc_rtv(unsigned i) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = acc_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * s_.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        return h;
    }
    void args(uint32_t first, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0) {
        const uint32_t v[4] = {first, a, b, c};
        cmd_->SetGraphicsRoot32BitConstants(2, 4, v, 0);
    }

    // ---- assets
    bool open(const std::string& name, std::vector<uint8_t>& out) {
        for (const std::string& f : s_.folders) if (read_whole_file(f + "/" + name, out)) { if (folder_.empty()) folder_ = f; return true; }
        return false;
    }
    D3D12_GPU_VIRTUAL_ADDRESS geometry(const void* data, size_t bytes, D3D12_RESOURCE_STATES after, const char* what) {
        ID3D12Resource* dst = create(buffer(bytes), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, what);
        geometry_.push_back(dst);
        Mapped up = mapped(bytes, what);
        std::memcpy(up.p, data, bytes);
        up.res->Unmap(0, nullptr);
        Upload u; u.up = up.res; u.dst = dst; u.buffer_bytes = bytes; u.after = after;
        uploads_.push_back(std::move(u));
        return dst->GetGPUVirtualAddress();
    }
    Texture load_texture(const std::string& name) {
        Texture t;
        std::vector<uint8_t> file;
        GoreTexture g;
        if (!open(name, file)) return t;
        if (!g.parse(file)) { std::fprintf(stderr, "gore: %s is damaged\n", name.c_str()); return t; }
        const D3D12_RESOURCE_DESC d = texture(g.width, g.height, static_cast<DXGI_FORMAT>(g.format), g.mips);
        Upload u;
        u.footprints.resize(g.mips);
        std::vector<UINT> rows(g.mips);
        std::vector<UINT64> row_bytes(g.mips);
        UINT64 total = 0;
        s_.device->GetCopyableFootprints(&d, 0, g.mips, 0, u.footprints.data(), rows.data(), row_bytes.data(), &total);
        Mapped up = mapped(total, "texture upload");
        const uint8_t* src = g.blocks.data();
        for (uint32_t m = 0; m < g.mips; ++m)
            for (UINT y = 0; y < rows[m]; ++y, src += row_bytes[m])
                std::memcpy(up.p + u.footprints[m].Offset + static_cast<size_t>(y) * u.footprints[m].Footprint.RowPitch, src, row_bytes[m]);
        up.res->Unmap(0, nullptr);
        t.res = create(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, "texture");
        t.width = g.width; t.height = g.height;
        u.up = up.res; u.dst = t.res;
        uploads_.push_back(std::move(u));
        return t;
    }
    void view(ID3D12Resource* r, unsigned at, DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN, bool ms = false) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};
        d.Format = f != DXGI_FORMAT_UNKNOWN ? f : r ? r->GetDesc().Format : DXGI_FORMAT_R8G8B8A8_UNORM;
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        d.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (!ms) d.Texture2D.MipLevels = r ? static_cast<UINT>(-1) : 1u;
        s_.device->CreateShaderResourceView(r, &d, slot_cpu(at));
    }
    void load_assets() {
        static const char* const names[kKitCount] = {"meat", "organs", "stumps", "clot", "debris"};
        for (unsigned i = 0; i < kSlots; ++i) view(nullptr, i);
        std::vector<uint8_t> file;
        for (unsigned k = 0; k < kKitCount; ++k) {
            const std::string n = names[k];
            GoreKit kit;
            if (!open(n + ".gkit", file)) continue;
            if (!kit.parse(file)) { std::fprintf(stderr, "gore: %s.gkit is damaged\n", n.c_str()); continue; }
            Texture t[3] = {load_texture(n + "_albedo.gtex"), load_texture(n + "_normal.gtex"), load_texture(n + "_surface.gtex")};
            for (int j = 0; j < 3; ++j) kit_tex_[k][j] = t[j];
            if (!t[0].res || !t[1].res || !t[2].res) { std::fprintf(stderr, "gore: %s has no textures\n", n.c_str()); continue; }
            for (unsigned j = 0; j < 3; ++j) view(t[j].res, kSlotKit + 3 * k + j);
            kit_vb_[k] = {geometry(kit.vertices.data(), kit.vertices.size() * sizeof(KitVertex), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, "kit vertices"),
                          static_cast<UINT>(kit.vertices.size() * sizeof(KitVertex)), sizeof(KitVertex)};
            kit_ib_[k] = {geometry(kit.indices.data(), kit.indices.size() * 2, D3D12_RESOURCE_STATE_INDEX_BUFFER, "kit indices"),
                          static_cast<UINT>(kit.indices.size() * 2), DXGI_FORMAT_R16_UINT};
            for (const KitPart& p : kit.parts) rest_[k].push_back(kit_rest(kit, p));
            kits_[k] = std::move(kit);
        }
        if (kits_[kKitMeat].parts.empty()) throw std::runtime_error("no assets (fx/gore/meat.gkit)");
        static constexpr std::string_view starts[] = {"meat_", "strip_", "sinew_", "bone_", "rib_", "joint_", "wood_", "stone_", "chitin_", "ice_"};
        for (size_t i = 0; i < kits_[kKitMeat].parts.size(); ++i) {
            const std::string_view n(kits_[kKitMeat].parts[i].name);
            for (size_t k = 0; k < std::size(starts); ++k) if (n.starts_with(starts[k])) parts_[k].push_back(static_cast<uint16_t>(i));
        }
        static constexpr std::string_view wound[] = {"wound_gash", "wound_hole", "wound_tear", "wound_chip", "wound_crack"};
        for (size_t i = 0; i < kits_[kKitStumps].parts.size(); ++i)
            for (size_t k = 0; k < std::size(wound); ++k) if (std::string_view(kits_[kKitStumps].parts[i].name).starts_with(wound[k])) wounds_[k].push_back(static_cast<uint16_t>(i));
        for (size_t i = 0; i < kits_[kKitClot].parts.size(); ++i) parts_[static_cast<size_t>(PartKind::kClot)].push_back(static_cast<uint16_t>(i));
        using gdl::scene::Organ;
        // What may lie where the simulation throws an organ: the seed picks one, a name that stands twice comes twice as often.
        static constexpr std::pair<Organ, std::string_view> organs[] = {{Organ::Heart, "heart"}, {Organ::Kidney, "kidney"}, {Organ::Kidney, "kidney"}, {Organ::Kidney, "spleen"}, {Organ::Liver, "liver"},
            {Organ::Brain, "brain"}, {Organ::Brain, "brain_half"}, {Organ::Brain, "brain_half"}, {Organ::Brain, "skull"}, {Organ::Brain, "skull_half"}, {Organ::Brain, "jaw"},
            {Organ::Eye, "eye"}, {Organ::Lung, "lung"}, {Organ::Lung, "lung"}, {Organ::Lung, "lung"}, {Organ::Lung, "trachea"}, {Organ::Stomach, "stomach"}, {Organ::Stomach, "bowel_pile"},
            {Organ::Bladder, "bladder"}, {Organ::Bladder, "tongue"}, {Organ::Ribcage, "ribcage"}, {Organ::Ribcage, "ribcage"}, {Organ::Ribcage, "spine"}, {Organ::Ribcage, "pelvis_half"},
            {Organ::Marrow, "marrow"}, {Organ::Marrow, "femur"}, {Organ::Marrow, "forearm"}};
        for (const auto& [o, n] : organs) if (const int i = kits_[kKitOrgans].find(n); i >= 0) organs_[static_cast<size_t>(o)].push_back(static_cast<uint16_t>(i));
        static const char* const bowel[3] = {"bowel_albedo.gtex", "bowel_normal.gtex", "bowel_surface.gtex"};
        for (unsigned j = 0; j < 3; ++j) { bowel_[j] = load_texture(bowel[j]); if (bowel_[j].res) view(bowel_[j].res, kSlotBowel + j); }
        static const char* const splat[3] = {"splats_shape.gtex", "splats_edge.gtex", "clot_tile_height.gtex"};     // the last one may be missing
        for (unsigned j = 0; j < 3; ++j) { splat_[j] = load_texture(splat[j]); if (splat_[j].res) view(splat_[j].res, kSlotSplat + j); }
        if (open("splats.json", file) && !atlas_.parse(std::string(file.begin(), file.end()))) { std::fprintf(stderr, "gore: splats.json is damaged\n"); atlas_ = {}; }
        if (!has_splats()) throw std::runtime_error("no blood stains (fx/gore/splats.*)");      // the older drawing has its own
        if (open("blood.gsim", file)) {
            if (!sim_.parse(file)) { std::fprintf(stderr, "gore: blood.gsim is damaged\n"); sim_ = {}; }
            else {
                sim_vb_ = {geometry(sim_.vertices.data(), sim_.vertices.size() * sizeof(SimVertex), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, "splash vertices"),
                           static_cast<UINT>(sim_.vertices.size() * sizeof(SimVertex)), sizeof(SimVertex)};
                sim_ib_ = {geometry(sim_.indices.data(), sim_.indices.size() * 2, D3D12_RESOURCE_STATE_INDEX_BUFFER, "splash indices"),
                           static_cast<UINT>(sim_.indices.size() * 2), DXGI_FORMAT_R16_UINT};
                sim_.vertices = {}; sim_.indices = {};
            }
        }
        make_ball();
        for (Mapped& m : ring_) m = mapped(kRingBytes, "instances");
        caps_ = mapped(kCapBytes, "stumps");
        view(s_.depth, kSlotScene, DXGI_FORMAT_R32_FLOAT, s_.msaa > 1);
        view(s_.picture, kSlotScene + 1);
        view(s_.rt ? s_.albedo : nullptr, kSlotScene + 2);
    }
    // the drop: an icosahedron split once (small ones) and three times, drawn out by the vertex shader
    void make_ball() {
        std::vector<std::array<float, 3>> v;
        std::vector<uint16_t> idx;
        constexpr float a = 0.5257311f, b = 0.8506508f;
        for (const auto& p : {std::array<float, 3>{-a, b, 0}, {a, b, 0}, {-a, -b, 0}, {a, -b, 0}, {0, -a, b}, {0, a, b}, {0, -a, -b}, {0, a, -b}, {b, 0, -a}, {b, 0, a}, {-b, 0, -a}, {-b, 0, a}}) v.push_back(p);
        idx = {0,11,5, 0,5,1, 0,1,7, 0,7,10, 0,10,11, 1,5,9, 5,11,4, 11,10,2, 10,7,6, 7,1,8, 3,9,4, 3,4,2, 3,2,6, 3,6,8, 3,8,9, 4,9,5, 2,4,11, 6,2,10, 8,6,7, 9,8,1};
        std::vector<uint16_t> all;
        for (int step = 0; step < 3; ++step) {
            std::vector<uint16_t> next;
            std::vector<std::pair<uint32_t, uint16_t>> mid;
            const auto half = [&](uint16_t i, uint16_t j) {
                const uint32_t key = static_cast<uint32_t>(std::min(i, j)) << 16 | std::max(i, j);
                for (const auto& m : mid) if (m.first == key) return m.second;
                std::array<float, 3> p{v[i][0] + v[j][0], v[i][1] + v[j][1], v[i][2] + v[j][2]};
                const float l = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                for (float& c : p) c /= l;
                v.push_back(p);
                mid.emplace_back(key, static_cast<uint16_t>(v.size() - 1));
                return static_cast<uint16_t>(v.size() - 1);
            };
            for (size_t t = 0; t < idx.size(); t += 3) {
                const uint16_t p = half(idx[t], idx[t + 1]), q = half(idx[t + 1], idx[t + 2]), r = half(idx[t + 2], idx[t]);
                for (uint16_t i : {idx[t], p, r, p, idx[t + 1], q, r, q, idx[t + 2], p, q, r}) next.push_back(i);
            }
            idx.swap(next);
            if (step != 1) { ball_indices_[step / 2] = static_cast<uint32_t>(idx.size()); all.insert(all.end(), idx.begin(), idx.end()); }
        }
        std::vector<KitVertex> k(v.size());
        for (size_t i = 0; i < v.size(); ++i) for (int c = 0; c < 3; ++c) k[i].pos[c] = v[i][c];
        ball_vb_ = {geometry(k.data(), k.size() * sizeof(KitVertex), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, "drop"), static_cast<UINT>(k.size() * sizeof(KitVertex)), sizeof(KitVertex)};
        ball_ib_ = {geometry(all.data(), all.size() * 2, D3D12_RESOURCE_STATE_INDEX_BUFFER, "drop"), static_cast<UINT>(all.size() * 2), DXGI_FORMAT_R16_UINT};
    }
    // the film's targets: made with the first liquid (about 14 bytes per pixel)
    void make_targets() {
        if (acc_[0]) return;
        static constexpr DXGI_FORMAT f[3] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R8G8_UNORM};
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 3;
        check(s_.device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&acc_heap_)), "film heap");
        for (unsigned k = 0; k < 3; ++k) {
            D3D12_CLEAR_VALUE cv{}; cv.Format = f[k];
            acc_[k] = create(texture(s_.width, s_.height, f[k], 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT,
                             D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, "film", &cv);
            s_.device->CreateRenderTargetView(acc_[k], nullptr, acc_rtv(k));
            view(acc_[k], kSlotScene + 3 + k);
        }
    }

    // ---- pipelines
    void build_pipelines() {
        D3D12_DESCRIPTOR_RANGE r[2]{};
        r[0].RangeType = r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        r[0].NumDescriptors = 3; r[0].BaseShaderRegister = 4;
        r[1].NumDescriptors = 6; r[1].BaseShaderRegister = 7;
        D3D12_ROOT_PARAMETER p[9]{};
        p[0].ParameterType = p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[1].Descriptor.ShaderRegister = 1;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[2].Constants.ShaderRegister = 2; p[2].Constants.Num32BitValues = 4;
        for (unsigned k = 0; k < 4; ++k) { p[3 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[3 + k].Descriptor.ShaderRegister = k; }
        for (unsigned k = 0; k < 2; ++k) {
            p[7 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[7 + k].DescriptorTable.NumDescriptorRanges = 1;
            p[7 + k].DescriptorTable.pDescriptorRanges = &r[k]; p[7 + k].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        // both sampler states are in known_static_samplers() (pso_samplers.h)
        D3D12_STATIC_SAMPLER_DESC s[2]{};
        s[0].Filter = D3D12_FILTER_ANISOTROPIC; s[0].AddressU = s[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP; s[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s[0].MaxAnisotropy = 8; s[0].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER; s[0].MaxLOD = D3D12_FLOAT32_MAX;
        s[1].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; s[1].AddressU = s[1].AddressV = s[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; s[1].MaxLOD = D3D12_FLOAT32_MAX;
        s[1].ShaderRegister = 1;
        s[0].ShaderVisibility = s[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 9; rd.pParameters = p; rd.NumStaticSamplers = 2; rd.pStaticSamplers = s;
        rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ID3DBlob *blob = nullptr, *error = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
            const std::string m = std::string("gore root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        const HRESULT hr = s_.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        blob->Release();
        check(hr, "root signature");

        struct Blob {
            ID3DBlob* b = nullptr;
            explicit Blob(ID3DBlob* x) : b(x) {}
            ~Blob() { if (b) b->Release(); }
            Blob(const Blob&) = delete; Blob& operator=(const Blob&) = delete;
            operator D3D12_SHADER_BYTECODE() const { return {b->GetBufferPointer(), b->GetBufferSize()}; }
        };
        const auto sh = [&](const char* entry, const char* target, bool rt = false, unsigned ring = 10) { return compile(entry, target, rt, s_.msaa, ring, s_.cache_dir); };
        const Blob vs_kit(sh("VSKit", "vs_5_0")), vs_bowel(sh("VSTube", "vs_5_0", false, kBowelRing)), vs_jet(sh("VSTube", "vs_5_0", false, kJetRing)),
            vs_drop(sh("VSDrop", "vs_5_0")), vs_sim(sh("VSSim", "vs_5_0")), vs_splat(sh("VSSplat", "vs_5_0")), vs_full(sh("VSFull", "vs_5_0"));
        static constexpr D3D12_INPUT_ELEMENT_DESC kit_in[5] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TANGENT", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R16G16_UNORM, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
        static constexpr D3D12_INPUT_ELEMENT_DESC sim_in[2] = {
            {"POSITION", 0, DXGI_FORMAT_R16G16B16A16_SINT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R16G16B16A16_SINT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
        const auto base = [&] {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
            d.pRootSignature = root_;
            for (auto& b : d.BlendState.RenderTarget) b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            d.SampleMask = ~0u;
            d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; d.RasterizerState.DepthClipEnable = TRUE;
            d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            d.SampleDesc.Count = 1;
            return d;
        };
        const auto make = [&](const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d, const char* what) {
            ID3D12PipelineState* p_ = nullptr;
            check(gdl::pso::create_graphics(s_.device, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&p_)), what);
            return p_;
        };
        const auto over = [](D3D12_RENDER_TARGET_BLEND_DESC& b, uint8_t mask) {      // share of the alpha; the target's own alpha fades with it
            b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.SrcBlend = D3D12_BLEND_SRC_ALPHA; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            b.RenderTargetWriteMask = mask;
        };
        constexpr uint8_t R = D3D12_COLOR_WRITE_ENABLE_RED, G = D3D12_COLOR_WRITE_ENABLE_GREEN, B = D3D12_COLOR_WRITE_ENABLE_BLUE, A = D3D12_COLOR_WRITE_ENABLE_ALPHA;
        for (int rt = 0; rt < (s_.rt ? 2 : 1); ++rt) {
            const Blob ps_kit(sh("PSKit", "ps_5_0", rt != 0)), ps_liquid(sh("PSLiquid", "ps_5_0", rt != 0)), ps_resolve(sh("PSResolve", "ps_5_0", rt != 0));
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d = base();
            d.NumRenderTargets = rt ? 5u : 2u;
            d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; d.RTVFormats[1] = DXGI_FORMAT_R16G16_FLOAT;
            if (rt) { d.RTVFormats[2] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[3] = d.RTVFormats[4] = DXGI_FORMAT_R8G8B8A8_UNORM; }
            d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            d.SampleDesc.Count = rt ? 1u : s_.msaa;
            Set& set = pso_[rt];
            d.InputLayout = {kit_in, 5}; d.VS = vs_kit; d.PS = ps_kit; set.kit = make(d, "kit pipeline");
            d.VS = vs_drop; d.PS = ps_liquid; set.drop = make(d, "drop pipeline");
            d.InputLayout = {sim_in, 2}; d.VS = vs_sim; set.sim = make(d, "splash pipeline");
            d.InputLayout = {}; d.VS = vs_jet; set.jet = make(d, "jet pipeline");
            d.VS = vs_bowel; d.PS = ps_kit; set.bowel = make(d, "bowel pipeline");

            D3D12_GRAPHICS_PIPELINE_STATE_DESC e = base();
            e.VS = vs_full; e.PS = ps_resolve;
            e.NumRenderTargets = rt ? 3u : 1u;
            e.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            e.BlendState.RenderTarget[0].RenderTargetWriteMask = R | G | B;
            if (rt) {
                e.BlendState.IndependentBlendEnable = TRUE;
                e.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT; over(e.BlendState.RenderTarget[1], R | G);
                e.RTVFormats[2] = DXGI_FORMAT_R8G8B8A8_UNORM; over(e.BlendState.RenderTarget[2], R | G | B | A);      // (alpha 0 or 1: a material number is never mixed)
            } else if (s_.msaa > 1) over(e.BlendState.RenderTarget[0], R | G | B);
            e.SampleDesc.Count = rt ? 1u : s_.msaa;
            set.resolve = make(e, "film pipeline");
        }
        {
            const Blob ps(sh("PSSplat", "ps_5_0"));
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d = base();
            d.VS = vs_splat; d.PS = ps;
            d.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT;     // back faces only: every pixel once, also with the camera inside
            d.NumRenderTargets = 3;
            d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[1] = DXGI_FORMAT_R11G11B10_FLOAT; d.RTVFormats[2] = DXGI_FORMAT_R8G8_UNORM;
            for (int k = 0; k < 3; ++k) {
                auto& b = d.BlendState.RenderTarget[k];
                b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                b.SrcBlend = b.DestBlend = b.SrcBlendAlpha = b.DestBlendAlpha = D3D12_BLEND_ONE;
            }
            pso_splat_ = make(d, "splat pipeline");
        }
        if (s_.rt) {
            const Blob ps(sh("PSResolveAlbedo", "ps_5_0", true));
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d = base();
            d.VS = vs_full; d.PS = ps;
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            auto& b = d.BlendState.RenderTarget[0];
            b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_SRC1_COLOR; b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
            b.RenderTargetWriteMask = R | G | B;
            pso_albedo_ = make(d, "film albedo pipeline");
        }
    }

    Setup s_;
    std::future<void> work_;
    std::string folder_;
    GoreKit kits_[kKitCount];
    std::vector<KitRest> rest_[kKitCount];
    std::vector<uint16_t> parts_[static_cast<size_t>(PartKind::kCount)], organs_[12], wounds_[static_cast<size_t>(WoundKind::kCount)];
    SplatAtlas atlas_;
    SplashKit sim_;
    Texture kit_tex_[kKitCount][3], bowel_[3], splat_[3];
    std::vector<ID3D12Resource*> geometry_;
    std::vector<Upload> uploads_;
    bool uploaded_ = false;
    D3D12_VERTEX_BUFFER_VIEW kit_vb_[kKitCount]{}, ball_vb_{}, sim_vb_{};
    D3D12_INDEX_BUFFER_VIEW kit_ib_[kKitCount]{}, ball_ib_{}, sim_ib_{};
    uint32_t ball_indices_[2] = {};
    ID3D12RootSignature* root_ = nullptr;
    Set pso_[2];
    ID3D12PipelineState *pso_splat_ = nullptr, *pso_albedo_ = nullptr;
    ID3D12DescriptorHeap* acc_heap_ = nullptr;
    ID3D12Resource* acc_[3] = {};
    Mapped ring_[kFrameContexts], caps_;
    uint64_t cap_head_ = 0;
    uint32_t ring_used_ = 0;
    ID3D12GraphicsCommandList* cmd_ = nullptr;
    unsigned ctx_ = 0;
    D3D12_GPU_VIRTUAL_ADDRESS cb_ = 0, frame_cb_ = 0;
};

} // namespace gdl::scene_render
