// Pipelines out of the on-disk library must sample with their own static samplers (scene_pso.h, pso_samplers.h).
// NVIDIA's driver writes the numbers it gave the static samplers into the compiled pipeline, so a library filled by a run
// that made its root signatures in another order gave wrong filters and address modes. Each step is a process of its own, as
// a start of the game is; the steps draw one lookup between a black and a white texel: 0.5 with the pipeline's linear
// sampler, 0 or 1 with a point sampler. Works on any adapter (WARP when there is no GPU), but only NVIDIA's fails without the fix.
//   gdl_pso_samplers_tests [folder for the library files]
#include "scene_pso.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
void hr(HRESULT r, const char* what) { if (FAILED(r)) { char b[160]; std::snprintf(b, sizeof b, "%s (0x%08lx)", what, static_cast<unsigned long>(r)); throw std::runtime_error(b); } }

ID3D12Device* make_device() {
    IDXGIFactory4* factory = nullptr;
    hr(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory)), "factory");
    ID3D12Device* dev = nullptr;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; !dev && factory->EnumAdapters1(i, &a) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        a->GetDesc1(&d);
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) (void)D3D12CreateDevice(a, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev));
        a->Release();
    }
    if (!dev && SUCCEEDED(factory->EnumWarpAdapter(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a)))) {
        (void)D3D12CreateDevice(a, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev));
        a->Release();
    }
    factory->Release();
    check(dev, "no Direct3D 12 device");
    return dev;
}
// one static sampler, a table with t0
ID3D12RootSignature* root_with(ID3D12Device* dev, D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE mode, float bias) {
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER p{};
    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p.DescriptorTable = {1, &range};
    D3D12_STATIC_SAMPLER_DESC s{};
    s.Filter = filter; s.AddressU = s.AddressV = s.AddressW = mode; s.MipLODBias = bias; s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rd{1, &p, 1, &s, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob *blob = nullptr, *error = nullptr;
    hr(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "root signature");
    ID3D12RootSignature* root = nullptr;
    hr(dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root)), "CreateRootSignature");
    return root;
}
ID3DBlob* shader(const char* entry, const char* target) {
    static const char* text = "Texture2D<float4> t : register(t0); SamplerState s : register(s0);\n"
        "float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }\n"
        "float4 ps() : SV_Target { return t.SampleLevel(s, float2(0.5, 0.5), 0); }\n";
    ID3DBlob *code = nullptr, *error = nullptr;
    hr(D3DCompile(text, std::strlen(text), "test", nullptr, nullptr, entry, target, 0, 0, &code, &error), "shader");
    return code;
}
// The pipeline as the renderer makes it (through the library), and what it draws.
float draw(ID3D12Device* dev, ID3D12RootSignature* root) {
    ID3DBlob *vs = shader("vs", "vs_5_0"), *ps = shader("ps", "ps_5_0");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root; d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}; d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = 15; d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT; d.SampleDesc.Count = 1;
    ID3D12PipelineState* pso = nullptr;
    hr(gdl::pso::create_graphics(dev, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), "pipeline");

    D3D12_COMMAND_QUEUE_DESC qd{};
    ID3D12CommandQueue* queue = nullptr; ID3D12CommandAllocator* alloc = nullptr; ID3D12GraphicsCommandList* cmd = nullptr; ID3D12Fence* fence = nullptr;
    ID3D12DescriptorHeap *srv = nullptr, *rtv = nullptr;
    ID3D12Resource *tex = nullptr, *up = nullptr, *out = nullptr, *back = nullptr;
    hr(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue)), "queue");
    hr(dev->CreateCommandAllocator(qd.Type, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&alloc)), "allocator");
    hr(dev->CreateCommandList(0, qd.Type, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&cmd)), "list");
    hr(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence)), "fence");
    const D3D12_DESCRIPTOR_HEAP_DESC sh{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0}, rh{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    hr(dev->CreateDescriptorHeap(&sh, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&srv)), "heap");
    hr(dev->CreateDescriptorHeap(&rh, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtv)), "heap");
    const auto make = [&](D3D12_HEAP_TYPE heap, bool texture, UINT64 w, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, ID3D12Resource** r) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = heap; hp.CreationNodeMask = hp.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = texture ? D3D12_RESOURCE_DIMENSION_TEXTURE2D : D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = w; rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
        rd.Format = texture ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_UNKNOWN; rd.SampleDesc.Count = 1; rd.Flags = flags;
        rd.Layout = texture ? D3D12_TEXTURE_LAYOUT_UNKNOWN : D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        hr(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(r)), "resource");
    };
    make(D3D12_HEAP_TYPE_DEFAULT, true, 2, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, &tex);
    make(D3D12_HEAP_TYPE_DEFAULT, true, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, &out);
    make(D3D12_HEAP_TYPE_UPLOAD, false, 256, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, &up);
    make(D3D12_HEAP_TYPE_READBACK, false, 256, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, &back);
    float* m = nullptr;
    hr(up->Map(0, nullptr, reinterpret_cast<void**>(&m)), "map");
    m[0] = 0.0f; m[1] = 1.0f;
    up->Unmap(0, nullptr);
    const auto copy = [&](ID3D12Resource* to, ID3D12Resource* from, UINT w, bool upload) {
        D3D12_TEXTURE_COPY_LOCATION t{}, b{};
        t.pResource = upload ? to : from; t.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        b.pResource = upload ? from : to; b.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; b.PlacedFootprint.Footprint = {DXGI_FORMAT_R32_FLOAT, w, 1, 1, 256};
        cmd->CopyTextureRegion(upload ? &t : &b, 0, 0, 0, upload ? &b : &t, nullptr);
    };
    const auto barrier = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER x{};
        x.Transition.pResource = r; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; x.Transition.StateBefore = a; x.Transition.StateAfter = b;
        cmd->ResourceBarrier(1, &x);
    };
    copy(tex, up, 2, true);
    barrier(tex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    dev->CreateShaderResourceView(tex, nullptr, srv->GetCPUDescriptorHandleForHeapStart());
    const D3D12_CPU_DESCRIPTOR_HANDLE target = rtv->GetCPUDescriptorHandleForHeapStart();
    dev->CreateRenderTargetView(out, nullptr, target);
    cmd->SetDescriptorHeaps(1, &srv);
    cmd->SetGraphicsRootSignature(root);
    cmd->SetGraphicsRootDescriptorTable(0, srv->GetGPUDescriptorHandleForHeapStart());
    cmd->SetPipelineState(pso);
    cmd->OMSetRenderTargets(1, &target, FALSE, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_VIEWPORT vp{0, 0, 1, 1, 0, 1}; const D3D12_RECT rect{0, 0, 1, 1};
    cmd->RSSetViewports(1, &vp); cmd->RSSetScissorRects(1, &rect);
    cmd->DrawInstanced(3, 1, 0, 0);
    barrier(out, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    copy(back, out, 1, false);
    hr(cmd->Close(), "close");
    ID3D12CommandList* lists[] = {cmd};
    queue->ExecuteCommandLists(1, lists);
    hr(queue->Signal(fence, 1), "signal");
    hr(fence->SetEventOnCompletion(1, nullptr), "wait");
    const float* r = nullptr;
    hr(back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<float**>(&r))), "map");
    return *r;
}

