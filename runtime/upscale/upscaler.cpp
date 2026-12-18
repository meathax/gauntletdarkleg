// gdl::upscale: technique-independent part (DLL folder, signature check, enumeration, size tables,
// the copy implementation, the factory).
#include "internal.h"

#include <cmath>
#include <mutex>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <d3dcompiler.h>
#include "../shader_disk_cache.h"
#include "../scene_render/scene_pso.h"
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

namespace gdl::upscale {

namespace {
std::wstring g_dllFolder;
bool g_allowUnsigned = false;
LogCallback g_log = nullptr;
}

const char* techniqueName(Technique t) {
    switch (t) {
    case Technique::Dlss: return "DLSS";
    case Technique::Fsr: return "FSR";
    case Technique::Xess: return "XeSS";
    default: return "none";
    }
}

const char* qualityName(Quality q) {
    switch (q) {
    case Quality::NativeAA: return "native AA";
    case Quality::UltraQuality: return "ultra quality";
    case Quality::Quality: return "quality";
    case Quality::Balanced: return "balanced";
    case Quality::Performance: return "performance";
    default: return "ultra performance";
    }
}

// The Streamline start runs on a background thread while the presenter thread asks for the same folder: the lazy first
// fill must not race.
std::mutex g_dllFolderMutex;

void setDllFolder(const std::wstring& folder) { std::lock_guard lock(g_dllFolderMutex); g_dllFolder = folder; }

std::wstring dllFolder() {
    std::lock_guard lock(g_dllFolderMutex);
    if (g_dllFolder.empty()) {
        wchar_t exe[MAX_PATH * 4];
        const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        std::wstring dir(exe, n < std::size(exe) ? n : 0);
        size_t p = dir.find_last_of(L"\\/");
        g_dllFolder = (p == std::wstring::npos ? std::wstring(L".") : dir.substr(0, p)) + L"\\runtime_dlls";
    }
    return g_dllFolder;
}

void setAllowUnsignedDlls(bool allow) { g_allowUnsigned = allow; }
void setLogCallback(LogCallback cb) { g_log = cb; }

namespace detail {

void logMsg(int level, const char* fmt, ...) {
    if (!g_log) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_log(level, buf);
}

bool allowUnsigned() { return g_allowUnsigned; }
std::wstring dllPath(const wchar_t* name) { return dllFolder() + L"\\" + name; }
bool fileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string fileVersion(const std::wstring& path) {
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return {};
    std::vector<uint8_t> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info) return {};
    char buf[64];
    snprintf(buf, sizeof buf, "%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    return buf;
}

bool verifySigner(const std::wstring& path, const wchar_t* signerContains, std::string* reason) {
    if (g_allowUnsigned) return true;
    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof file;
    file.pcwszFilePath = path.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof data;
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;       // no network access for the check
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    bool ok = status == ERROR_SUCCESS;
    std::wstring signer;
    if (ok) {
        if (CRYPT_PROVIDER_DATA* prov = WTHelperProvDataFromStateData(data.hWVTStateData)) {
            if (CRYPT_PROVIDER_SGNR* sgnr = WTHelperGetProvSignerFromChain(prov, 0, FALSE, 0)) {
                if (CRYPT_PROVIDER_CERT* cert = WTHelperGetProvCertFromChain(sgnr, 0)) {
                    wchar_t name[256] = {};
                    CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
                    signer = name;
                }
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    if (!ok) {
        if (reason) { char b[96]; snprintf(b, sizeof b, "the file has no valid Authenticode signature (status 0x%08lX)", (unsigned long)status); *reason = b; }
        return false;
    }
    if (signerContains && signer.find(signerContains) == std::wstring::npos) {
        if (reason) *reason = "the file is signed by someone other than the expected vendor";
        return false;
    }
    return true;
}

HMODULE loadVendorDll(const wchar_t* name, const wchar_t* signerContains, std::string* reason) {
    std::wstring path = dllPath(name);
    if (!fileExists(path)) {
        if (reason) { std::string n; for (const wchar_t* c = name; *c; ++c) n.push_back((char)*c); *reason = n + " is not in the runtime_dlls folder"; }
        return nullptr;
    }
    if (!verifySigner(path, signerContains, reason)) return nullptr;
    HMODULE m = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m && reason) { char b[64]; snprintf(b, sizeof b, "LoadLibrary failed (error %lu)", GetLastError()); *reason = b; }
    return m;
}

void transpose4(const float* m, float* out) {
    float t[16];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) t[i * 4 + j] = m[j * 4 + i];
    memcpy(out, t, sizeof t);
}

bool inverse4(const float* a, float* out) {
    double m[4][8];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { m[i][j] = a[i * 4 + j]; m[i][j + 4] = (i == j) ? 1.0 : 0.0; }
    for (int c = 0; c < 4; ++c) {
        int piv = c;
        for (int r = c + 1; r < 4; ++r) if (std::fabs(m[r][c]) > std::fabs(m[piv][c])) piv = r;
        if (!(std::fabs(m[piv][c]) >= 1e-30)) return false;      // also NaN
        if (piv != c) for (int j = 0; j < 8; ++j) std::swap(m[c][j], m[piv][j]);
        double d = m[c][c];
        for (int j = 0; j < 8; ++j) m[c][j] /= d;
        for (int r = 0; r < 4; ++r) if (r != c) {
            double f = m[r][c];
            if (f != 0.0) for (int j = 0; j < 8; ++j) m[r][j] -= f * m[c][j];
        }
    }
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) out[i * 4 + j] = (float)m[i][j + 4];
    return true;
}

// ---------------------------------------------------------------- copy implementation
namespace {

const char* kCopyHlsl = R"HLSL(
Texture2D gSrc : register(t0);
RWTexture2D<float4> gDst : register(u0);
SamplerState gLinear : register(s0);
cbuffer C : register(b0) { float2 gInvDst; };
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    gDst[id.xy] = gSrc.SampleLevel(gLinear, (float2(id.xy) + 0.5) * gInvDst, 0);
}
)HLSL";

template <class T> void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

struct NullUpscaler : Upscaler {
    ID3D12Device* device = nullptr;
    ID3D12RootSignature* rs = nullptr;
    ID3D12PipelineState* pso = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;
    UINT inc = 0;
    // Descriptor pairs are rewritten per call while earlier command lists may still be executing (their input may be another
    // texture each frame): a ring deeper than the presenter's frames in flight keeps each list's pair untouched.
    static constexpr UINT kRing = 8;
    UINT ringIndex = 0;

