// gdl::upscale: NVIDIA Streamline session (sl_device.h) and the DLSS / DLAA back-end.
// sl.interposer.dll is loaded at run time; the Streamline entry points declared in sl_core_api.h are
// defined here as trampolines to GetProcAddress, so no MSVC import library is linked.
#include "sl_device.h"
#include "internal.h"

#include <cstdio>
#include <atomic>
#include <cstring>

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_g.h>
#include <sl_dlss_d.h>
#include <sl_reflex.h>
#include <sl_pcl.h>

static HMODULE g_slMod = nullptr;

// Looked up on every call (not cached in a static): a static would keep a null forever when the first call comes
// before init(), and would dangle after init() frees the module on a failed slInit.
#define SL_TRAMPOLINE(name, fail) \
    const auto fn = g_slMod ? reinterpret_cast<decltype(&name)>(reinterpret_cast<void*>(GetProcAddress(g_slMod, #name))) : nullptr; \
    if (!fn) return fail

extern "C" {
sl::Result slInit(const sl::Preferences& pref, uint64_t sdkVersion) { SL_TRAMPOLINE(slInit, sl::Result::eErrorNotInitialized); return fn(pref, sdkVersion); }
sl::Result slShutdown() { SL_TRAMPOLINE(slShutdown, sl::Result::eErrorNotInitialized); return fn(); }
sl::Result slIsFeatureSupported(sl::Feature feature, const sl::AdapterInfo& adapterInfo) { SL_TRAMPOLINE(slIsFeatureSupported, sl::Result::eErrorNotInitialized); return fn(feature, adapterInfo); }
sl::Result slSetTagForFrame(const sl::FrameToken& frame, const sl::ViewportHandle& viewport, const sl::ResourceTag* resources, uint32_t numResources, sl::CommandBuffer* cmdBuffer) { SL_TRAMPOLINE(slSetTagForFrame, sl::Result::eErrorNotInitialized); return fn(frame, viewport, resources, numResources, cmdBuffer); }
sl::Result slSetConstants(const sl::Constants& values, const sl::FrameToken& frame, const sl::ViewportHandle& viewport) { SL_TRAMPOLINE(slSetConstants, sl::Result::eErrorNotInitialized); return fn(values, frame, viewport); }
sl::Result slGetFeatureVersion(sl::Feature feature, sl::FeatureVersion& version) { SL_TRAMPOLINE(slGetFeatureVersion, sl::Result::eErrorNotInitialized); return fn(feature, version); }
sl::Result slEvaluateFeature(sl::Feature feature, const sl::FrameToken& frame, const sl::BaseStructure** inputs, uint32_t numInputs, sl::CommandBuffer* cmdBuffer) { SL_TRAMPOLINE(slEvaluateFeature, sl::Result::eErrorNotInitialized); return fn(feature, frame, inputs, numInputs, cmdBuffer); }
sl::Result slGetFeatureFunction(sl::Feature feature, const char* functionName, void*& function) { SL_TRAMPOLINE(slGetFeatureFunction, sl::Result::eErrorNotInitialized); return fn(feature, functionName, function); }
sl::Result slGetNewFrameToken(sl::FrameToken*& token, const uint32_t* frameIndex) { SL_TRAMPOLINE(slGetNewFrameToken, sl::Result::eErrorNotInitialized); return fn(token, frameIndex); }
sl::Result slSetD3DDevice(void* d3dDevice) { SL_TRAMPOLINE(slSetD3DDevice, sl::Result::eErrorNotInitialized); return fn(d3dDevice); }
sl::Result slFreeResources(sl::Feature feature, const sl::ViewportHandle& viewport) { SL_TRAMPOLINE(slFreeResources, sl::Result::eErrorNotInitialized); return fn(feature, viewport); }
sl::Result slUpgradeInterface(void** baseInterface) { SL_TRAMPOLINE(slUpgradeInterface, sl::Result::eErrorNotInitialized); return fn(baseInterface); }
}

namespace gdl::upscale {

namespace {

using detail::logMsg;

const sl::ViewportHandle kViewport{0};
sl::FrameToken* g_token = nullptr;
uint32_t g_tokenFrame = 0xFFFFFFFFu;
uint32_t g_constantsFrame = 0xFFFFFFFFu;
// The flags below are atomic too: the deferred starter thread writes them and the presenter thread reads some
// (g_slStarted, g_rrLoaded) without first seeing g_initialised.
std::atomic<bool> g_rrLoaded{false};   // Streamline was started with DLSS Ray Reconstruction (sl.dlss_d)
// g_initialised: Streamline usable (device set). Atomic: with manual hooking a worker thread sets it while the
// presenter thread already polls it; everything else below is written before it becomes true.
std::atomic<bool> g_initialised{false};
std::atomic<bool> g_frameGenLoaded{false}, g_reflexOn{false}, g_deviceSet{false}, g_frameGenOn{false};
std::atomic<bool> g_reflexLoaded{false};   // sl.reflex and sl.pcl loaded (with DLSS-G, or alone for a manual-hooking start)
std::atomic<bool> g_slStarted{false}, g_manual{false};   // slInit done; manual hooking (device-first start)
std::atomic<uint32_t> g_generation{0};
std::atomic<bool> g_startPending{false};
uint32_t g_maxGenerated = 0;
std::wstring g_pluginDir, g_logDir;

void slLog(sl::LogType type, const char* msg) {
    logMsg(type == sl::LogType::eError ? 2 : type == sl::LogType::eWarn ? 1 : 0, "[Streamline] %s", msg);
}

sl::float4x4 toSl(const float* m) {
    // module: column vectors, clip = M * v, row-major storage. Streamline: row vectors. Hence the transpose.
    sl::float4x4 r;
    for (int i = 0; i < 4; ++i) r.setRow(i, sl::float4(m[0 * 4 + i], m[1 * 4 + i], m[2 * 4 + i], m[3 * 4 + i]));
    return r;
}

const char* resultText(sl::Result r) {
    switch (r) {
    case sl::Result::eOk: return "";
    case sl::Result::eErrorOSOutOfDate: return "Windows is too old for this feature";
    case sl::Result::eErrorDriverOutOfDate: return "the NVIDIA driver is too old for this feature";
    case sl::Result::eErrorNoSupportedAdapterFound: return "this GPU does not support the feature";
    case sl::Result::eErrorAdapterNotSupported: return "this GPU does not support the feature";
    case sl::Result::eErrorOSDisabledHWS: return "hardware-accelerated GPU scheduling is switched off in Windows";
    case sl::Result::eErrorMissingOrInvalidAPI: return "the Streamline plug-in for this feature is missing";
    case sl::Result::eErrorFeatureMissing: return "the feature DLL is missing from the runtime_dlls folder";
    case sl::Result::eErrorFeatureNotSupported: return "the feature is not supported on this system";
    case sl::Result::eErrorNotInitialized: return "Streamline is not initialised";
    default: return "Streamline reported an error (see the log)";
    }
}

bool featureSupported(sl::Feature f, const LUID& luid, std::string& reason) {
    if (!g_initialised) { reason = g_slStarted ? "Streamline is still starting" : "Streamline was not started before the device was created"; return false; }
    sl::AdapterInfo ai{};
    LUID l = luid;
    ai.deviceLUID = reinterpret_cast<uint8_t*>(&l);
    ai.deviceLUIDSizeInBytes = sizeof(LUID);
    sl::Result r = slIsFeatureSupported(f, ai);
    if (r == sl::Result::eOk) return true;
    char b[160];
    snprintf(b, sizeof b, "%s (Streamline result %d)", resultText(r), (int)r);
    reason = b;
    return false;
}

void ensureToken(uint32_t frameIndex) {
    if (g_token && g_tokenFrame == frameIndex) return;
    sl::Result r = slGetNewFrameToken(g_token, &frameIndex);
    if (r != sl::Result::eOk) logMsg(2, "slGetNewFrameToken: %d", (int)r);
    g_tokenFrame = frameIndex;
}

} // namespace

namespace detail {

bool verifyStreamlineSignature(const std::wstring& path, std::string* reason) {
    // sl_security.h (sl::security::verifyEmbeddedSignature) needs WINTRUST_SIGNATURE_SETTINGS, which the
    // mingw-w64 wintrust.h does not declare, so it cannot be compiled with this toolchain. The check
    // here is the same WinVerifyTrust embedded-signature verification plus a test of the signer name.
    return verifySigner(path, L"NVIDIA Corporation", reason);
}

void dlssAvailability(const LUID& luid, uint32_t vendorId, Availability& a) {
    std::wstring path = dllPath(L"sl.interposer.dll");
    if (vendorId != 0x10DE) { a.reason = "DLSS needs an NVIDIA RTX GPU"; return; }
    if (!fileExists(path)) { a.reason = "sl.interposer.dll is not in the runtime_dlls folder"; return; }
    a.version = fileVersion(path);
    if (!fileExists(dllPath(L"nvngx_dlss.dll")) || !fileExists(dllPath(L"sl.dlss.dll")) || !fileExists(dllPath(L"sl.common.dll"))) {
        a.reason = "sl.common.dll, sl.dlss.dll or nvngx_dlss.dll is not in the runtime_dlls folder";
        return;
    }
    a.available = featureSupported(sl::kFeatureDLSS, luid, a.reason);
}

} // namespace detail

bool rayReconstructionAvailable(const LUID& adapterLuid, std::string* reason) {
    if (!g_initialised) { if (reason) *reason = "Streamline is not running"; return false; }
    if (!g_rrLoaded) { if (reason) *reason = "sl.dlss_d.dll or nvngx_dlssd.dll is not in the runtime_dlls folder"; return false; }
    std::string why;
    if (!featureSupported(sl::kFeatureDLSS_RR, adapterLuid, why)) { if (reason) *reason = why; return false; }
    if (reason) reason->clear();
    return true;
}

namespace streamline {

bool active() { return g_initialised; }

bool init(const InitParams& params, std::string* error) {
    if (g_initialised || g_slStarted) return true;
    g_pluginDir = dllFolder();
    std::wstring dll = detail::dllPath(L"sl.interposer.dll");
    std::string reason;
    if (!detail::fileExists(dll)) { if (error) *error = "sl.interposer.dll is not in the runtime_dlls folder"; return false; }
    if (!detail::verifyStreamlineSignature(dll, &reason)) { if (error) *error = "sl.interposer.dll: " + reason; return false; }
    g_slMod = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_slMod) { if (error) *error = "sl.interposer.dll could not be loaded"; return false; }
    // DLSS Ray Reconstruction (the denoiser of the ray-traced lighting, docs/raytracing.md) is loaded when its two
    // DLLs are in the folder; it is listed last so that the lists without it are prefixes.
    // Order kept from the fixed lists this replaced: DLSS, [DLSS-G], [Reflex, PCL], [Ray Reconstruction].
    const bool frameGeneration = params.frameGeneration && !params.manualHooking;
    const bool reflex = frameGeneration || params.reflex;
    static sl::Feature features[5];
    uint32_t numFeatures = 0;
    features[numFeatures++] = sl::kFeatureDLSS;
    if (frameGeneration) features[numFeatures++] = sl::kFeatureDLSS_G;
    if (reflex) { features[numFeatures++] = sl::kFeatureReflex; features[numFeatures++] = sl::kFeaturePCL; }
    const bool withRr = detail::fileExists(detail::dllPath(L"sl.dlss_d.dll")) && detail::fileExists(detail::dllPath(L"nvngx_dlssd.dll"));
    static const wchar_t* paths[1];
    paths[0] = g_pluginDir.c_str();
    if (params.logFolder) g_logDir = params.logFolder;
    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = params.verboseLog ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
    pref.pathsToPlugins = paths;
    pref.numPathsToPlugins = 1;
    pref.pathToLogsAndData = params.logFolder ? g_logDir.c_str() : nullptr;
    pref.logMessageCallback = slLog;
    // No over-the-air updates: nothing is downloaded behind the user's back.
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    if (params.manualHooking) pref.flags = pref.flags | sl::PreferenceFlags::eUseManualHooking;
    if (withRr) features[numFeatures++] = sl::kFeatureDLSS_RR;
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = numFeatures;
    pref.applicationId = 0;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = params.engineVersion;
    pref.projectId = params.projectId;
    pref.renderAPI = sl::RenderAPI::eD3D12;
    sl::Result r = slInit(pref, sl::kSDKVersion);
    if (r != sl::Result::eOk) {
        if (error) { char b[64]; snprintf(b, sizeof b, "slInit failed (%d)", (int)r); *error = b; }
        FreeLibrary(g_slMod);
        g_slMod = nullptr;
        return false;
    }
    g_frameGenLoaded = frameGeneration;
    g_reflexLoaded = reflex;
    g_rrLoaded = withRr;
    g_manual = params.manualHooking;
    g_slStarted = true;
    if (!g_manual) { g_initialised = true; g_generation.fetch_add(1); }    // the device made through the interposer sets it
    logMsg(0, "Streamline %d.%d.%d initialised%s", SL_VERSION_MAJOR, SL_VERSION_MINOR, SL_VERSION_PATCH, g_manual ? " (manual hooking)" : "");
    return true;
}

bool attachDevice(ID3D12Device* device, std::string* error) {
    if (g_initialised) return true;
    if (!g_slStarted || !g_manual) { if (error) *error = "Streamline was not started for a device-first start"; return false; }
    const sl::Result r = slSetD3DDevice(device);
    if (r != sl::Result::eOk) {
        if (error) { char b[96]; snprintf(b, sizeof b, "slSetD3DDevice failed: %s (%d)", resultText(r), (int)r); *error = b; }
        return false;
    }
    g_deviceSet = true;
    g_initialised = true;            // last: publishes everything above to the presenter thread
    g_generation.fetch_add(1);
    return true;
}

uint32_t generation() { return g_generation.load(); }
void setStartPending(bool pending) { g_startPending.store(pending); }
bool startPending() { return g_startPending.load(); }

HRESULT createSwapChainManual(IDXGIFactory2* factory, ID3D12CommandQueue* queue, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc,
                              IDXGISwapChain1** chain) {
    if (!g_initialised || !g_manual) return E_FAIL;
    // The proxy takes over the reference added here; on failure the pointer is still the native factory.
    void* proxy = factory;
    factory->AddRef();
    const sl::Result r = slUpgradeInterface(&proxy);
    if (r != sl::Result::eOk) { factory->Release(); logMsg(2, "slUpgradeInterface (factory): %d", (int)r); return E_FAIL; }
    const HRESULT hr = static_cast<IDXGIFactory2*>(proxy)->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, chain);
    static_cast<IDXGIFactory2*>(proxy)->Release();
    return hr;
}

HRESULT createFactory(UINT flags, REFIID riid, void** factory) {
    if (g_initialised && !g_manual) {
        typedef HRESULT(WINAPI* Fn)(UINT, REFIID, void**);
        Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(g_slMod, "CreateDXGIFactory2")));
        if (fn) return fn(flags, riid, factory);
    }
    return CreateDXGIFactory2(flags, riid, factory);
}

HRESULT createDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** device) {
    if (g_initialised && !g_manual) {
        typedef HRESULT(WINAPI* Fn)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
        Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(g_slMod, "D3D12CreateDevice")));
        if (fn) {
            HRESULT hr = fn(adapter, level, riid, device);
            if (SUCCEEDED(hr) && device && *device) {
                // Must follow device creation directly, before the device is used for anything else.
                sl::Result r = slSetD3DDevice(*device);
                if (r != sl::Result::eOk) logMsg(2, "slSetD3DDevice: %d", (int)r);
                g_deviceSet = r == sl::Result::eOk;
            }
            return hr;
        }
    }
    return D3D12CreateDevice(adapter, level, riid, device);
}

