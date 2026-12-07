// gdl_upscale_test: shared declarations.
// Standalone Direct3D 12 harness that renders an exported Gauntlet Dark Legacy
// scene and runs it through DLSS / FSR / XeSS / MSAA / supersampling.
#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

template <class T> struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com& o) : p(o.p) { if (p) p->AddRef(); }
    Com& operator=(const Com& o) { T* np = o.p; if (np) np->AddRef(); reset(); p = np; return *this; }   // np first: o may be *this
    ~Com() { reset(); }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T* operator->() const { return p; }
    T** operator&() { reset(); return &p; }
    operator T*() const { return p; }
    T* get() const { return p; }
};

void fatal(const char* fmt, ...);
void logf(const char* fmt, ...);
#define CHECK_HR(expr) do { HRESULT hr__ = (expr); if (FAILED(hr__)) fatal("%s failed: 0x%08lX (%s:%d)", #expr, (unsigned long)hr__, __FILE__, __LINE__); } while (0)

// Column-vector convention: clip = M * v. Stored row-major (m[row][col]).
struct Mat4 {
    float m[4][4];
    static Mat4 identity() { Mat4 r{}; for (int i = 0; i < 4; ++i) r.m[i][i] = 1.0f; return r; }
};
inline Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) {
        double s = 0; for (int k = 0; k < 4; ++k) s += (double)a.m[i][k] * b.m[k][j];
        r.m[i][j] = (float)s;
    }
    return r;
}
inline Mat4 transpose(const Mat4& a) { Mat4 r{}; for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) r.m[i][j] = a.m[j][i]; return r; }
Mat4 inverse(const Mat4& a);
struct Vec3 { float x, y, z; };
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// Everything an upscaler needs for one frame. This is the interface the port
// renderer has to satisfy (see docs/upscalers.md).
struct FrameInputs {
    ID3D12GraphicsCommandList* cmd = nullptr;
    ID3D12Resource* color = nullptr;    // render resolution, RGBA16F, display-referred (gamma) 0..1
    ID3D12Resource* depth = nullptr;    // render resolution, R32_TYPELESS (D32_FLOAT), reversed Z, infinite far
    ID3D12Resource* mvec = nullptr;     // render resolution, RG16F, pixels, previous minus current, +x right +y down
    ID3D12Resource* mask = nullptr;     // render resolution, R8, 0..1 coverage of blended surfaces (may be null)
    ID3D12Resource* output = nullptr;   // output resolution, RGBA16F
    D3D12_RESOURCE_STATES inputState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_STATES outputState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    uint32_t renderW = 0, renderH = 0, outW = 0, outH = 0;
    float jitterX = 0, jitterY = 0;     // pixels at render resolution; geometry was shifted by (+jx right, +jy down)
    Mat4 viewToClip;                    // no jitter
    Mat4 clipToPrevClip;                // no jitter
    Vec3 camPos, camRight, camUp, camFwd;
    float nearPlane = 1.0f, fovY = 1.0f, aspect = 1.0f;
    float frameTimeMs = 16.6f;
    float sharpness = 0.0f;
    bool useMask = false;
    bool particlesInMotion = false;     // particles wrote their vectors into mvec
    bool reset = false;
    uint32_t frameIndex = 0;
};

struct UpscalerInfo {
    std::string name;       // technique and version
    uint32_t renderW = 0, renderH = 0;
    int jitterPhases = 0;   // 0 = harness default
};

struct DeviceContext {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    LUID luid{};
    uint32_t vendorId = 0;
};

struct Upscaler {
    virtual ~Upscaler() = default;
    // mode: aa, q, b, p, up (and uq for XeSS)
    virtual bool init(const DeviceContext& dc, uint32_t outW, uint32_t outH, const std::string& mode, bool useMask, UpscalerInfo& info) = 0;
    virtual bool evaluate(const FrameInputs& in) = 0;
    virtual bool resizeTo(uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH) = 0;
    virtual void shutdown() = 0;
};

Upscaler* createDlssUpscaler();
Upscaler* createFsrUpscaler();
Upscaler* createXessUpscaler();
Upscaler* createCopyUpscaler();
bool particleVectorsWanted(const std::string& mode);    // per-technique rule of the module
void moduleSetup();                                     // log callback, DLL folder
void printAvailability(const LUID& luid, uint32_t vendorId);

// Global options shared with the backends.
struct Options {
    float jitterSignX = 1.0f, jitterSignY = 1.0f;   // multiplies the jitter handed to the module (sign experiments)
    int dlssPreset = 0;                             // 0 module default, else letter index (K = 11, L = 12, M = 13)
    bool verbose = false;
    bool allowUnsigned = false;                     // skip the signature check (development DLLs only)
    std::wstring dllDir;                            // folder with the vendor DLLs; empty = runtime_dlls beside the executable
    uint32_t forceRenderW = 0, forceRenderH = 0;    // render size override (0 = what the SDK recommends)
};
extern Options g_opt;

// --- Streamline session (DLSS, DLSS-G, Reflex) ---
namespace slx {
bool load(bool wantFrameGen);                    // slInit; call before any DXGI/D3D12 object exists
bool active();
HRESULT createFactory(IDXGIFactory6** out);      // through the interposer
HRESULT createDevice(IDXGIAdapter1* adapter, ID3D12Device** out);
// frame generation / reflex helpers
void beginFrame(uint32_t frameIndex);            // new frame token, reflex sleep, simulation start marker
void marker(int which);                          // PCL marker enum value
void enableReflex(bool lowLatency);              // Reflex mode (markers are sent either way)
bool setFrameGen(bool on, uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH);
void tagFrameGenInputs(const FrameInputs& in, ID3D12Resource* hudless, ID3D12Resource* ui, D3D12_RESOURCE_STATES hudState, D3D12_RESOURCE_STATES uiState);
void setConstants(const FrameInputs& in);
bool frameGenState(uint32_t& presented, uint32_t& status, uint64_t& vram);
void reflexReport();
void shutdown();
}

// --- FSR frame generation (swap chain replacement) ---
namespace fsrfg {
bool createSwapChain(const DeviceContext& dc, IDXGIFactory6* factory, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1& desc, IDXGISwapChain4** out);
bool init(const DeviceContext& dc, uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH, DXGI_FORMAT backBufferFormat);
void frame(const FrameInputs& in, ID3D12Resource* hudless, ID3D12Resource* ui, D3D12_RESOURCE_STATES uiState, bool enabled);
void shutdown();
void destroySwapChainContext();   // after the swap chain has been released
}

bool savePng(const wchar_t* path, const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t stride);
bool loadPng(const wchar_t* path, std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h);
