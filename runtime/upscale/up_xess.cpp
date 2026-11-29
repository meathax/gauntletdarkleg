// gdl::upscale: Intel XeSS Super Resolution back-end through the C interface of libxess.dll, loaded at run time.
#include "internal.h"

#include <cstdio>

#include <xess/xess.h>
#include <xess/xess_d3d12.h>

namespace gdl::upscale {

namespace {

using detail::logMsg;

HMODULE g_xessMod = nullptr;
#define XESS_FN(name) static auto fn_##name = g_xessMod ? reinterpret_cast<decltype(&name)>(reinterpret_cast<void*>(GetProcAddress(g_xessMod, #name))) : nullptr

void xessLog(const char* message, xess_logging_level_t level) {
    logMsg(level >= XESS_LOGGING_LEVEL_ERROR ? 2 : level >= XESS_LOGGING_LEVEL_WARNING ? 1 : 0, "[XeSS] %s", message);
}

xess_quality_settings_t xessQuality(Quality q) {
    switch (q) {
    case Quality::NativeAA: return XESS_QUALITY_SETTING_AA;
    case Quality::UltraQuality: return XESS_QUALITY_SETTING_ULTRA_QUALITY;
    case Quality::Quality: return XESS_QUALITY_SETTING_QUALITY;
    case Quality::Balanced: return XESS_QUALITY_SETTING_BALANCED;
    case Quality::Performance: return XESS_QUALITY_SETTING_PERFORMANCE;
    default: return XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
    }
}

struct XessUpscaler : Upscaler {
    xess_context_handle_t ctx = nullptr;
    bool hdr = false;
    std::string versionText;

    ~XessUpscaler() override {
        XESS_FN(xessDestroyContext);
        if (ctx && fn_xessDestroyContext) fn_xessDestroyContext(ctx);
    }

    bool create(ID3D12Device* device, Quality q, bool hdrIn, std::string* error) {
        technique_ = Technique::Xess; quality_ = q; hdr = hdrIn;
        XESS_FN(xessGetVersion); XESS_FN(xessD3D12CreateContext); XESS_FN(xessSetLoggingCallback); XESS_FN(xessIsOptimalDriver);
        if (!fn_xessGetVersion || !fn_xessD3D12CreateContext) { if (error) *error = "libxess.dll does not export the XeSS functions"; return false; }
        xess_version_t v{};
        fn_xessGetVersion(&v);
        char b[64];
        snprintf(b, sizeof b, "XeSS-SR %u.%u.%u", v.major, v.minor, v.patch);
        versionText = b;
        xess_result_t r = fn_xessD3D12CreateContext(device, &ctx);
        if (r != XESS_RESULT_SUCCESS) {
            if (error) { snprintf(b, sizeof b, "XeSS is not supported on this GPU or driver (%d)", (int)r); *error = b; }
            ctx = nullptr;
            return false;
        }
        if (fn_xessSetLoggingCallback) fn_xessSetLoggingCallback(ctx, XESS_LOGGING_LEVEL_WARNING, xessLog);
        if (fn_xessIsOptimalDriver && fn_xessIsOptimalDriver(ctx) == XESS_RESULT_WARNING_OLD_DRIVER) logMsg(1, "XeSS: the GPU driver is older than recommended");
        return true;
    }

    bool configure(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, std::string* error) {
        XESS_FN(xessD3D12Init); XESS_FN(xessGetOptimalInputResolution);
        if (!fn_xessD3D12Init || !fn_xessGetOptimalInputResolution) return false;
        xess_quality_settings_t q = xessQuality(quality_);
        xess_2d_t out{ow, oh}, opt{}, mn{}, mx{};
        if (!rw || !rh) {
            xess_result_t r = fn_xessGetOptimalInputResolution(ctx, &out, q, &opt, &mn, &mx);
            if (r != XESS_RESULT_SUCCESS) { if (error) *error = "xessGetOptimalInputResolution failed"; return false; }
            rw = opt.x; rh = opt.y;
        }
        xess_d3d12_init_params_t ip{};
        ip.outputResolution = out;
        ip.qualitySetting = q;
        // Rule for XeSS: no responsive pixel mask (it lowered quality on the port's content).
        ip.initFlags = XESS_INIT_FLAG_INVERTED_DEPTH | (hdr ? 0 : XESS_INIT_FLAG_LDR_INPUT_COLOR);
        xess_result_t r = fn_xessD3D12Init(ctx, &ip);
        if (r != XESS_RESULT_SUCCESS) { if (error) { char b[64]; snprintf(b, sizeof b, "xessD3D12Init failed (%d)", (int)r); *error = b; } return false; }
        renderW_ = rw; renderH_ = rh; outW_ = ow; outH_ = oh;
        description_ = versionText + " " + qualityName(quality_);
        return true;
    }

    bool evaluate(ID3D12GraphicsCommandList* cmd, const Resources& res, const FrameData& f) override {
        XESS_FN(xessD3D12Execute);
        if (!ctx || !fn_xessD3D12Execute) return false;
        xess_d3d12_execute_params_t p{};
        p.pColorTexture = res.colour;
        p.pVelocityTexture = res.motion;        // particles must not have written vectors
        p.pDepthTexture = res.depth;
        p.pOutputTexture = res.output;
        p.jitterOffsetX = f.jitterX;
        p.jitterOffsetY = f.jitterY;
        p.exposureScale = f.preExposure;
        p.resetHistory = f.reset ? 1u : 0u;
        p.inputWidth = renderW_;
        p.inputHeight = renderH_;
        xess_result_t r = fn_xessD3D12Execute(ctx, cmd, &p);
        if (r != XESS_RESULT_SUCCESS) { logMsg(2, "xessD3D12Execute: %d", (int)r); return false; }
        return true;
    }

    bool resize(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) override { return configure(rw, rh, ow, oh, nullptr); }
};

} // namespace

namespace detail {

std::unique_ptr<Upscaler> createXess(const CreateParams& p, std::string* error) {
    if (!g_xessMod) g_xessMod = loadVendorDll(L"libxess.dll", L"Intel", error);
    if (!g_xessMod) return nullptr;
    auto u = std::make_unique<XessUpscaler>();
    if (!u->create(p.device, p.quality, (p.flags & kFlagHdrColour) != 0, error)) return nullptr;
    if (!u->configure(p.renderW, p.renderH, p.outW, p.outH, error)) return nullptr;
    return u;
}

} // namespace detail

} // namespace gdl::upscale