Support support(const LUID& adapterLuid) {
    Support s;
    s.dlss = featureSupported(sl::kFeatureDLSS, adapterLuid, s.dlssReason);
    if (g_initialised && !g_frameGenLoaded) {
        s.frameGenerationReason = "Streamline was started without the frame generation features";
        if (g_reflexLoaded) s.reflex = featureSupported(sl::kFeatureReflex, adapterLuid, s.reflexReason);
        else s.reflexReason = s.frameGenerationReason;
    } else {
        s.frameGeneration = featureSupported(sl::kFeatureDLSS_G, adapterLuid, s.frameGenerationReason);
        s.reflex = featureSupported(sl::kFeatureReflex, adapterLuid, s.reflexReason);
    }
    s.maxGeneratedFrames = g_maxGenerated;
    return s;
}

void beginFrame(uint32_t frameIndex) {
    if (!g_initialised) return;
    ensureToken(frameIndex);
    if (g_reflexOn && g_token) {
        slReflexSleep(*g_token);
        slPCLSetMarker(sl::PCLMarker::eSimulationStart, *g_token);
    }
}

void marker(Marker m) {
    if (!g_initialised || !g_reflexOn || !g_token || m == Marker::SimulationStart) return;
    slPCLSetMarker(static_cast<sl::PCLMarker>(static_cast<int>(m)), *g_token);
}