    ~NullUpscaler() override { release(rs); release(pso); release(heap); }

    bool init(const CreateParams& p, std::string* error) {
        device = p.device;
        technique_ = Technique::None;
        quality_ = Quality::NativeAA;
        outW_ = p.outW; outH_ = p.outH;
        renderW_ = p.renderW ? p.renderW : p.outW;
        renderH_ = p.renderH ? p.renderH : p.outH;
        description_ = "no upscaler (bilinear copy)";
        ID3DBlob* code = nullptr; ID3DBlob* err = nullptr;
        std::string cpath;
        {
            std::error_code ec;
            const wchar_t* root = _wgetenv(L"GDL_DATA_ROOT");
            if (!root || !*root) root = _wgetenv(L"RECOMPLAUNCHER_DATA");
            std::filesystem::path dir = (root && *root)
                ? (std::filesystem::path(root) / "cache" / "upscale")
                : (std::filesystem::temp_directory_path(ec) / "gdl_upscale_shaders");
            if (!ec) {
                std::filesystem::create_directories(dir, ec);
                if (!ec) {
                    uint64_t h = 1469598103934665603ull;
                    const size_t n = strlen(kCopyHlsl);
                    for (size_t i = 0; i < n; ++i) { h ^= static_cast<uint8_t>(kCopyHlsl[i]); h *= 1099511628211ull; }
                    char nm[96];
                    snprintf(nm, sizeof nm, "/null_copy_%016llx.cso", static_cast<unsigned long long>(h));
                    const auto u8 = dir.u8string();
                    cpath.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
                    cpath += nm;
                    std::string bytes;
                    if (gdl::shader_cache_read(cpath, bytes) && gdl::shader_cache_valid_dxbc(bytes) &&
                        SUCCEEDED(D3DCreateBlob(bytes.size(), &code))) {
                        memcpy(code->GetBufferPointer(), bytes.data(), bytes.size());
                    }
                }
            }
        }
        if (!code) {
            if (FAILED(D3DCompile(kCopyHlsl, strlen(kCopyHlsl), "copy", nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, &err))) {
                if (error) *error = "copy shader did not compile";
                release(err);
                return false;
            }
            if (!cpath.empty()) gdl::shader_cache_store(cpath, code->GetBufferPointer(), code->GetBufferSize());
        }
        D3D12_DESCRIPTOR_RANGE r[2]{};
        r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[0].NumDescriptors = 1;
        r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; r[1].NumDescriptors = 1;
        D3D12_ROOT_PARAMETER prm[3]{};
        prm[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; prm[0].Constants.Num32BitValues = 2;
        prm[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; prm[1].DescriptorTable.NumDescriptorRanges = 1; prm[1].DescriptorTable.pDescriptorRanges = &r[0];
        prm[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; prm[2].DescriptorTable.NumDescriptorRanges = 1; prm[2].DescriptorTable.pDescriptorRanges = &r[1];
        D3D12_STATIC_SAMPLER_DESC s{};
        s.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        D3D12_ROOT_SIGNATURE_DESC d{};
        d.NumParameters = 3; d.pParameters = prm; d.NumStaticSamplers = 1; d.pStaticSamplers = &s;
        ID3DBlob* blob = nullptr;
        bool ok = SUCCEEDED(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)) &&
                  SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&rs)));
        if (ok) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = rs;
            pd.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            ok = SUCCEEDED(gdl::pso::create_compute(device, &pd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)));
        }
        if (ok) {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = 2 * kRing; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            ok = SUCCEEDED(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&heap)));
            inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }
        release(code); release(blob); release(err);
        if (!ok && error) *error = "copy pipeline creation failed";
        return ok;
    }

    bool evaluate(ID3D12GraphicsCommandList* cmd, const Resources& res, const FrameData&) override {
        if (!res.colour || !res.output) return false;
        const UINT pair = ringIndex; ringIndex = (ringIndex + 1) % kRing;
        D3D12_CPU_DESCRIPTOR_HANDLE c = heap->GetCPUDescriptorHandleForHeapStart();
        c.ptr += (SIZE_T)pair * 2 * inc;
        D3D12_RESOURCE_DESC sd = res.colour->GetDesc();
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = sd.Format; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(res.colour, &sv, c);
        c.ptr += inc;
        device->CreateUnorderedAccessView(res.output, nullptr, nullptr, c);
        D3D12_GPU_DESCRIPTOR_HANDLE g = heap->GetGPUDescriptorHandleForHeapStart();
        g.ptr += (UINT64)pair * 2 * inc;
        cmd->SetDescriptorHeaps(1, &heap);
        cmd->SetComputeRootSignature(rs);
        cmd->SetPipelineState(pso);
        float inv[2] = {1.0f / (float)outW_, 1.0f / (float)outH_};
        cmd->SetComputeRoot32BitConstants(0, 2, inv, 0);
        cmd->SetComputeRootDescriptorTable(1, g);
        g.ptr += inc;
        cmd->SetComputeRootDescriptorTable(2, g);
        cmd->Dispatch((outW_ + 7) / 8, (outH_ + 7) / 8, 1);
        return true;
    }

    bool resize(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) override {
        outW_ = ow; outH_ = oh;
        renderW_ = rw ? rw : ow; renderH_ = rh ? rh : oh;
        return true;
    }
};

} // namespace