// One start of the game: `others` samplers of somebody else come before ours, then the renderer opens the library.
int start(const std::string& dir, const std::string& stamp, int others) {
    ID3D12Device* dev = make_device();
    for (int k = 0; k < others; ++k) root_with(dev, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_MIRROR, 0.25f * float(k + 1));
    gdl::pso::library().open(dev, dir, stamp);
    check(gdl::pso::library().active(), "the library did not open");
    const float v = draw(dev, root_with(dev, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 0));
    gdl::pso::library().save();
    const uint32_t hits = gdl::pso::counters().lib_hits.load();
    std::printf("  %d foreign samplers first: %s, lookup %.3f\n", others, hits ? "from the library" : "compiled", v);
    std::fflush(stdout);
    if (std::fabs(v - 0.5f) > 0.01f) { std::fprintf(stderr, "wrong sampler: %.3f, expected 0.500\n", v); return 2; }
    return hits ? 11 : 10;
}
int step(const std::string& exe, const std::string& dir, const char* stamp, int others) {
    std::string cmd = "\"" + exe + "\" --start \"" + dir + "\" " + stamp + " " + std::to_string(others);
    STARTUPINFOA si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    check(CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi), "could not start the next step");
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}
// A cached shader file is used only when it is whole (shader_disk_cache.h): the compiler's own files pass, a zeroed end (power loss),
// one wrong byte and a short file do not.
void cache_files() {
    for (int n = 1; n <= 12; ++n) {
        const std::string text = "cbuffer c : register(b0) { uint k; } static const float4 t[" + std::to_string(n + 1) + "] = {" + [&] {
            std::string r = "{0,1,2,3}"; for (int i = 0; i < n; ++i) r += ",{4,5,6," + std::to_string(i) + "}"; return r; }() + "}; float4 main() : SV_Target { return t[k]; }";
        ID3DBlob *code = nullptr, *error = nullptr;
        hr(D3DCompile(text.data(), text.size(), "test", nullptr, nullptr, "main", "ps_5_0", 0, 0, &code, &error), "shader");
        const std::string whole(static_cast<const char*>(code->GetBufferPointer()), code->GetBufferSize());
        code->Release();
        check(gdl::shader_cache_valid_dxbc(whole), "a whole shader file must be accepted");
        std::string bad = whole;
        std::fill(bad.begin() + bad.size() / 2, bad.end(), '\0');
        check(!gdl::shader_cache_valid_dxbc(bad), "a shader file with a zeroed end must be refused");
        bad = whole; bad[bad.size() - 5] ^= 1;
        check(!gdl::shader_cache_valid_dxbc(bad), "a shader file with a wrong byte must be refused");
        check(!gdl::shader_cache_valid_dxbc(whole.substr(0, whole.size() - 4)), "a short shader file must be refused");
    }
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc == 5 && std::strcmp(argv[1], "--start") == 0) return start(argv[2], argv[3], std::atoi(argv[4]));
    cache_files();
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const std::filesystem::path dir = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / ("gdl_pso_samplers_tests_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string d = dir.string();
    check(step(exe, d, "a", 0) == 10, "first start: compiled, right sampler");
    check(step(exe, d, "a", 0) == 11, "second start: from the library, right sampler");
    const int moved = step(exe, d, "a", 3);             // NVIDIA: refused and compiled again; elsewhere still good
    check(moved == 10 || moved == 11, "samplers of somebody else first: right sampler");
    check(step(exe, d, "a", 3) == 11, "the same order again: from the library");
    const int back = step(exe, d, "a", 0);
    check(back == 10 || back == 11, "back to the first order: right sampler");
    check(step(exe, d, "b", 0) == 11, "a new build starts from the other build's file");
    const int other = step(exe, d, "c", 5);
    check(other == 10 || other == 11, "a new build in another order: right sampler");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::cout << "pso sampler tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pso sampler tests: " << e.what() << "\n";
    return 1;
}