void setConstants(const FrameData& f, uint32_t renderW, uint32_t renderH) {
    if (!g_initialised) return;
    ensureToken(f.frameIndex);
    if (!g_token || g_constantsFrame == f.frameIndex) return;
    g_constantsFrame = f.frameIndex;
    float inv[16], invPrev[16], ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (!detail::inverse4(f.viewToClip, inv)) memcpy(inv, ident, sizeof inv);
    if (!detail::inverse4(f.clipToPrevClip, invPrev)) memcpy(invPrev, ident, sizeof invPrev);
    sl::Constants c{};
    c.cameraViewToClip = toSl(f.viewToClip);
    c.clipToCameraView = toSl(inv);
    c.clipToLensClip = toSl(ident);
    c.clipToPrevClip = toSl(f.clipToPrevClip);
    c.prevClipToClip = toSl(invPrev);
    c.jitterOffset = sl::float2(f.jitterX, f.jitterY);
    c.mvecScale = sl::float2(1.0f / (float)renderW, 1.0f / (float)renderH);     // vectors are in render pixels
    c.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    c.cameraPos = sl::float3(f.cameraPos[0], f.cameraPos[1], f.cameraPos[2]);
    c.cameraUp = sl::float3(f.cameraUp[0], f.cameraUp[1], f.cameraUp[2]);
    c.cameraRight = sl::float3(f.cameraRight[0], f.cameraRight[1], f.cameraRight[2]);
    c.cameraFwd = sl::float3(f.cameraForward[0], f.cameraForward[1], f.cameraForward[2]);
    c.cameraNear = f.nearPlane;
    c.cameraFar = 100000.0f;        // the projection has an infinite far plane; Streamline wants a finite number
    c.cameraFOV = f.fovY;
    c.cameraAspectRatio = f.aspect;
    c.motionVectorsInvalidValue = 0.0f;
    c.depthInverted = sl::Boolean::eTrue;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.reset = f.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.orthographicProjection = sl::Boolean::eFalse;
    c.motionVectorsDilated = sl::Boolean::eFalse;
    c.motionVectorsJittered = sl::Boolean::eFalse;
    sl::Result r = slSetConstants(c, *g_token, kViewport);
    if (r != sl::Result::eOk) logMsg(2, "slSetConstants: %d", (int)r);
}

