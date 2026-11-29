// gdl_upscale_test: the harness as a client of the gdl::upscale module. Everything the harness does
// with DLSS, FSR, XeSS, Streamline and FSR frame generation goes through upscaler.h, sl_device.h and
// fsr_framegen.h; no SDK header is included here or in main.cpp.
#include "common.h"

#include "fsr_framegen.h"
#include "sl_device.h"
#include "upscaler.h"

namespace up = gdl::upscale;

namespace {

void moduleLog(int level, const char* msg) {
    if (level == 0 && !g_opt.verbose) return;
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == 10 || msg[n - 1] == 13)) --n;
    logf("[%s] %.*s", level == 2 ? "error" : level == 1 ? "warn" : "info", (int)n, msg);
}

up::FrameData toFrameData(const FrameInputs& in) {
    up::FrameData f;
    f.frameIndex = in.frameIndex;
    f.jitterX = in.jitterX * g_opt.jitterSignX;
    f.jitterY = in.jitterY * g_opt.jitterSignY;
    memcpy(f.viewToClip, in.viewToClip.m, sizeof f.viewToClip);
    memcpy(f.clipToPrevClip, in.clipToPrevClip.m, sizeof f.clipToPrevClip);
    f.cameraPos[0] = in.camPos.x; f.cameraPos[1] = in.camPos.y; f.cameraPos[2] = in.camPos.z;
    f.cameraRight[0] = in.camRight.x; f.cameraRight[1] = in.camRight.y; f.cameraRight[2] = in.camRight.z;
    f.cameraUp[0] = in.camUp.x; f.cameraUp[1] = in.camUp.y; f.cameraUp[2] = in.camUp.z;
    f.cameraForward[0] = in.camFwd.x; f.cameraForward[1] = in.camFwd.y; f.cameraForward[2] = in.camFwd.z;
    f.nearPlane = in.nearPlane;
    f.fovY = in.fovY;
    f.aspect = in.aspect;
    f.frameTimeMs = in.frameTimeMs;
    f.sharpness = in.sharpness;
    f.reset = in.reset;
    return f;
}

up::Quality qualityFor(const std::string& mode) {
    return mode == "aa" ? up::Quality::NativeAA : mode == "uq" ? up::Quality::UltraQuality : mode == "q" ? up::Quality::Quality
         : mode == "b" ? up::Quality::Balanced : mode == "p" ? up::Quality::Performance : up::Quality::UltraPerformance;
}

struct ModuleUpscaler : Upscaler {
    up::Technique technique;
    std::unique_ptr<up::Upscaler> impl;
    explicit ModuleUpscaler(up::Technique t) : technique(t) {}

    bool init(const DeviceContext& dc, uint32_t outW, uint32_t outH, const std::string& mode, bool, UpscalerInfo& info) override {
        up::CreateParams p;
        p.device = dc.device; p.queue = dc.queue; p.adapterLuid = &dc.luid; p.vendorId = dc.vendorId;
        p.technique = technique;
        p.quality = qualityFor(mode);
        p.outW = outW; p.outH = outH;
        p.renderW = g_opt.forceRenderW; p.renderH = g_opt.forceRenderH;
        p.dlssPreset = g_opt.dlssPreset;
        std::string error;
        impl = up::Upscaler::create(p, &error);
        if (!impl) { logf("cannot create %s: %s", up::techniqueName(technique), error.c_str()); return false; }
        info.name = impl->description();
        info.renderW = impl->renderWidth(); info.renderH = impl->renderHeight();
        info.jitterPhases = up::jitterPhaseCount(info.renderW, outW);
        return true;
    }

    bool evaluate(const FrameInputs& in) override {
        up::Resources r;
        r.colour = in.color; r.depth = in.depth; r.motion = in.mvec; r.output = in.output;
        r.reactiveMask = in.useMask ? in.mask : nullptr;
        r.inputState = (uint32_t)in.inputState; r.outputState = (uint32_t)in.outputState;
        return impl->evaluate(in.cmd, r, toFrameData(in));
    }

    bool resizeTo(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) override { return impl->resize(rw, rh, ow, oh); }
    void shutdown() override { impl.reset(); }
};

} // namespace

Upscaler* createDlssUpscaler() { return new ModuleUpscaler(up::Technique::Dlss); }
Upscaler* createFsrUpscaler() { return new ModuleUpscaler(up::Technique::Fsr); }
Upscaler* createXessUpscaler() { return new ModuleUpscaler(up::Technique::Xess); }
Upscaler* createCopyUpscaler() { return new ModuleUpscaler(up::Technique::None); }

bool particleVectorsWanted(const std::string& mode) {
    up::Technique t = mode.rfind("dlss", 0) == 0 ? up::Technique::Dlss : mode.rfind("fsr", 0) == 0 ? up::Technique::Fsr : mode.rfind("xess", 0) == 0 ? up::Technique::Xess : up::Technique::None;
    return up::inputPolicy(t, up::Quality::NativeAA).particleMotionVectors;
}

void moduleSetup() {
    up::setLogCallback(moduleLog);
    if (!g_opt.dllDir.empty()) up::setDllFolder(g_opt.dllDir);
    up::setAllowUnsignedDlls(g_opt.allowUnsigned);
}