std::unique_ptr<Upscaler> createNull(const CreateParams& p, std::string* error) {
    auto u = std::make_unique<NullUpscaler>();
    if (!u->init(p, error)) return nullptr;
    return u;
}

} // namespace detail

// ---------------------------------------------------------------- tables and enumeration
void recommendedRenderSize(Technique t, Quality q, uint32_t outW, uint32_t outH, uint32_t& renderW, uint32_t& renderH) {
    double ratio = 1.0;
    if (t == Technique::Dlss) {
        switch (q) { case Quality::NativeAA: ratio = 1.0; break; case Quality::UltraQuality: case Quality::Quality: ratio = 1.5; break;
                     case Quality::Balanced: ratio = 1.0 / 0.58; break; case Quality::Performance: ratio = 2.0; break; default: ratio = 3.0; }
    } else if (t == Technique::Fsr) {
        switch (q) { case Quality::NativeAA: ratio = 1.0; break; case Quality::UltraQuality: case Quality::Quality: ratio = 1.5; break;
                     case Quality::Balanced: ratio = 1.7; break; case Quality::Performance: ratio = 2.0; break; default: ratio = 3.0; }
    } else if (t == Technique::Xess) {
        switch (q) { case Quality::NativeAA: ratio = 1.0; break; case Quality::UltraQuality: ratio = 1.5; break; case Quality::Quality: ratio = 1.7; break;
                     case Quality::Balanced: ratio = 2.0; break; case Quality::Performance: ratio = 2.3; break; default: ratio = 3.0; }
    }
    // FSR truncates, DLSS and XeSS round (matches the SDK answers at 3840x2160 except XeSS performance height, off by one)
    double bias = t == Technique::Fsr ? 0.0 : 0.5;
    renderW = (uint32_t)((double)outW / ratio + bias);
    renderH = (uint32_t)((double)outH / ratio + bias);
    if (renderW < 1) renderW = 1;
    if (renderH < 1) renderH = 1;
}

