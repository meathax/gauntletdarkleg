// Pipeline library (scene_pso.h) on a software device: a second start finds every pipeline of the first one, also when two
// pipelines share their shader and state and differ only in the root signature (the scene's static samplers follow the
// anisotropic filtering option: six kinds).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "scene_pso.h"
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) { std::printf("FAILED: %s\n", what); ++failures; }
}
ID3D12RootSignature* root(ID3D12Device* device, unsigned constants) {
    D3D12_ROOT_PARAMETER p[2]{};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p[1].Constants.Num32BitValues = constants;
    D3D12_ROOT_SIGNATURE_DESC d{};
    d.NumParameters = 2; d.pParameters = p;
    ID3DBlob *blob = nullptr, *error = nullptr;
    ID3D12RootSignature* out = nullptr;
    if (SUCCEEDED(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) && blob)
        device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&out));
    if (blob) blob->Release();
    if (error) error->Release();
    return out;
}
}  // namespace

int main() {
    IDXGIFactory4* factory = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    ID3D12Device* device = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory))) ||
        FAILED(factory->EnumWarpAdapter(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter))) ||
        FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&device)))) {
        std::printf("pipeline library tests skipped: no software Direct3D 12 device\n");
        return 0;
    }
    const std::string folder = "pipeline_library_test_" + std::to_string(GetCurrentProcessId());
    std::filesystem::create_directories(folder);
    static const char text[] = "RWByteAddressBuffer o : register(u0); cbuffer C : register(b0) { uint v; }; [numthreads(1,1,1)] void main() { o.Store(0, v); }";
    ID3DBlob *code = nullptr, *errors = nullptr;
    expect(SUCCEEDED(D3DCompile(text, sizeof text - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, &errors)) && code, "shader compiles");
    constexpr int kinds = 6;
    ID3D12RootSignature* roots[kinds]{};
    for (int k = 0; k < kinds; ++k) { roots[k] = root(device, unsigned(k + 1)); expect(roots[k] != nullptr, "root signature"); }
    if (!failures) {
        for (int start = 0; start < 2; ++start) {
            gdl::pso::Library library;            // a start of the program
            library.open(device, folder, "test");
            if (!library.active()) { std::printf("pipeline library tests skipped: this device has no pipeline library\n"); break; }
            for (int pass = 0; pass < 2; ++pass)
                for (int k = 0; k < kinds; ++k) {
                    D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
                    d.pRootSignature = roots[k];
                    d.CS = {code->GetBufferPointer(), code->GetBufferSize()};
                    void* pipeline = nullptr;
                    bool hit = false;
                    const HRESULT hr = library.load_or_create(&d, gdl::pso::hash_desc(d, ""), "", &pipeline, hit);
                    expect(SUCCEEDED(hr) && pipeline, "pipeline created");
                    const bool wanted = start > 0 || pass > 0;
                    if (hit != wanted) std::printf("start %d, pass %d, root signature %d: %s\n", start, pass, k, hit ? "from the library" : "compiled");
                    expect(hit == wanted, "each pipeline is compiled once, then comes from the library");
                    if (pipeline) static_cast<ID3D12PipelineState*>(pipeline)->Release();
                }
            library.save();
        }
    }
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    if (!failures) std::printf("pipeline library tests passed\n");
    return failures ? 1 : 0;
}