void printAvailability(const LUID& luid, uint32_t vendorId) {
    for (const up::Availability& a : up::enumerate(luid, vendorId))
        logf("available: %-5s %s%s%s%s", up::techniqueName(a.technique), a.available ? "yes" : "no", a.version.empty() ? "" : "  version ", a.version.c_str(), a.available ? "" : ("  (" + a.reason + ")").c_str());
    std::string reason;
    bool fg = up::fsrfg::available(&reason);
    logf("available: FSR frame generation %s%s", fg ? "yes" : "no", fg ? "" : ("  (" + reason + ")").c_str());
    if (up::streamline::active()) {
        up::streamline::Support s = up::streamline::support(luid);
        logf("available: DLSS frame generation %s%s", s.frameGeneration ? "yes" : "no", s.frameGeneration ? "" : ("  (" + s.frameGenerationReason + ")").c_str());
        logf("available: Reflex %s%s", s.reflex ? "yes" : "no", s.reflex ? "" : ("  (" + s.reflexReason + ")").c_str());
    } else {
        logf("available: DLSS frame generation no  (Streamline is not active)");
    }
}

namespace slx {

bool load(bool wantFrameGen) {
    up::streamline::InitParams p;
    p.frameGeneration = wantFrameGen;
    p.verboseLog = g_opt.verbose;
    std::string error;
    if (!up::streamline::init(p, &error)) { logf("Streamline not started: %s", error.c_str()); return false; }
    return true;
}
bool active() { return up::streamline::active(); }
HRESULT createFactory(IDXGIFactory6** out) { return up::streamline::createFactory(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(out)); }
HRESULT createDevice(IDXGIAdapter1* adapter, ID3D12Device** out) { return up::streamline::createDevice(adapter, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(out)); }
void beginFrame(uint32_t frameIndex) { up::streamline::beginFrame(frameIndex); }
void marker(int which) { up::streamline::marker(static_cast<up::streamline::Marker>(which)); }
void enableReflex(bool lowLatency) { up::streamline::setReflex(lowLatency ? 1 : 0); }
bool setFrameGen(bool on, uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH) {
    up::streamline::FrameGenerationParams p;
    p.outW = outW; p.outH = outH; p.renderW = renderW; p.renderH = renderH;
    return up::streamline::setFrameGeneration(on, p);
}
void tagFrameGenInputs(const FrameInputs& in, ID3D12Resource* hudless, ID3D12Resource* ui, D3D12_RESOURCE_STATES hudState, D3D12_RESOURCE_STATES uiState) {
    up::streamline::FrameGenerationInputs f;
    f.depth = in.depth; f.motion = in.mvec; f.hudless = hudless; f.ui = ui;
    f.depthMotionState = in.inputState; f.hudlessState = hudState; f.uiState = uiState;
    f.renderW = in.renderW; f.renderH = in.renderH; f.outW = in.outW; f.outH = in.outH;
    up::streamline::tagFrameGenerationInputs(in.cmd, f);
}
void setConstants(const FrameInputs& in) { up::streamline::setConstants(toFrameData(in), in.renderW, in.renderH); }
bool frameGenState(uint32_t& presented, uint32_t& status, uint64_t& vram) {
    up::streamline::FrameGenerationState s;
    if (!up::streamline::frameGenerationState(s)) return false;
    presented = s.framesPresented; status = s.status; vram = 0;
    return true;
}
void reflexReport() {
    up::streamline::ReflexReport r;
    if (!up::streamline::reflexReport(r)) { logf("no Reflex report"); return; }
    logf("Reflex: low latency available %d, latency report available %d, %d frame reports", (int)r.lowLatencyAvailable, (int)r.reportAvailable, r.frames);
    if (r.frames) logf("Reflex report averages: simulation start to present end %.2f ms, simulation start to GPU render end %.2f ms, GPU active render time %.2f ms", r.simulationToPresentMs, r.simulationToGpuEndMs, r.gpuActiveMs);
}
void shutdown() { up::streamline::shutdown(); }

} // namespace slx

namespace fsrfg {

bool createSwapChain(const DeviceContext& dc, IDXGIFactory6* factory, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1& desc, IDXGISwapChain4** out) {
    std::string error;
    if (!up::fsrfg::createSwapChain(factory, dc.queue, hwnd, desc, out, &error)) { logf("%s", error.c_str()); return false; }
    return true;
}
bool init(const DeviceContext& dc, uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH, DXGI_FORMAT backBufferFormat) {
    std::string error;
    if (!up::fsrfg::createContext(dc.device, outW, outH, renderW, renderH, backBufferFormat, &error)) { logf("%s", error.c_str()); return false; }
    return true;
}
void frame(const FrameInputs& in, ID3D12Resource* hudless, ID3D12Resource*, D3D12_RESOURCE_STATES, bool enabled) {
    up::fsrfg::Inputs f;
    f.depth = in.depth; f.motion = in.mvec; f.hudless = hudless; f.state = in.inputState;
    f.renderW = in.renderW; f.renderH = in.renderH; f.outW = in.outW; f.outH = in.outH;
    up::fsrfg::frame(in.cmd, toFrameData(in), f, enabled);
}
void shutdown() { up::fsrfg::destroyContext(); }
void destroySwapChainContext() { up::fsrfg::destroySwapChainContext(); }

} // namespace fsrfg
