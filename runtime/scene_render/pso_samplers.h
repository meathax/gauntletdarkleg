#pragma once
// Static samplers and the pipeline library (scene_pso.h).
//
// NVIDIA's driver numbers the static samplers of a device in the order the root signatures bring them, and a compiled
// pipeline holds those numbers, not the sampler states. A pipeline loaded from the library therefore samples with whatever
// sampler has the same number in THIS run, and the driver does not refuse the load. Before 2026-12-22 any start whose root
// signatures came in another order than in the run that stored the pipeline (ray tracing, anisotropy or DLSS frame generation
// changed, Streamline's background start won or lost the race) read its textures with wrong filters and address modes: hard
// squares in the fog, wrapped texture edges, in up to a fifth of the picture. Two measures:
//  1. prime_static_samplers() brings every static sampler of the game in one fixed order, directly after the device was made.
//     A NEW STATIC SAMPLER STATE ANYWHERE IN THE GAME (C++ OR HLSL) BELONGS IN known_static_samplers().
//  2. SamplerProbe asks the GPU when a library file is opened: a small shader out of the file reads a texture through all of
//     these samplers. A result other than what the sampler states give means the file is of no use to this run (somebody
//     else's samplers came first, e.g. Streamline started before the device), and it is filled again.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include "../shader_disk_cache.h"

namespace gdl::pso {

inline std::vector<D3D12_STATIC_SAMPLER_DESC> known_static_samplers() {
    constexpr D3D12_TEXTURE_ADDRESS_MODE W = D3D12_TEXTURE_ADDRESS_MODE_WRAP, C = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    constexpr D3D12_COMPARISON_FUNC kUnset = D3D12_COMPARISON_FUNC(0);
    std::vector<D3D12_STATIC_SAMPLER_DESC> v;
    const auto add = [&](D3D12_FILTER f, D3D12_TEXTURE_ADDRESS_MODE au, D3D12_TEXTURE_ADDRESS_MODE av, D3D12_TEXTURE_ADDRESS_MODE aw, UINT aniso,
                         D3D12_COMPARISON_FUNC cmp, float max_lod, D3D12_STATIC_BORDER_COLOR border = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK) {
        D3D12_STATIC_SAMPLER_DESC s{};
        s.Filter = f; s.AddressU = au; s.AddressV = av; s.AddressW = aw; s.MaxAnisotropy = aniso; s.ComparisonFunc = cmp;
        s.BorderColor = border; s.MaxLOD = max_lod; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        s.ShaderRegister = static_cast<UINT>(v.size() % 16); s.RegisterSpace = static_cast<UINT>(v.size() / 16);   // a shader reaches 16 registers of a space
        v.push_back(s);
    };
    // presenter, picture chain, special effects, motion blur
    add(D3D12_FILTER_MIN_MAG_MIP_POINT, C, C, C, 0, kUnset, D3D12_FLOAT32_MAX);
    add(D3D12_FILTER_MIN_MAG_MIP_LINEAR, C, C, C, 0, kUnset, D3D12_FLOAT32_MAX);
    // upscaler and picture grade (no highest level given: 0), auto exposure
    add(D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT, C, C, C, 0, kUnset, 0.0f);
    add(D3D12_FILTER_MIN_MAG_MIP_LINEAR, C, C, C, 0, kUnset, 0.0f);
    add(D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT, C, C, C, 0, D3D12_COMPARISON_FUNC_NEVER, D3D12_FLOAT32_MAX);
    // gpu/rt/*.hlsl (the defaults of HLSL's StaticSampler)
    add(D3D12_FILTER_MIN_MAG_MIP_LINEAR, W, W, W, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_FLOAT32_MAX, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE);
    add(D3D12_FILTER_MIN_MAG_MIP_LINEAR, C, C, C, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_FLOAT32_MAX, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE);
    add(D3D12_FILTER_MIN_MAG_MIP_LINEAR, C, C, W, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_FLOAT32_MAX, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE);
    // the scene (scene_pipeline_init.inl): the four address modes of the arcade's textures at every filter setting
    for (const UINT aniso : {0u, 1u, 2u, 4u, 8u, 16u})
        for (int k = 0; k < 4; ++k)
            add(aniso > 1 ? D3D12_FILTER_ANISOTROPIC : aniso ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT,
                (k & 1) ? C : W, (k & 2) ? C : W, C, std::max(aniso, 1u), D3D12_COMPARISON_FUNC_NEVER, D3D12_FLOAT32_MAX);
    return v;
}

// The root signature that holds them all: call it right after a device was created, before anything else makes a root
// signature on it. One per device, kept for the life of the process (as the library's own objects are); null when it failed.
// Its one parameter is for the probe: a table with t0.
inline ID3D12RootSignature* prime_static_samplers(ID3D12Device* dev) {
    static std::mutex m;
    static auto* const made = new std::vector<std::pair<ID3D12Device*, ID3D12RootSignature*>>();
    if (!dev) return nullptr;
    std::lock_guard<std::mutex> g(m);
    for (const auto& e : *made) if (e.first == dev) return e.second;   // (the root signature keeps its device alive: no address is reused)
    const std::vector<D3D12_STATIC_SAMPLER_DESC> samplers = known_static_samplers();
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER p{};
    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p.DescriptorTable = {1, &range};
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 1; rd.pParameters = &p; rd.NumStaticSamplers = static_cast<UINT>(samplers.size()); rd.pStaticSamplers = samplers.data();
    ID3DBlob *blob = nullptr, *error = nullptr;
    ID3D12RootSignature* root = nullptr;
    if (SUCCEEDED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) &&
        FAILED(dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root)))) root = nullptr;
    if (blob) blob->Release();
    if (error) error->Release();
    if (root) made->push_back({dev, root});
    return root;
}

