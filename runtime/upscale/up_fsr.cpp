// gdl::upscale: AMD FidelityFX back-end (FSR 3.1 upscaler / native AA, FSR 3.1 frame generation)
// through the ffx-api C interface of the signed amd_fidelityfx_dx12.dll, loaded at run time.
#include "fsr_framegen.h"
#include "internal.h"

#include <atomic>
#include <cfloat>
#include <ffx_api/ffx_api.h>
#include <ffx_api/ffx_api_loader.h>
#include <ffx_api/ffx_upscale.h>
#include <ffx_api/ffx_framegeneration.h>
#include <ffx_api/dx12/ffx_api_dx12.h>

namespace gdl::upscale {

namespace {

using detail::logMsg;

HMODULE g_ffxMod = nullptr;
ffxFunctions g_ffx{};

bool loadFfx(std::string* reason) {
    if (g_ffxMod) return true;
    g_ffxMod = detail::loadVendorDll(L"amd_fidelityfx_dx12.dll", L"Advanced Micro Devices", reason);
    if (!g_ffxMod) return false;
    ffxLoadFunctions(&g_ffx, g_ffxMod);
    if (g_ffx.CreateContext && g_ffx.Dispatch && g_ffx.Query && g_ffx.Configure && g_ffx.DestroyContext) return true;
    if (reason) *reason = "amd_fidelityfx_dx12.dll does not export the ffx-api functions";
    FreeLibrary(g_ffxMod);
    g_ffxMod = nullptr;
    return false;
}

void ffxMessage(uint32_t type, const wchar_t* msg) { logMsg(type == FFX_API_MESSAGE_TYPE_ERROR ? 2 : 1, "[FidelityFX] %ls", msg); }

uint32_t fsrQuality(Quality q) {
    switch (q) {
    case Quality::NativeAA: return FFX_UPSCALE_QUALITY_MODE_NATIVEAA;
    case Quality::UltraQuality: case Quality::Quality: return FFX_UPSCALE_QUALITY_MODE_QUALITY;
    case Quality::Balanced: return FFX_UPSCALE_QUALITY_MODE_BALANCED;
    case Quality::Performance: return FFX_UPSCALE_QUALITY_MODE_PERFORMANCE;
    default: return FFX_UPSCALE_QUALITY_MODE_ULTRA_PERFORMANCE;
    }
}

struct FsrUpscaler : Upscaler {
    ffxContext ctx = nullptr;
    ID3D12Device* device = nullptr;
    bool hdr = false;

    ~FsrUpscaler() override { destroy(); }
    void destroy() { if (ctx) { g_ffx.DestroyContext(&ctx, nullptr); ctx = nullptr; } }
    void setup(ID3D12Device* dev, Quality q, bool hdrIn) { technique_ = Technique::Fsr; quality_ = q; device = dev; hdr = hdrIn; }

    bool configure(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, std::string* error) {
        destroy();
        if (!rw || !rh) {
            rw = ow; rh = oh;
            ffxQueryDescUpscaleGetRenderResolutionFromQualityMode qr{};
            qr.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETRENDERRESOLUTIONFROMQUALITYMODE;
            qr.displayWidth = ow; qr.displayHeight = oh; qr.qualityMode = fsrQuality(quality_); qr.pOutRenderWidth = &rw; qr.pOutRenderHeight = &rh;
            ffxReturnCode_t rc = g_ffx.Query(nullptr, &qr.header);
            if (rc != FFX_API_RETURN_OK) { if (error) *error = "FSR render resolution query failed"; return false; }
        }
        ffxCreateBackendDX12Desc backend{};
        backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
        backend.device = device;
        ffxCreateContextDescUpscale cd{};
        cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        cd.header.pNext = &backend.header;
        cd.flags = FFX_UPSCALE_ENABLE_DEPTH_INVERTED | FFX_UPSCALE_ENABLE_DEPTH_INFINITE | (hdr ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE : FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE);
        cd.maxRenderSize = {rw, rh};
        cd.maxUpscaleSize = {ow, oh};
        cd.fpMessage = ffxMessage;
        ffxReturnCode_t rc = g_ffx.CreateContext(&ctx, &cd.header, nullptr);
        if (rc != FFX_API_RETURN_OK) { if (error) { char b[64]; snprintf(b, sizeof b, "FSR context creation failed (%u)", rc); *error = b; } ctx = nullptr; return false; }
        ffxQueryGetProviderVersion pv{};
        pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        g_ffx.Query(&ctx, &pv.header);
        renderW_ = rw; renderH_ = rh; outW_ = ow; outH_ = oh;
        description_ = std::string("FSR ") + (pv.versionName ? pv.versionName : "?") + " " + qualityName(quality_);
        return true;
    }