bool setReflex(int mode, uint32_t frameLimitUs) {
    if (!g_initialised || !g_reflexLoaded) return false;
    sl::ReflexOptions ro{};
    ro.mode = mode == 2 ? sl::ReflexMode::eLowLatencyWithBoost : mode == 1 ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eOff;
    ro.frameLimitUs = frameLimitUs;
    sl::Result r = slReflexSetOptions(ro);
    if (r != sl::Result::eOk) { logMsg(2, "slReflexSetOptions: %d", (int)r); return false; }
    g_reflexOn = true;      // markers and sleep are issued in every mode
    return true;
}

bool setFrameGeneration(bool on, const FrameGenerationParams& p) {
    if (!g_initialised || !g_frameGenLoaded) return false;
    if (on && !g_reflexOn && !setReflex(1)) return false;
    sl::DLSSGOptions o{};
    o.mode = on ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    o.numFramesToGenerate = 1;
    o.numBackBuffers = p.backBufferCount;
    o.mvecDepthWidth = p.renderW; o.mvecDepthHeight = p.renderH;
    o.colorWidth = p.outW; o.colorHeight = p.outH;
    o.colorBufferFormat = p.backBufferFormat;
    o.mvecBufferFormat = p.motionFormat;
    o.depthBufferFormat = p.depthFormat;
    o.hudLessBufferFormat = p.hudlessFormat;
    o.uiBufferFormat = p.uiFormat;
    sl::Result r = slDLSSGSetOptions(kViewport, o);
    if (r != sl::Result::eOk) { logMsg(2, "slDLSSGSetOptions(%d): %d", (int)on, (int)r); return false; }
    g_frameGenOn = on;
    return true;
}