int jitterPhaseCount(uint32_t renderW, uint32_t outW) {
    if (!renderW) return 8;
    double r = (double)outW / (double)renderW;
    int n = (int)(8.0 * r * r + 0.5);
    return n < 8 ? 8 : n;
}

float recommendedMipBias(uint32_t renderW, uint32_t outW) {
    if (!renderW || !outW || renderW >= outW) return 0.0f;
    return (float)std::log2((double)renderW / (double)outW);
}

InputPolicy inputPolicy(Technique t, Quality q) {
    // Measured on the port's content, docs/upscalers.md section 5.
    InputPolicy p;
    switch (t) {
    // DLSS: particle vectors gain 0.7 dB with preset K but lose 0.4 to 0.6 dB with presets M and L (the
    // module default for DLAA), so they stay off for every technique.
    case Technique::Dlss: p.particleMotionVectors = false; p.reactiveMask = false; p.suggestedSharpness = 0.0f; break;
    case Technique::Fsr: p.particleMotionVectors = false; p.reactiveMask = true; p.suggestedSharpness = q == Quality::NativeAA ? 0.0f : 0.4f; break;
    case Technique::Xess: p.particleMotionVectors = false; p.reactiveMask = false; p.suggestedSharpness = q == Quality::NativeAA ? 0.0f : 0.4f; break;
    default: break;
    }
    return p;
}

std::vector<Availability> enumerate(const _LUID& adapterLuid, uint32_t vendorId) {
    std::vector<Availability> out;
    Availability none;
    none.technique = Technique::None; none.available = true;
    out.push_back(none);

    Availability dlss;
    dlss.technique = Technique::Dlss;
    detail::dlssAvailability(adapterLuid, vendorId, dlss);
    out.push_back(dlss);

    struct Simple { Technique t; const wchar_t* dll; const wchar_t* signer; };
    const Simple simple[] = {{Technique::Fsr, L"amd_fidelityfx_dx12.dll", L"Advanced Micro Devices"}, {Technique::Xess, L"libxess.dll", L"Intel"}};
    for (const Simple& s : simple) {
        Availability a;
        a.technique = s.t;
        std::wstring path = detail::dllPath(s.dll);
        if (!detail::fileExists(path)) {
            std::string n; for (const wchar_t* c = s.dll; *c; ++c) n.push_back((char)*c);
            a.reason = n + " is not in the runtime_dlls folder";
        } else {
            a.version = detail::fileVersion(path);
            a.available = detail::verifySigner(path, s.signer, &a.reason);
        }
        out.push_back(a);
    }
    return out;
}

std::unique_ptr<Upscaler> Upscaler::create(const CreateParams& params, std::string* error) {
    if (!params.device || !params.outW || !params.outH) { if (error) *error = "device and output size are required"; return nullptr; }
    const CreateParams& p = params;     // render size 0: the back-end asks its SDK
    switch (p.technique) {
    case Technique::Dlss: return detail::createDlss(p, error);
    case Technique::Fsr: return detail::createFsr(p, error);
    case Technique::Xess: return detail::createXess(p, error);
    default: return detail::createNull(p, error);
    }
}

} // namespace gdl::upscale