    bool evaluate(ID3D12GraphicsCommandList* cmd, const Resources& res, const FrameData& f) override {
        if (!ctx) return false;
        uint32_t st = FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ;
        ffxDispatchDescUpscale d{};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = cmd;
        d.color = ffxApiGetResourceDX12(res.colour, st);
        d.depth = ffxApiGetResourceDX12(res.depth, st);
        // Rule for FSR: particles must not have written motion vectors; their alpha goes in as the reactive mask.
        d.motionVectors = ffxApiGetResourceDX12(res.motion, st);
        d.exposure = ffxApiGetResourceDX12(nullptr, st);
        d.reactive = ffxApiGetResourceDX12(res.reactiveMask, st);
        d.transparencyAndComposition = ffxApiGetResourceDX12(nullptr, st);
        d.output = ffxApiGetResourceDX12(res.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.jitterOffset = {f.jitterX, f.jitterY};
        d.motionVectorScale = {1.0f, 1.0f};           // vectors are already in render pixels
        d.renderSize = {renderW_, renderH_};
        d.upscaleSize = {outW_, outH_};
        d.enableSharpening = f.sharpness > 0.0f;
        d.sharpness = f.sharpness;
        d.frameTimeDelta = f.frameTimeMs;
        d.preExposure = f.preExposure;
        d.reset = f.reset;
        d.cameraNear = f.nearPlane;
        d.cameraFar = FLT_MAX;
        d.cameraFovAngleVertical = f.fovY;
        d.viewSpaceToMetersFactor = 1.0f;
        d.flags = hdr ? 0 : FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
        ffxReturnCode_t rc = g_ffx.Dispatch(&ctx, &d.header);
        if (rc != FFX_API_RETURN_OK) { logMsg(2, "FSR upscale dispatch failed: %u", rc); return false; }
        return true;
    }

    bool resize(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) override { return configure(rw, rh, ow, oh, nullptr); }
};

ffxContext g_swapCtx = nullptr, g_fgCtx = nullptr;
IDXGISwapChain4* g_fgSwap = nullptr;
uint64_t g_fgFrame = 0;

// Camera cut on the frame just prepared (FrameData::reset): the generated frame between it and the one before must
// not be interpolated across the cut. FSR 3.1 takes the reset in the generation dispatch, which the swap chain
// context builds and hands to this callback (the prepare dispatch's reset field is unused).
std::atomic<bool> g_fgReset{false};
ffxReturnCode_t fgDispatchCallback(ffxDispatchDescFrameGeneration* params, void* user) {
    if (g_fgReset.exchange(false)) params->reset = true;
    return g_ffx.Dispatch(reinterpret_cast<ffxContext*>(user), &params->header);
}

} // namespace

namespace detail {

std::unique_ptr<Upscaler> createFsr(const CreateParams& p, std::string* error) {
    if (!loadFfx(error)) return nullptr;
    auto u = std::make_unique<FsrUpscaler>();
    u->setup(p.device, p.quality, (p.flags & kFlagHdrColour) != 0);
    if (!u->configure(p.renderW, p.renderH, p.outW, p.outH, error)) return nullptr;
    return u;
}

} // namespace detail

namespace fsrfg {

bool available(std::string* reason) { return loadFfx(reason); }

bool createSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1& desc, IDXGISwapChain4** swapChain, std::string* error) {
    if (!loadFfx(error)) return false;
    DXGI_SWAP_CHAIN_DESC1 d = desc;
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 cd{};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
    cd.swapchain = swapChain;
    cd.hwnd = hwnd;
    cd.desc = &d;
    cd.fullscreenDesc = nullptr;
    cd.dxgiFactory = factory;
    cd.gameQueue = queue;
    ffxReturnCode_t rc = g_ffx.CreateContext(&g_swapCtx, &cd.header, nullptr);
    if (rc != FFX_API_RETURN_OK) { if (error) { char b[80]; snprintf(b, sizeof b, "FSR frame generation swap chain creation failed (%u)", rc); *error = b; } g_swapCtx = nullptr; return false; }
    g_fgSwap = *swapChain;
    return true;
}

bool createContext(ID3D12Device* device, uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH, DXGI_FORMAT backBufferFormat, std::string* error) {
    if (!loadFfx(error)) return false;
    destroyContext();                  // a context left from an earlier swap chain would leak when the pointer is overwritten
    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = device;
    ffxCreateContextDescFrameGeneration cd{};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    cd.header.pNext = &backend.header;
    cd.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED | FFX_FRAMEGENERATION_ENABLE_DEPTH_INFINITE;
    cd.displaySize = {outW, outH};
    cd.maxRenderSize = {renderW, renderH};
    cd.backBufferFormat = ffxApiGetSurfaceFormatDX12(backBufferFormat);
    ffxReturnCode_t rc = g_ffx.CreateContext(&g_fgCtx, &cd.header, nullptr);
    if (rc != FFX_API_RETURN_OK) { if (error) { char b[80]; snprintf(b, sizeof b, "FSR frame generation context creation failed (%u)", rc); *error = b; } g_fgCtx = nullptr; return false; }
    ffxQueryGetProviderVersion pv{};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    g_ffx.Query(&g_fgCtx, &pv.header);
    logMsg(0, "FSR frame generation context created: provider %s, output %ux%u, render up to %ux%u", pv.versionName ? pv.versionName : "?", outW, outH, renderW, renderH);
    g_fgFrame = 0;
    return true;
}

void frame(ID3D12GraphicsCommandList* cmd, const FrameData& f, const Inputs& in, bool enabled) {
    if (!g_fgCtx) return;
    ffxConfigureDescFrameGeneration cfg{};
    cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    cfg.swapChain = g_fgSwap;
    cfg.presentCallback = nullptr;
    cfg.frameGenerationCallback = fgDispatchCallback;
    cfg.frameGenerationCallbackUserContext = &g_fgCtx;
    cfg.frameGenerationEnabled = enabled;
    cfg.allowAsyncWorkloads = false;
    // The back buffer contains the 2D layer; the image without it lets frame generation find and protect it.
    cfg.HUDLessColor = ffxApiGetResourceDX12(in.hudless, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    cfg.flags = 0;
    cfg.onlyPresentGenerated = false;
    // the picture only (bars outside it are not interpolated: the motion vectors cover the picture)
    if (in.pictureW && in.pictureH && in.pictureX + in.pictureW <= in.outW && in.pictureY + in.pictureH <= in.outH)
        cfg.generationRect = {(int32_t)in.pictureX, (int32_t)in.pictureY, (int32_t)in.pictureW, (int32_t)in.pictureH};
    else
        cfg.generationRect = {0, 0, (int32_t)in.outW, (int32_t)in.outH};
    if (f.reset && enabled) g_fgReset.store(true);
    cfg.frameID = g_fgFrame;
    ffxReturnCode_t rc = g_ffx.Configure(&g_fgCtx, &cfg.header);
    if (rc != FFX_API_RETURN_OK) logMsg(2, "FSR frame generation configure failed: %u", rc);
    // Generation off or no depth / motion for this frame (menus, source A: the caller passes empty inputs): there is
    // nothing to prepare, and a prepare dispatch with null resources fails every frame.
    if (!enabled || !in.depth || !in.motion) { ++g_fgFrame; return; }

    ffxDispatchDescFrameGenerationPrepareCameraInfo cam{};
    cam.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_CAMERAINFO;
    for (int i = 0; i < 3; ++i) {
        cam.cameraPosition[i] = f.cameraPos[i]; cam.cameraUp[i] = f.cameraUp[i];
        cam.cameraRight[i] = f.cameraRight[i]; cam.cameraForward[i] = f.cameraForward[i];
    }
    ffxDispatchDescFrameGenerationPrepare p{};
    p.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE;
    p.header.pNext = &cam.header;
    p.frameID = g_fgFrame;
    p.flags = 0;
    p.commandList = cmd;
    p.renderSize = {in.renderW, in.renderH};
    p.jitterOffset = {f.jitterX, f.jitterY};
    p.motionVectorScale = {1.0f, 1.0f};
    p.frameTimeDelta = f.frameTimeMs;
    p.unused_reset = false;
    p.cameraNear = f.nearPlane;
    p.cameraFar = FLT_MAX;
    p.cameraFovAngleVertical = f.fovY;
    p.viewSpaceToMetersFactor = 1.0f;
    p.depth = ffxApiGetResourceDX12(in.depth, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    p.motionVectors = ffxApiGetResourceDX12(in.motion, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    rc = g_ffx.Dispatch(&g_fgCtx, &p.header);
    if (rc != FFX_API_RETURN_OK) logMsg(2, "FSR frame generation prepare failed: %u", rc);
    ++g_fgFrame;
}

void destroyContext() {
    if (!g_fgCtx) return;
    ffxConfigureDescFrameGeneration cfg{};
    cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    cfg.swapChain = g_fgSwap;
    cfg.frameGenerationEnabled = false;
    cfg.frameID = g_fgFrame;
    g_ffx.Configure(&g_fgCtx, &cfg.header);
    g_ffx.DestroyContext(&g_fgCtx, nullptr);
    g_fgCtx = nullptr;
}

void destroySwapChainContext() {
    if (g_swapCtx) { g_ffx.DestroyContext(&g_swapCtx, nullptr); g_swapCtx = nullptr; }
    g_fgSwap = nullptr;
}

} // namespace fsrfg

} // namespace gdl::upscale