void tagFrameGenerationInputs(ID3D12GraphicsCommandList* cmd, const FrameGenerationInputs& in) {
    if (!g_initialised || !g_token || !g_frameGenOn) return;
    sl::Resource depth{sl::ResourceType::eTex2d, in.depth, nullptr, nullptr, (uint32_t)in.depthMotionState};
    sl::Resource mvec{sl::ResourceType::eTex2d, in.motion, nullptr, nullptr, (uint32_t)(in.motionState == static_cast<D3D12_RESOURCE_STATES>(~0u) ? in.depthMotionState : in.motionState)};
    sl::Resource hud{sl::ResourceType::eTex2d, in.hudless, nullptr, nullptr, (uint32_t)in.hudlessState};
    sl::Resource uir{sl::ResourceType::eTex2d, in.ui, nullptr, nullptr, (uint32_t)in.uiState};
    sl::Extent renderExtent{0, 0, in.renderW, in.renderH};
    sl::Extent outExtent{0, 0, in.outW, in.outH};
    // A 4:3 picture in a wider back buffer: the motion vectors and depth cover the picture, not the bars. Without the
    // backbuffer subrect DLSS-G stretched them over the whole back buffer (generated frames misplaced by the bar width).
    sl::Extent subrect{in.pictureY, in.pictureX, in.pictureW, in.pictureH};
    const bool partial = in.pictureW && in.pictureH && (in.pictureW < in.outW || in.pictureH < in.outH);
    sl::ResourceTag tags[5];
    uint32_t n = 0;
    tags[n++] = sl::ResourceTag{&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent};
    tags[n++] = sl::ResourceTag{&mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent};
    if (in.hudless) tags[n++] = sl::ResourceTag{&hud, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, partial ? &subrect : &outExtent};
    if (in.ui) tags[n++] = sl::ResourceTag{&uir, sl::kBufferTypeUIColorAndAlpha, sl::ResourceLifecycle::eValidUntilPresent, partial ? &subrect : &outExtent};
    if (partial) tags[n++] = sl::ResourceTag{nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{}, &subrect};
    sl::Result r = slSetTagForFrame(*g_token, kViewport, tags, n, cmd);
    if (r != sl::Result::eOk) logMsg(2, "slSetTagForFrame (frame generation): %d", (int)r);
}