class SamplerProbe {
public:
    // `dir`: the folder of the .cso cache. ok() false = no probe possible.
    SamplerProbe(ID3D12Device* dev, const std::string& dir) : dev_(dev), root_(prime_static_samplers(dev)), samplers_(known_static_samplers()) {
        if (!root_ || samplers_.size() > kShaders * 16) return;
        vs_ = compile_shader("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }\n", "vs_5_1", "vs", dir);
        if (vs_.empty()) return;
        for (UINT v = 0; v < kVariants; ++v)
            for (UINT k = 0; k < kShaders; ++k) if ((code_[v][k] = shader(v, k, dir)).empty()) return;
        ok_ = true;
    }
    bool ok() const { return ok_; }
    // Do pipelines out of this library use the samplers they were compiled for? (False as well for a library without the
    // probe shaders: written before 2026-12-22, its pipelines may be of several numberings.)
    bool agrees(ID3D12PipelineLibrary* lib) {
        for (UINT v = 0; v < kStored; ++v) {
            Pair loaded;
            for (UINT k = 0; k < kShaders; ++k) {
                const D3D12_GRAPHICS_PIPELINE_STATE_DESC d = desc(v, k);
                if (FAILED(lib->LoadGraphicsPipeline(name(v, k), &d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(&loaded.pso[k])))) loaded.pso[k] = nullptr;
            }
            if (!loaded.complete()) continue;
            next_ = (v + 1) % kStored;
            return run(loaded);
        }
        return false;
    }
    // Puts probe pipelines of this run into a new library; false = that failed, do not use the library.
    bool store(ID3D12PipelineLibrary* lib) const {
        Pair fresh;
        if (!compile(next_, fresh) || !run(fresh)) return false;
        for (UINT k = 0; k < kShaders; ++k) if (FAILED(lib->StorePipeline(name(next_, k), fresh.pso[k]))) return false;
        return true;
    }

private:
    // The driver answers a compile with the pipeline it already has in this process for the same shader, also when that one
    // came out of a library with other sampler numbers. So the reference is a shader of its own, and a library that replaces
    // a refused one gets the other of two stored variants.
    static constexpr UINT kShaders = 2, kStored = 2, kReference = kStored, kVariants = kStored + 1;      // 16 samplers per shader
    static constexpr UINT kSize = 16, kLevels = 5, kWidth = 17;      // texture edge and mips; results per draw (one pixel per sampler, and the variant)
    static constexpr DXGI_FORMAT kResult = DXGI_FORMAT_R32G32B32A32_FLOAT;
    struct Pair {
        std::array<ID3D12PipelineState*, kShaders> pso{};
        Pair() = default;
        Pair(const Pair&) = delete;
        Pair& operator=(const Pair&) = delete;
        ~Pair() { for (ID3D12PipelineState* p : pso) if (p) p->Release(); }
        bool complete() const { for (ID3D12PipelineState* p : pso) if (!p) return false; return true; }
    };
    static const wchar_t* name(UINT v, UINT k) {
        static constexpr const wchar_t* names[kStored][kShaders] = {{L"samplers_a0", L"samplers_a1"}, {L"samplers_b0", L"samplers_b1"}};
        return names[v][k];
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc(UINT v, UINT k) const {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_; d.VS = {vs_.data(), vs_.size()}; d.PS = {code_[v][k].data(), code_[v][k].size()};
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; d.SampleMask = UINT_MAX;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; d.NumRenderTargets = 1; d.RTVFormats[0] = kResult; d.SampleDesc.Count = 1;
        return d;
    }
    bool compile(UINT v, Pair& out) const {
        for (UINT k = 0; k < kShaders; ++k) {
            const D3D12_GRAPHICS_PIPELINE_STATE_DESC d = desc(v, k);
            if (FAILED(dev_->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(&out.pso[k])))) out.pso[k] = nullptr;
        }
        return out.complete();
    }
    std::string shader(UINT variant, UINT part, const std::string& dir) const {
        // one lookup inside the texture and one outside it, stretched and between two mip levels: filter, mips, anisotropy and address modes all show
        std::string src = "Texture2D<float4> t : register(t0);\n"
            "float4 f(SamplerState s) { return t.SampleGrad(s, float2(0.43, 0.61), float2(0.5, 0), float2(0, 0.03))"
            " + 3 * t.SampleGrad(s, float2(1.37, -0.23), float2(0.21, 0.02), float2(0.01, 0.11)); }\n", body;
        for (UINT k = 0; k < 16 && part * 16 + k < samplers_.size(); ++k) {
            const std::string i = std::to_string(k);
            src += "SamplerState s" + i + " : register(s" + i + ", space" + std::to_string(part) + ");\n";
            body += "if (x == " + i + ") c = f(s" + i + ");\n";
        }
        src += "float4 main(float4 p : SV_Position) : SV_Target { const uint x = uint(p.x); float4 c = " + std::to_string(variant) + ";\n" + body + "return c; }\n";   // (the number makes the variants different shaders)
        return compile_shader(src, "ps_5_1", std::to_string(variant) + std::to_string(part), dir);
    }
    static std::string compile_shader(const std::string& src, const char* target, const std::string& id, const std::string& dir) {
        uint64_t h = 1469598103934665603ull;
        for (const char ch : src) { h ^= static_cast<uint8_t>(ch); h *= 1099511628211ull; }
        char leaf[64];
        std::snprintf(leaf, sizeof leaf, "/pso_samplers_%s_%016llx.cso", id.c_str(), static_cast<unsigned long long>(h));
        const std::string file = dir + leaf;
        std::string code;
        if (gdl::shader_cache_read(file, code) && gdl::shader_cache_valid_dxbc(code)) return code;
        ID3DBlob *blob = nullptr, *error = nullptr;
        const HRESULT hr = D3DCompile(src.data(), src.size(), "pso_samplers", nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &error);
        if (error) error->Release();
        if (FAILED(hr) || !blob) return {};
        code.assign(static_cast<const char*>(blob->GetBufferPointer()), blob->GetBufferSize());
        blob->Release();
        gdl::shader_cache_store(file, code.data(), code.size());
        return code;
    }
    // Runs the two pipelines and the reference on a small noise texture: equal to the bit?
    bool run(const Pair& tested) const {
        Pair reference;
        if (!compile(kReference, reference)) return false;
        std::vector<IUnknown*> made;           // released on every way out, after the GPU is done
        struct Release { std::vector<IUnknown*>& v; ~Release() { for (IUnknown* u : v) if (u) u->Release(); } } release{made};
        const auto keep = [&](HRESULT hr, auto* object) { if (FAILED(hr) || !object) return false; made.push_back(object); return true; };
        const auto resource = [&](D3D12_HEAP_TYPE heap, const D3D12_RESOURCE_DESC& d, D3D12_RESOURCE_STATES state, ID3D12Resource** out) {
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = heap; hp.CreationNodeMask = hp.VisibleNodeMask = 1;
            return keep(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(out)), *out);
        };
        const auto buffer = [](UINT64 bytes, D3D12_RESOURCE_FLAGS flags) {
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = bytes; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
            d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = flags;
            return d;
        };
        ID3D12CommandQueue* queue = nullptr; ID3D12CommandAllocator* alloc = nullptr; ID3D12GraphicsCommandList* cmd = nullptr;
        ID3D12Fence* fence = nullptr; ID3D12DescriptorHeap *heap = nullptr, *rtv = nullptr;
        ID3D12Resource *tex = nullptr, *up = nullptr, *out = nullptr, *back = nullptr;
        D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = kSize; td.Height = kSize; td.DepthOrArraySize = 1; td.MipLevels = kLevels;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
        D3D12_RESOURCE_DESC od = td;          // the results: a row of pixels per pipeline
        od.Width = kWidth; od.Height = kShaders * 2; od.MipLevels = 1; od.Format = kResult; od.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        const D3D12_DESCRIPTOR_HEAP_DESC rhd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT ofp{};
        UINT64 result_bytes = 0;
        dev_->GetCopyableFootprints(&od, 0, 1, 0, &ofp, nullptr, nullptr, &result_bytes);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[kLevels]{};
        UINT rows[kLevels]{}; UINT64 row_bytes[kLevels]{}, total = 0;
        dev_->GetCopyableFootprints(&td, 0, kLevels, 0, fp, rows, row_bytes, &total);
        if (total == 0 || total == ~0ull) return false;
        if (!keep(dev_->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue)), queue) ||
            !keep(dev_->CreateCommandAllocator(qd.Type, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&alloc)), alloc) ||
            !keep(dev_->CreateCommandList(0, qd.Type, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&cmd)), cmd) ||
            !keep(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence)), fence) ||
            !keep(dev_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&heap)), heap) ||
            !resource(D3D12_HEAP_TYPE_DEFAULT, td, D3D12_RESOURCE_STATE_COPY_DEST, &tex) ||
            !resource(D3D12_HEAP_TYPE_UPLOAD, buffer(total, D3D12_RESOURCE_FLAG_NONE), D3D12_RESOURCE_STATE_GENERIC_READ, &up) ||
            !keep(dev_->CreateDescriptorHeap(&rhd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtv)), rtv) ||
            !resource(D3D12_HEAP_TYPE_DEFAULT, od, D3D12_RESOURCE_STATE_RENDER_TARGET, &out) ||
            !resource(D3D12_HEAP_TYPE_READBACK, buffer(result_bytes, D3D12_RESOURCE_FLAG_NONE), D3D12_RESOURCE_STATE_COPY_DEST, &back)) return false;
        uint8_t* mapped = nullptr;
        if (FAILED(up->Map(0, nullptr, reinterpret_cast<void**>(&mapped))) || !mapped) return false;
        uint32_t noise = 0x9E3779B9u;
        for (UINT l = 0; l < kLevels; ++l)
            for (UINT y = 0; y < rows[l]; ++y)
                for (UINT64 x = 0; x < row_bytes[l]; ++x) {
                    noise ^= noise << 13; noise ^= noise >> 17; noise ^= noise << 5;
                    mapped[fp[l].Offset + UINT64(y) * fp[l].Footprint.RowPitch + x] = static_cast<uint8_t>(noise >> 11);
                }
        up->Unmap(0, nullptr);
        for (UINT l = 0; l < kLevels; ++l) {
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = tex; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = l;
            src.pResource = up; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp[l];
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
        const auto transition = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = from; b.Transition.StateAfter = to;
            cmd->ResourceBarrier(1, &b);
        };
        transition(tex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        dev_->CreateShaderResourceView(tex, nullptr, heap->GetCPUDescriptorHandleForHeapStart());
        const D3D12_CPU_DESCRIPTOR_HANDLE target = rtv->GetCPUDescriptorHandleForHeapStart();
        dev_->CreateRenderTargetView(out, nullptr, target);
        cmd->SetDescriptorHeaps(1, &heap);
        cmd->SetGraphicsRootSignature(root_);
        cmd->SetGraphicsRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
        cmd->OMSetRenderTargets(1, &target, FALSE, nullptr);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_VIEWPORT vp{0, 0, float(kWidth), float(kShaders * 2), 0, 1};
        cmd->RSSetViewports(1, &vp);
        for (UINT k = 0; k < kShaders * 2; ++k) {
            const D3D12_RECT row{0, LONG(k), LONG(kWidth), LONG(k + 1)};
            cmd->RSSetScissorRects(1, &row);
            cmd->SetPipelineState(k < kShaders ? tested.pso[k] : reference.pso[k - kShaders]);
            cmd->DrawInstanced(3, 1, 0, 0);
        }
        transition(out, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        {
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            src.pResource = out; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.pResource = back; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = ofp;
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
        if (FAILED(cmd->Close())) return false;
        ID3D12CommandList* lists[] = {cmd};
        queue->ExecuteCommandLists(1, lists);
        if (FAILED(queue->Signal(fence, 1)) || FAILED(fence->SetEventOnCompletion(1, nullptr))) return false;    // null event: returns when it is done
        const uint8_t* result = nullptr;
        if (FAILED(back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&result)))) || !result) return false;
        bool same = true;
        for (size_t i = 0; i < samplers_.size(); ++i) {
            const uint8_t* at = result + i / 16 * ofp.Footprint.RowPitch + i % 16 * 16;
            same = same && std::memcmp(at, at + size_t(kShaders) * ofp.Footprint.RowPitch, 16) == 0;
        }
        const D3D12_RANGE nothing{0, 0};
        back->Unmap(0, &nothing);
        return same;
    }
    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    std::vector<D3D12_STATIC_SAMPLER_DESC> samplers_;
    std::string vs_;
    std::array<std::array<std::string, kShaders>, kVariants> code_;
    UINT next_ = 0;            // the stored variant a new library gets
    bool ok_ = false;
};

}  // namespace gdl::pso