bool frameGenerationState(FrameGenerationState& state) {
    if (!g_initialised || !g_frameGenLoaded) return false;
    sl::DLSSGState st{};
    if (slDLSSGGetState(kViewport, st, nullptr) != sl::Result::eOk) return false;
    state.framesPresented = st.numFramesActuallyPresented;
    state.status = (uint32_t)st.status;
    state.maxGeneratedFrames = g_maxGenerated = st.numFramesToGenerateMax;
    return true;
}

bool reflexReport(ReflexReport& rep) {
    if (!g_initialised || !g_reflexLoaded) return false;
    sl::ReflexState st{};
    if (slReflexGetState(st) != sl::Result::eOk) return false;
    rep.lowLatencyAvailable = st.lowLatencyAvailable;
    rep.reportAvailable = st.latencyReportAvailable;
    double a = 0, b = 0, c = 0;
    int n = 0;
    for (int i = 0; i < sl::kReflexFrameReportCount; ++i) {
        const sl::ReflexReport& r = st.frameReport[i];
        if (!r.frameID || !r.gpuRenderEndTime || !r.simStartTime) continue;
        a += (double)(r.presentEndTime - r.simStartTime);
        b += (double)(r.gpuRenderEndTime - r.simStartTime);
        c += (double)r.gpuActiveRenderTimeUs;
        ++n;
    }
    rep.frames = n;
    if (n) { rep.simulationToPresentMs = a / n / 1000.0; rep.simulationToGpuEndMs = b / n / 1000.0; rep.gpuActiveMs = c / n / 1000.0; }
    return true;
}

void shutdown() {
    if (!g_initialised && !g_slStarted) return;
    sl::Result r = slShutdown();
    if (r != sl::Result::eOk) logMsg(1, "slShutdown: %d", (int)r);
    g_initialised = false;
    g_token = nullptr;
    g_tokenFrame = g_constantsFrame = 0xFFFFFFFFu;   // a re-init restarts the frame indices; stale values would skip the new frame's token/constants
    g_maxGenerated = 0;
    g_frameGenLoaded = g_rrLoaded = false;
    g_reflexOn = g_frameGenOn = g_deviceSet = g_slStarted = g_manual = g_reflexLoaded = false;
}

} // namespace streamline

// ---------------------------------------------------------------- DLSS / DLAA
namespace {

struct DlssUpscaler : Upscaler {
    sl::DLSSOptions opt{};
    int preset = 0;

    ~DlssUpscaler() override {
        if (!g_initialised) return;
        slFreeResources(sl::kFeatureDLSS, kViewport);
        if (rrUsed) slFreeResources(sl::kFeatureDLSS_RR, kViewport);
    }
    // DLSS Ray Reconstruction: allowed (kFlagRayReconstruction and available), used by the last evaluate, ever used
    bool rrAllowed = false, rrLast = false, rrUsed = false;
    bool rayReconstructionLast() const override { return rrLast; }
    void markRr() { description_ += ", Ray Reconstruction ready"; }

    sl::DLSSMode slMode() const {
        const Quality q = quality_;
        return q == Quality::NativeAA ? sl::DLSSMode::eDLAA : (q == Quality::Quality || q == Quality::UltraQuality) ? sl::DLSSMode::eMaxQuality
             : q == Quality::Balanced ? sl::DLSSMode::eBalanced : q == Quality::Performance ? sl::DLSSMode::eMaxPerformance : sl::DLSSMode::eUltraPerformance;
    }
    static void invert_rigid(const float* m, float* out) {
        // inverse of a rotation (orthonormal up to scale) plus translation, row-major column vectors
        float r[3][3];
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) r[i][j] = m[j * 4 + i];
        for (int i = 0; i < 3; ++i) {
            const float l2 = r[i][0] * r[i][0] + r[i][1] * r[i][1] + r[i][2] * r[i][2];
            for (int j = 0; j < 3; ++j) r[i][j] = l2 > 0 ? r[i][j] / l2 : 0.0f;
        }
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) out[i * 4 + j] = r[i][j];
            out[i * 4 + 3] = -(r[i][0] * m[3] + r[i][1] * m[7] + r[i][2] * m[11]);
        }
        out[12] = out[13] = out[14] = 0.0f; out[15] = 1.0f;
    }
    // Ray Reconstruction options for this frame (the matrices change every frame).
    bool setRrOptions(const FrameData& f) {
        sl::DLSSDOptions o{};
        o.mode = slMode();
        o.outputWidth = outW_; o.outputHeight = outH_;
        o.colorBuffersHDR = hdr ? sl::Boolean::eTrue : sl::Boolean::eFalse;
        o.preExposure = 1.0f; o.exposureScale = 1.0f;
        o.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;     // roughness in the alpha of the normals
        float inv[16];
        invert_rigid(f.worldToView, inv);
        o.worldToCameraView = toSl(f.worldToView);
        o.cameraViewToWorld = toSl(inv);
        sl::Result r = slDLSSDSetOptions(kViewport, o);
        if (r != sl::Result::eOk) { logMsg(2, "slDLSSDSetOptions: %d", (int)r); return false; }
        return true;
    }

    bool configure(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, std::string* error) {
        Quality q = quality_;
        opt = sl::DLSSOptions{};
        opt.mode = q == Quality::NativeAA ? sl::DLSSMode::eDLAA : (q == Quality::Quality || q == Quality::UltraQuality) ? sl::DLSSMode::eMaxQuality
                 : q == Quality::Balanced ? sl::DLSSMode::eBalanced : q == Quality::Performance ? sl::DLSSMode::eMaxPerformance : sl::DLSSMode::eUltraPerformance;
        opt.outputWidth = ow;
        opt.outputHeight = oh;
        opt.colorBuffersHDR = hdr ? sl::Boolean::eTrue : sl::Boolean::eFalse;
        opt.useAutoExposure = sl::Boolean::eFalse;
        opt.preExposure = 1.0f;
        opt.exposureScale = 1.0f;
        // Module default: preset K for DLAA (user decision 2026-12-08: 2.7 ms cheaper per 4K frame than M, which measured 3..5 dB better); SDK default otherwise.
        int p = preset ? preset : (q == Quality::NativeAA ? 11 : 0);
        if (p) {
            sl::DLSSPreset sp = static_cast<sl::DLSSPreset>(p);
            opt.dlaaPreset = opt.qualityPreset = opt.balancedPreset = opt.performancePreset = opt.ultraPerformancePreset = sp;
        }
        sl::DLSSOptimalSettings s{};
        sl::Result r = slDLSSGetOptimalSettings(opt, s);
        if (r != sl::Result::eOk) { if (error) { char b[64]; snprintf(b, sizeof b, "slDLSSGetOptimalSettings failed (%d)", (int)r); *error = b; } return false; }
        r = slDLSSSetOptions(kViewport, opt);
        if (r != sl::Result::eOk) { if (error) { char b[64]; snprintf(b, sizeof b, "slDLSSSetOptions failed (%d)", (int)r); *error = b; } return false; }
        renderW_ = rw ? rw : s.optimalRenderWidth;
        renderH_ = rh ? rh : s.optimalRenderHeight;
        outW_ = ow; outH_ = oh;
        sl::FeatureVersion v{};
        slGetFeatureVersion(sl::kFeatureDLSS, v);
        char name[200];
        snprintf(name, sizeof name, "%s %s (Streamline %u.%u.%u, DLSS %u.%u.%u, preset %s)", q == Quality::NativeAA ? "DLAA" : "DLSS", q == Quality::NativeAA ? "" : qualityName(q),
                 v.versionSL.major, v.versionSL.minor, v.versionSL.build, v.versionNGX.major, v.versionNGX.minor, v.versionNGX.build, p ? std::string(1, (char)(64 + p)).c_str() : "default");
        description_ = name;
        return true;
    }

    bool hdr = false;
    void setup(Quality q, int presetIn, bool hdrIn) { technique_ = Technique::Dlss; quality_ = q; preset = presetIn; hdr = hdrIn; }

    bool evaluate(ID3D12GraphicsCommandList* cmd, const Resources& res, const FrameData& f) override {
        ensureToken(f.frameIndex);
        if (!g_token) return false;
        const bool rr = rrAllowed && res.normals && res.diffuseAlbedo && res.specularAlbedo;
        if (rr != rrLast && !f.reset) {
            // switching between Super Resolution and Ray Reconstruction: the other feature has no history of this one
            FrameData fr = f;
            fr.reset = true;
            rrLast = rr;
            return rr ? evaluateRr(cmd, res, fr) : evaluate(cmd, res, fr);
        }
        rrLast = rr;
        if (rr) return evaluateRr(cmd, res, f);
        streamline::setConstants(f, renderW_, renderH_);
        // Rule for DLSS: the bias mask has no effect with the current models and is not passed.
        ID3D12Resource* motion = res.motion;
        sl::Resource color{sl::ResourceType::eTex2d, res.colour, nullptr, nullptr, res.inputState};
        sl::Resource out{sl::ResourceType::eTex2d, res.output, nullptr, nullptr, res.outputState};
        sl::Resource depth{sl::ResourceType::eTex2d, res.depth, nullptr, nullptr, res.inputState};
        sl::Resource mvec{sl::ResourceType::eTex2d, motion, nullptr, nullptr, res.inputState};
        sl::Extent renderExtent{0, 0, renderW_, renderH_};
        sl::Extent outExtent{0, 0, outW_, outH_};
        sl::ResourceTag tags[4] = {
            sl::ResourceTag{&color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
            sl::ResourceTag{&out, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, &outExtent},
            sl::ResourceTag{&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
            sl::ResourceTag{&mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
        };
        sl::Result r = slSetTagForFrame(*g_token, kViewport, tags, 4, cmd);
        if (r != sl::Result::eOk) { logMsg(2, "slSetTagForFrame: %d", (int)r); return false; }
        const sl::BaseStructure* inputs[] = {&kViewport};
        r = slEvaluateFeature(sl::kFeatureDLSS, *g_token, inputs, 1, cmd);
        if (r != sl::Result::eOk) { logMsg(2, "slEvaluateFeature(DLSS): %d", (int)r); return false; }
        return true;
    }

    bool evaluateRr(ID3D12GraphicsCommandList* cmd, const Resources& res, const FrameData& f) {
        streamline::setConstants(f, renderW_, renderH_);
        if (!setRrOptions(f)) return false;
        rrUsed = true;
        sl::Resource color{sl::ResourceType::eTex2d, res.colour, nullptr, nullptr, res.inputState};
        sl::Resource out{sl::ResourceType::eTex2d, res.output, nullptr, nullptr, res.outputState};
        sl::Resource depth{sl::ResourceType::eTex2d, res.depth, nullptr, nullptr, res.inputState};
        sl::Resource mvec{sl::ResourceType::eTex2d, res.motion, nullptr, nullptr, res.inputState};
        sl::Resource nrm{sl::ResourceType::eTex2d, res.normals, nullptr, nullptr, res.normalsState};
        sl::Resource dif{sl::ResourceType::eTex2d, res.diffuseAlbedo, nullptr, nullptr, res.diffuseAlbedoState};
        sl::Resource spe{sl::ResourceType::eTex2d, res.specularAlbedo, nullptr, nullptr, res.specularAlbedoState};
        sl::Extent renderExtent{0, 0, renderW_, renderH_};
        sl::Extent outExtent{0, 0, outW_, outH_};
        sl::ResourceTag tags[7] = {
            sl::ResourceTag{&color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
            sl::ResourceTag{&out, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, &outExtent},
            sl::ResourceTag{&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
            sl::ResourceTag{&mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
            sl::ResourceTag{&nrm, sl::kBufferTypeNormalRoughness, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
            sl::ResourceTag{&dif, sl::kBufferTypeAlbedo, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
            sl::ResourceTag{&spe, sl::kBufferTypeSpecularAlbedo, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent},
        };
        sl::Result r = slSetTagForFrame(*g_token, kViewport, tags, 7, cmd);
        if (r != sl::Result::eOk) { logMsg(2, "slSetTagForFrame (Ray Reconstruction): %d", (int)r); return false; }
        const sl::BaseStructure* inputs[] = {&kViewport};
        r = slEvaluateFeature(sl::kFeatureDLSS_RR, *g_token, inputs, 1, cmd);
        if (r != sl::Result::eOk) { logMsg(2, "slEvaluateFeature(DLSS-RR): %d", (int)r); return false; }
        return true;
    }

    bool resize(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) override {
        slFreeResources(sl::kFeatureDLSS, kViewport);
        if (rrUsed) { slFreeResources(sl::kFeatureDLSS_RR, kViewport); rrUsed = false; }
        rrLast = false;
        return configure(rw, rh, ow, oh, nullptr);
    }
};

} // namespace

namespace detail {

std::unique_ptr<Upscaler> createDlss(const CreateParams& p, std::string* error) {
    Availability a;
    LUID luid{};
    if (p.adapterLuid) luid = *p.adapterLuid;
    dlssAvailability(luid, p.vendorId ? p.vendorId : 0x10DE, a);
    if (!a.available) { if (error) *error = a.reason; return nullptr; }
    if (!g_deviceSet) { if (error) *error = "the device was not created through streamline::createDevice"; return nullptr; }
    auto u = std::make_unique<DlssUpscaler>();
    u->setup(p.quality, p.dlssPreset, (p.flags & kFlagHdrColour) != 0);
    if (!u->configure(p.renderW, p.renderH, p.outW, p.outH, error)) return nullptr;
    if (p.flags & kFlagRayReconstruction) {
        std::string why;
        u->rrAllowed = rayReconstructionAvailable(luid, &why);
        if (!u->rrAllowed) logMsg(1, "DLSS Ray Reconstruction not available: %s", why.c_str());
        else u->markRr();
    }
    return u;
}

} // namespace detail

} // namespace gdl::upscale
