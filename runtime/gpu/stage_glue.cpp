// SPDX-License-Identifier: BSD-3-Clause
// Registration of the upscaler module (runtime/upscale, docs/upscalers.md 16) and the post chain
// (runtime/post, docs/post_chain.md "Presenter stage") as the presenter's stages.
//
// Compiled into gdl_port only when those modules are built (GDL_HAVE_UPSCALE / GDL_HAVE_POST; the root
// CMakeLists lines are in docs/gpu_live.md "Round 4"). The callers (scene_source.cpp, platform.cpp)
// declare the four entry points weak, so the port builds and runs without this file.
//
//   install_device_provider_early()   before the first shared_context(): Streamline must start before the
//                                     port's DXGI factory exists. Called from start_scene_source(), which
//                                     main.cpp calls before the window and the board are created.
//   install_presenter_stages()        main thread, before the presenter is created (platform.cpp)
//   apply_presentation_settings(v)    any thread: menu Apply (variables as the settings bridge names them)
//   remove_presenter_stages()         after the presenter thread has stopped
//
// Variables (environment at start, or the list handed to apply_presentation_settings):
//   GDL_UPSCALER   none | dlaa | dlss_q | dlss_b | dlss_p | dlss_up | fsr_aa | fsr_q | fsr_b | fsr_p | fsr_up |
//                  xess_aa | xess_uq | xess_q | xess_b | xess_p  (the settings names dlss_quality, fsr_native,
//                  xess_native, ... are accepted too). DLSS needs Streamline from the start: a switch to DLSS
//                  in a session started without it falls back to the copy until the next start.
//   GDL_DLSS_PRESET  auto | j | k | l | m
//   GDL_MOTION_BLUR  off | low | high (per-object and camera motion blur from the scene's motion vectors, after the
//                  upscaler and before the HUD; docs/post_chain.md "Motion blur"; needs the scene source, else it does nothing)
//   GDL_CRT        off | clean | arcade_cabinet | consumer_tv | custom (GDL_CRT_PRESET = .slangp path)
//   GDL_CRT_SOURCE native | high_res | as_is      (GDL_CRT_BEAM is ignored: beam simulation and preset curvature are
//                  switched off by the user's decision of 2026-11-21, commit 7b05c6e8)
//   GDL_FRAMEGEN   off | dlss_g | fsr_fg  (vendor frame generation, docs/upscalers.md 13; off with beam simulation,
//                  suspended in menus and on source A frames; the port's interpolation renders at half the display
//                  rate while it runs)       GDL_REFLEX 0 | 1 (NVIDIA Reflex low latency; needs Streamline)
//   GDL_HDR_PAPER_WHITE, GDL_HDR_PEAK (nits), GDL_HDR_SDR_DECODE gamma22 | srgb: the post stage's HDR encode
//                  (the presenter chooses the target format from GDL_HDR, docs/gpu_live.md "Round 5")
#include "gpu_context.h"
#include "presenter_stages.h"
#ifdef GDL_HAVE_UPSCALE
#include "upscale_stage.h"
#include "sl_device.h"
#include "fsr_framegen.h"
#include "rt/rt_lighting.h"     // gdl::rt::device_supported (presentation_technique_status)
#endif
#include <atomic>
#include <cctype>
#include <cmath>
#ifdef GDL_HAVE_POST
#include "post_stage.h"
#endif
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {
using Vars = std::vector<std::pair<std::string, std::string>>;
std::mutex g_mutex;
bool g_logged_provider = false;

std::string var(const Vars* list, const char* name, const char* fallback = "") {
    if (list) for (const auto& v : *list) if (v.first == name) return v.second;
    if (const char* e = std::getenv(name)) return e;
    return fallback;
}
std::filesystem::path exe_dir() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::filesystem::path(path).parent_path();
}

#ifdef GDL_HAVE_UPSCALE
using gdl::upscale::Quality;
using gdl::upscale::Technique;
// "dlss_q" or "dlss_quality" -> technique and quality. False: not an upscaler name (none, msaa, off).
bool parse_upscaler(std::string s, gdl::upscale::StageConfig& c) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (s == "dlaa") { c.technique = Technique::Dlss; c.quality = Quality::NativeAA; return true; }
    const size_t u = s.find('_');
    if (u == std::string::npos) return false;
    const std::string t = s.substr(0, u), q = s.substr(u + 1);
    if (t == "dlss") c.technique = Technique::Dlss;
    else if (t == "fsr") c.technique = Technique::Fsr;
    else if (t == "xess") c.technique = Technique::Xess;
    else return false;
    if (q == "aa" || q == "native" || q == "nativeaa") c.quality = Quality::NativeAA;
    else if (q == "uq" || q == "ultra_quality") c.quality = Quality::UltraQuality;
    else if (q == "q" || q == "quality") c.quality = Quality::Quality;
    else if (q == "b" || q == "balanced") c.quality = Quality::Balanced;
    else if (q == "p" || q == "performance") c.quality = Quality::Performance;
    else if (q == "up" || q == "ultra_performance") c.quality = Quality::UltraPerformance;
    else return false;
    return true;
}
gdl::upscale::StageConfig upscale_config(const Vars* list, bool* wanted) {
    gdl::upscale::StageConfig c;
    *wanted = parse_upscaler(var(list, "GDL_UPSCALER", "none"), c);
    const std::string p = var(list, "GDL_DLSS_PRESET", "auto");
    if (p.size() == 1 && p[0] >= 'j' && p[0] <= 'm') c.dlssPreset = 10 + (p[0] - 'j');
    std::string mb = var(list, "GDL_MOTION_BLUR", "off");
    for (char& ch : mb) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (!gdl::upscale::parseMotionBlur(mb, c.motionBlur)) c.motionBlur = gdl::upscale::MotionBlurLevel::Off;
    // The stage runs as the copy when no upscaler is chosen, so that motion blur (like frame generation) has the
    // scene's depth and motion: asking for it creates the stage.
    if (c.motionBlur != gdl::upscale::MotionBlurLevel::Off) *wanted = true;
    return c;
}
std::unique_ptr<gdl::upscale::PresenterStage> g_upscale;
#endif

#ifdef GDL_HAVE_POST
bool post_settings(const Vars* list, gdl::post::StageSettings& s) {
    std::string look = var(list, "GDL_CRT", "off");
    if (look.empty() || look == "none") look = "off";
    if (!gdl::post::parse_look(look, s.look)) s.look = gdl::post::Look::Off;
    s.custom_preset = var(list, "GDL_CRT_PRESET");
    const std::string src = var(list, "GDL_CRT_SOURCE", "native");
    s.crt_source = src == "high_res" ? gdl::post::CrtSource::HighRes : src == "as_is" ? gdl::post::CrtSource::AsIs : gdl::post::CrtSource::Native;
    s.chain.beam.enabled = false;
    s.chain.preset_curvature = false;
    s.chain.curvature = 0;
    // HDR encode of the chain (used when the presenter hands it an HDR10 / scRGB target)
    s.chain.paper_white_nits = std::strtof(var(list, "GDL_HDR_PAPER_WHITE", "200").c_str(), nullptr);
    s.chain.peak_nits = std::strtof(var(list, "GDL_HDR_PEAK", "1000").c_str(), nullptr);
    if (!(s.chain.paper_white_nits > 0)) s.chain.paper_white_nits = 200.0f;
    if (!(s.chain.peak_nits > 0)) s.chain.peak_nits = 1000.0f;
    s.chain.sdr_decode_gamma = var(list, "GDL_HDR_SDR_DECODE", "gamma22") == "srgb" ? 0.0f : 2.2f;
    s.native_grid = var(list, "GDL_NATIVE_GRID", "0") == "1";   // F10 stock view (runtime/platform.cpp)
    return s.look != gdl::post::Look::Off || s.chain.beam.enabled || s.native_grid;
}
std::string preset_dir() {
    if (const char* e = std::getenv("GDL_CRT_PRESET_DIR")) return e;
    std::error_code ec;
    const auto release = exe_dir() / "presets";
    if (std::filesystem::exists(release / "consumer_tv.slangp", ec)) return release.string();
    // development tree: <repo>/presets (the presets reference ../third_party/slang-shaders)
    const auto source = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "presets";
    if (std::filesystem::exists(source / "consumer_tv.slangp", ec)) return source.string();
    return (std::filesystem::current_path(ec) / "presets").string();
}
std::unique_ptr<gdl::post::PresenterPostStage> g_post;
#endif

// ---- frame generation and Reflex (docs/upscalers.md 12-13, docs/gpu_live.md "Round 5")
// GDL_FRAMEGEN off | dlss_g | fsr_fg, GDL_REFLEX 0 | 1. Read once at start (the Streamline features and the
// swap-chain provider are chosen before the device exists); a menu change applies to the swap chain at the
// next options change / resize as far as the session's Streamline start allows.
enum class FrameGen { Off, Dlss, Fsr };
FrameGen parse_framegen(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (s == "dlss_g" || s == "dlssg" || s == "dlss-g" || s == "dlss") return FrameGen::Dlss;
    if (s == "fsr_fg" || s == "fsrfg" || s == "fsr" || s == "fsr3") return FrameGen::Fsr;
    return FrameGen::Off;
}
const char* framegen_name(FrameGen f) { return f == FrameGen::Dlss ? "dlss_g" : f == FrameGen::Fsr ? "fsr_fg" : "off"; }
bool flag(const Vars* list, const char* name) { const std::string v = var(list, name, "0"); return !v.empty() && v != "0" && v != "off" && v != "false"; }

#ifdef GDL_HAVE_UPSCALE
// Wraps the module's PresenterDeviceProvider (final, read-only here) and adds what the presenter asks
// through gpu_context.h: whether a generator is loaded / ran on the last frame, the menu gate, Reflex.
class GlueProvider final : public gdl::gpu::DeviceProvider {
public:
    gdl::upscale::PresenterDeviceProvider inner;
    // always: Streamline with DLSS-G and Reflex loaded at every window start (GDL_STREAMLINE_ALWAYS, set by
    // main.cpp when the files are there), so the options can switch DLSS, DLSS-G and Reflex without a restart.
    void configure(bool streamline, FrameGen fg, bool reflex, bool always = false) {
        use_streamline_ = streamline; requested_ = fg; reflex_ = reflex; always_ = always;
        // Without DLSS-G at start, Streamline starts in the background (manual hooking) so that its 3-4 s of NVIDIA
        // start-up does not hold back the first picture; DLSS-G then needs a restart, as before "always".
        // GDL_STREAMLINE_SYNC=1 keeps the start before the device (comparison).
        const bool deferred = streamline && fg != FrameGen::Dlss && !flag(nullptr, "GDL_STREAMLINE_SYNC");
        inner.configure(streamline, /*loadFrameGeneration*/ streamline && (fg == FrameGen::Dlss || reflex || always), deferred,
                        /*loadReflex*/ reflex || always);
        inner.set_frame_generation(fg == FrameGen::Dlss ? gdl::upscale::FrameGeneration::Dlss :
                                   fg == FrameGen::Fsr ? gdl::upscale::FrameGeneration::Fsr : gdl::upscale::FrameGeneration::Off);
    }
    // Runtime change (menu): beam simulation on forces it off; switching between generators needs a new swap
    // chain (the presenter recreates it at the next options change), DLSS-G needs the session's Streamline start.
    void set_requested(FrameGen fg, const char* why_off) {
        std::lock_guard lock(mutex_);
        forced_off_ = why_off ? why_off : "";
        FrameGen effective = why_off ? FrameGen::Off : fg;
        if (effective == FrameGen::Dlss && !(inner.streamline_active() && dlssg_loaded_)) {
            forced_off_ = inner.streamline_active() ? "DLSS-G was not loaded at start (restart with frame generation set to DLSS-G)"
                                                    : "Streamline is not running (" + (inner.streamline_error().empty() ? std::string("not started") : inner.streamline_error()) + ")";
            effective = FrameGen::Off;
        }
        if (effective == FrameGen::Fsr) {
            std::string reason;
            if (!gdl::upscale::fsrfg::available(&reason)) { forced_off_ = "FSR frame generation unavailable: " + reason; effective = FrameGen::Off; }
        }
        requested_ = fg; effective_ = effective;
        inner.set_frame_generation(effective == FrameGen::Dlss ? gdl::upscale::FrameGeneration::Dlss :
                                   effective == FrameGen::Fsr ? gdl::upscale::FrameGeneration::Fsr : gdl::upscale::FrameGeneration::Off);
    }
    void set_reflex(bool on) { reflex_ = on; reflex_dirty_ = true; }
    void set_stage(gdl::upscale::PresenterStage* s) { stage_.store(s); inner.set_stage(s); }

    void startup() override {
        inner.startup();
        const bool active = gdl::upscale::streamline::active();
        dlssg_loaded_ = active && (requested_ == FrameGen::Dlss || reflex_ || always_);
        set_requested(requested_, nullptr);
        reflex_dirty_ = true;
    }
    void device_created(ID3D12Device* d) override { inner.device_created(d); }
    uint32_t state_generation() override { return inner.state_generation(); }
    HRESULT create_factory(UINT flags, REFIID riid, void** f) override { return inner.create_factory(flags, riid, f); }
    HRESULT create_device(IUnknown* a, D3D_FEATURE_LEVEL l, REFIID riid, void** d) override { return inner.create_device(a, l, riid, d); }
    gdl::gpu::SwapChainKind swap_chain_kind() override { return inner.swap_chain_kind(); }
    HRESULT create_swap_chain(IDXGIFactory2* f, ID3D12CommandQueue* q, HWND w, const DXGI_SWAP_CHAIN_DESC1& d, gdl::gpu::SwapChainKind k, IDXGISwapChain4** c) override {
        const HRESULT hr = inner.create_swap_chain(f, q, w, d, k, c);
        std::lock_guard lock(mutex_);
        // the inner provider falls back to a plain / Streamline swap chain when the FSR one cannot be made
        kind_ = inner.current_swap_chain_kind();
        chain_ = SUCCEEDED(hr);
        return hr;
    }
    void swap_chain_created(ID3D12Device* d, uint32_t w, uint32_t h, DXGI_FORMAT f) override {
        format_ = f; inner.swap_chain_created(d, w, h, f);
    }
    void swap_chain_releasing() override { active_.store(false); inner.swap_chain_releasing(); }
    void swap_chain_released() override { inner.swap_chain_released(); std::lock_guard lock(mutex_); chain_ = false; }
    void begin_frame(uint32_t n) override {
        frame_ = n;
        // Streamline came up in the background: Reflex can be applied now.
        if (const bool sl = inner.streamline_active(); sl != streamline_seen_) { streamline_seen_ = sl; reflex_dirty_ = true; }
        if (reflex_dirty_.exchange(false)) apply_reflex();
        inner.begin_frame(n);
    }
    void marker(gdl::gpu::FrameMarker m) override { inner.marker(m); }
    void picture_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h) override { inner.picture_rect(x, y, w, h); }
    void before_execute(ID3D12GraphicsCommandList* cmd) override {
        const bool allowed = !overlay_.load();
        inner.set_frame_generation_allowed(allowed);
        inner.before_execute(cmd);
        // What the inner provider decided, recomputed from the same inputs: temporal frame data of this frame
        // (source B through the upscale stage), no menu, a generator loaded for this swap chain.
        gdl::upscale::FrameData f; gdl::gpu::GpuImage in; uint64_t index = 0;
        gdl::upscale::PresenterStage* s = stage_.load();
        const bool temporal = s && s->last_frame(f, in, index) && static_cast<uint32_t>(index) == frame_;
        const bool loaded = frame_generation_requested();
        bool on = loaded && temporal && allowed;
        if (loaded) { if (!temporal) ++suspended_source_; else if (!allowed) ++suspended_menu_; }
        // DLSS-G stops generating without the focus (Streamline: "window not focused"); its own count says so.
        if (on && effective() == FrameGen::Dlss && (++state_poll_ % 30) == 0) {
            gdl::upscale::streamline::FrameGenerationState st{};
            if (gdl::upscale::streamline::frameGenerationState(st)) dlssg_generating_ = st.framesPresented >= 2;
        }
        if (on && effective() == FrameGen::Dlss && !dlssg_generating_) { on = false; ++not_generating_; }
        if (on != active_.load()) { ++transitions_; if (on) ++enables_; }
        active_.store(on);
        if (on) ++generated_from_;
    }
    void shutdown() override { inner.shutdown(); }
    // Before a swap chain exists (the presenter asks while creating it): what the next one will be.
    bool frame_generation_requested() override {
        std::lock_guard lock(mutex_);
        if (effective_ == FrameGen::Fsr) return chain_ ? inner.frame_generation_ready() : inner.swap_chain_kind() == gdl::gpu::SwapChainKind::fsr_frame_generation;
        if (effective_ == FrameGen::Dlss) return inner.streamline_active();
        return false;
    }
    bool frame_generation_active() override { return active_.load(); }
    bool generator_paces() override { std::lock_guard lock(mutex_); return effective_ == FrameGen::Dlss; }
    void display_rate(double hz) override { if (hz > 1 && std::abs(hz - hz_) > 0.01) { hz_ = hz; reflex_dirty_ = true; } }
    void frame_conditions(bool overlay_visible) override { overlay_.store(overlay_visible); }
    std::string status_text() override {
        std::lock_guard lock(mutex_);
        char t[512];
        gdl::upscale::streamline::FrameGenerationState st{};
        const bool have_state = effective_ == FrameGen::Dlss && gdl::upscale::streamline::frameGenerationState(st);
        std::snprintf(t, sizeof t, "FRAMEGEN requested %s effective %s%s%s; Streamline %s; Reflex setting %s%s; frames generated-from %llu, suspended (source A / no inputs) %llu, suspended (menu) %llu, on/off transitions %llu (%llu on), DLSS-G not generating (no focus) %llu%s",
                      framegen_name(requested_), framegen_name(effective_), forced_off_.empty() ? "" : " (off: ", forced_off_.empty() ? "" : (forced_off_ + ")").c_str(),
                      gdl::upscale::streamline::active() ? "active" : "not active", reflex_ ? "on" : "off", reflex_note_.c_str(),
                      (unsigned long long)generated_from_, (unsigned long long)suspended_source_, (unsigned long long)suspended_menu_,
                      (unsigned long long)transitions_, (unsigned long long)enables_, (unsigned long long)not_generating_,
                      have_state ? (std::string("; DLSS-G presented/rendered ") + std::to_string(st.framesPresented) + " status " + std::to_string(st.status)).c_str() : "");
        return t;
    }
    FrameGen effective() { std::lock_guard lock(mutex_); return effective_; }
    std::string forced_off() { std::lock_guard lock(mutex_); return forced_off_; }

private:
    // Reflex: low latency while asked for or while DLSS-G runs (it requires it); the frame limit is half the
    // display rate while DLSS-G is the generator (it doubles to the display rate), none otherwise.
    void apply_reflex() {
        if (!gdl::upscale::streamline::active()) { std::lock_guard lock(mutex_); reflex_note_ = reflex_ ? " (Streamline not running)" : ""; return; }
        FrameGen e; { std::lock_guard lock(mutex_); e = effective_; }
        const uint32_t limit = e == FrameGen::Dlss && hz_ > 1 ? static_cast<uint32_t>(2e6 / hz_) : 0;
        const bool ok = gdl::upscale::streamline::setReflex(reflex_ || e == FrameGen::Dlss ? 1 : 0, limit);
        const std::string note = ok ? (limit ? " (frame limit " + std::to_string(limit) + " us)" : std::string()) : " (setReflex failed)";
        std::lock_guard lock(mutex_);   // status_text() reads it from another thread
        reflex_note_ = note;
    }
    std::mutex mutex_;
    bool use_streamline_ = false, dlssg_loaded_ = false, always_ = false;
    std::atomic<bool> reflex_{false}, reflex_dirty_{false}, overlay_{false}, active_{false};
    FrameGen requested_ = FrameGen::Off, effective_ = FrameGen::Off;
    std::string forced_off_, reflex_note_;
    std::atomic<gdl::upscale::PresenterStage*> stage_{nullptr};
    gdl::gpu::SwapChainKind kind_ = gdl::gpu::SwapChainKind::plain;
    DXGI_FORMAT format_ = DXGI_FORMAT_R8G8B8A8_UNORM;
    uint32_t frame_ = 0;
    double hz_ = 0;
    bool chain_ = false, dlssg_generating_ = true, streamline_seen_ = false;
    uint32_t state_poll_ = 0;
    uint64_t not_generating_ = 0;
    uint64_t generated_from_ = 0, suspended_source_ = 0, suspended_menu_ = 0, transitions_ = 0, enables_ = 0;
};
GlueProvider* g_glue = nullptr;     // lives until process exit (never destroyed)
#endif
std::atomic<bool> g_stages_installed{false};   // install_presenter_stages ran: the shared device exists
#ifdef GDL_HAVE_UPSCALE
struct UpscaleEnumerateCache {
    std::mutex mutex;
    bool started = false;
    bool ready = false;
    std::future<std::vector<gdl::upscale::Availability>> job;
    std::vector<gdl::upscale::Availability> list;
    ~UpscaleEnumerateCache() { if (job.valid()) job.wait(); }
};
UpscaleEnumerateCache& upscale_enum_cache() { static UpscaleEnumerateCache c; return c; }
void start_upscale_enumerate_prewarm() {
    try {
        gdl::gpu::GpuContext& ctx = gdl::gpu::shared_context();
        if (!ctx.adapter) return;
        DXGI_ADAPTER_DESC1 ad{};
        if (FAILED(ctx.adapter->GetDesc1(&ad))) return;
        const LUID luid = ctx.adapter_luid;
        const uint32_t vendor = ad.VendorId;
        auto& c = upscale_enum_cache();
        std::lock_guard lock(c.mutex);
        if (c.started || c.ready) return;
        c.started = true;
        c.job = std::async(std::launch::async, [luid, vendor]() {
            return gdl::upscale::enumerate(luid, vendor);
        });
    } catch (const std::exception&) {
        // Device not ready yet; presentation_technique_status will enumerate on demand.
    }
}
#endif
// Frame generation wanted at start and why it is off (also without the upscale module).
const char* framegen_block_reason(const Vars* list) {

    return nullptr;
}

// Create what the settings ask for and is not there yet; reconfigure what is. Main thread.
void apply(const Vars* list) {
    std::lock_guard lock(g_mutex);
#ifdef GDL_HAVE_UPSCALE
    {
        bool wanted = false;
        const gdl::upscale::StageConfig c = upscale_config(list, &wanted);
        // Frame generation takes its frame data (camera, depth, motion of the displayed frame) from the upscale
        // stage: with no upscaler selected the stage runs as the copy (technique None) so that the data exists.
        if (g_glue) {
            // the provider decides what can run once Streamline / the device exist (startup)
            gdl::gpu::shared_context();
            const char* block = framegen_block_reason(list);
            const FrameGen asked = parse_framegen(var(list, "GDL_FRAMEGEN", "off"));
            // Failsafe: a settings file that asks for DLSS Frame Generation on a card Streamline says cannot run it
            // (below RTX 40, old driver) never reaches the swap chain.
            static std::string unsupported;
            if (!block && asked == FrameGen::Dlss && gdl::upscale::streamline::active()) {
                const gdl::upscale::streamline::Support sup = gdl::upscale::streamline::support(gdl::gpu::shared_context().adapter_luid);
                if (!sup.frameGeneration) { unsupported = "DLSS Frame Generation cannot run on this graphics card: " + sup.frameGenerationReason; block = unsupported.c_str(); }
            }
            g_glue->set_requested(asked, block);
            g_glue->set_reflex(flag(list, "GDL_REFLEX"));
            if (g_glue->effective() != FrameGen::Off) wanted = true;
        }
        if (wanted && !g_upscale) {
            gdl::gpu::GpuContext& ctx = gdl::gpu::shared_context();
            DXGI_ADAPTER_DESC1 ad{}; ctx.adapter->GetDesc1(&ad);
            g_upscale = std::make_unique<gdl::upscale::PresenterStage>(ctx.device, ctx.queue, ctx.adapter_luid, ad.VendorId);
            if (g_glue) g_glue->set_stage(g_upscale.get());
        }
        if (g_upscale) {
            g_upscale->set_config(c);     // technique None: the stage copies (no jitter requested), so MSAA returns
            gdl::gpu::set_upscale_stage(g_upscale.get());
        }
    }
#endif
#ifdef GDL_HAVE_POST
    {
        gdl::post::StageSettings s;
        const bool wanted = post_settings(list, s);
        if (wanted && !g_post) {
            gdl::gpu::GpuContext& ctx = gdl::gpu::shared_context();
            gdl::post::PresenterPostStage::Init init;
            init.runtime_dir = exe_dir().wstring();
            init.preset_dir = preset_dir();
            init.settings = s;
            g_post = std::make_unique<gdl::post::PresenterPostStage>(ctx.device, ctx.queue, std::move(init));
        } else if (g_post) {
            g_post->configure(s);
        }
        // Registered only while a look or the beam is on: a registered post stage makes the presenter draw every
        // refresh. Unregistering keeps the object (the presenter thread may be inside frame() right now).
        gdl::gpu::set_post_stage(wanted && g_post ? g_post.get() : nullptr);
    }
#endif
}
}

namespace gdl::gpu {
void install_device_provider_early() {
#ifdef GDL_HAVE_UPSCALE
    std::lock_guard lock(g_mutex);
    if (g_glue) return;
    bool wanted = false;
    const upscale::StageConfig c = upscale_config(nullptr, &wanted);
    const FrameGen fg = framegen_block_reason(nullptr) ? FrameGen::Off : parse_framegen(var(nullptr, "GDL_FRAMEGEN", "off"));
    const bool reflex = flag(nullptr, "GDL_REFLEX");
    // Streamline when DLSS, DLSS-G or Reflex is asked for at start: it routes the port's factory and device
    // through its interposer, which nothing else needs. FSR, XeSS and FSR frame generation run on the plain
    // device; FSR frame generation still needs this provider for its swap chain.
    const bool always = flag(nullptr, "GDL_STREAMLINE_ALWAYS");
    const bool streamline = (wanted && c.technique == upscale::Technique::Dlss) || fg == FrameGen::Dlss || reflex || always;
    if (const char* why = framegen_block_reason(nullptr); why && parse_framegen(var(nullptr, "GDL_FRAMEGEN", "off")) != FrameGen::Off && std::getenv("GDL_PRESENT_LOG"))
        std::fprintf(stderr, "FRAMEGEN requested %s: off, %s\n", var(nullptr, "GDL_FRAMEGEN", "off").c_str(), why);
    // Always install GlueProvider when compiled with upscale support: with streamline=false and fg=Off it is a
    // plain passthrough with zero Streamline/DLL load, and lets players enable FSR Frame Generation live in Options.
    // The module's own messages (why Streamline, DLSS or a DLL was refused) go to stderr with GDL_PRESENT_LOG.
    if (std::getenv("GDL_PRESENT_LOG")) upscale::setLogCallback([](int level, const char* message) { std::fprintf(stderr, "UPSCALE module[%d]: %s\n", level, message); });
    g_glue = new GlueProvider();
    g_glue->configure(streamline, fg, reflex, always);
    set_device_provider(g_glue);
    if (!g_logged_provider && std::getenv("GDL_PRESENT_LOG")) {
        g_logged_provider = true;
        std::fprintf(stderr, "UPSCALE device provider installed (Streamline %s, frame generation %s, Reflex %s)\n", streamline ? "on" : "off", framegen_name(fg), reflex ? "on" : "off");
    }
#endif
}
void install_presenter_stages() {
    apply(nullptr);
    g_stages_installed.store(true);
#ifdef GDL_HAVE_UPSCALE
    start_upscale_enumerate_prewarm();
#endif
}
// What this PC's graphics card can really run, for the options menu (which greys what it cannot): `name` is an aa_mode
// or frame_generation value, "reflex" or "ray_tracing". 1 yes, 0 no (*reason says why, in plain words), -1 not known
// (no device yet, Streamline still starting, or a feature this session did not load). Never creates the device. UI thread.
int presentation_technique_status(const std::string& name, std::string* reason) {
    if (!g_stages_installed.load()) return -1;      // the presenter (and with it the shared device) does not exist yet
    auto no = [&](std::string why) { if (reason) *reason = std::move(why); return 0; };
    GpuContext* ctx = nullptr;
    try { ctx = &shared_context(); } catch (const std::exception&) { return -1; }
    if (!ctx->device || !ctx->adapter) return -1;
    if (name == "ray_tracing") {
        static int state = -1; static std::string why;
        if (state < 0) state = gdl::rt::device_supported(ctx->device, &why) ? 1 : 0;
        return state ? 1 : no(why);
    }
#ifdef GDL_HAVE_UPSCALE
    DXGI_ADAPTER_DESC1 ad{};
    if (FAILED(ctx->adapter->GetDesc1(&ad))) return -1;
    const bool dlss_g = name == "dlss_g", reflex = name == "reflex";
    if (name == "dlaa" || name.rfind("dlss_", 0) == 0 || reflex) {
        if (ad.VendorId != 0x10DE)
            return no(reflex ? "NVIDIA Reflex needs an NVIDIA graphics card" :
                      dlss_g ? "DLSS Frame Generation needs an NVIDIA GeForce RTX 40 series or newer graphics card" :
                               "DLSS needs an NVIDIA GeForce RTX graphics card");
        // GeForce GTX has no DLSS; DLSS Frame Generation starts at the RTX 40 series. Read from the card's name, because
        // Streamline can only be asked about frame generation in a session that loaded it.
        std::string card; for (const wchar_t* c = ad.Description; *c; ++c) card.push_back(*c < 128 ? static_cast<char>(*c) : '?');
        if (!reflex && card.find("GeForce GTX") != std::string::npos) return no("DLSS needs an NVIDIA GeForce RTX graphics card (this is a " + card + ")");
        if (dlss_g) {
            if (const size_t at = card.find("GeForce RTX "); at != std::string::npos) {
                const int model = std::atoi(card.c_str() + at + 12);
                if (model >= 1000 && model < 4000) return no("DLSS Frame Generation needs a GeForce RTX 40 series or newer (this is a " + card + ")");
            }
        }
        namespace sl = gdl::upscale::streamline;
        GlueProvider* glue = nullptr; { std::lock_guard lock(g_mutex); glue = g_glue; }
        if (!sl::active()) {
            if (sl::startPending() || !glue) return -1;
            const std::string err = glue->inner.streamline_error();
            return err.empty() ? -1 : no("NVIDIA Streamline did not start (" + err + ")");
        }
        static std::mutex cache_mutex; static uint32_t cached_gen = 0; static sl::Support cached;
        sl::Support sup;
        { std::lock_guard lock(cache_mutex);
          if (cached_gen != sl::generation()) { cached = sl::support(ctx->adapter_luid); cached_gen = sl::generation(); }
          sup = cached; }
        const bool ok = dlss_g ? sup.frameGeneration : reflex ? sup.reflex : sup.dlss;
        if (ok) return 1;
        const std::string& why = dlss_g ? sup.frameGenerationReason : reflex ? sup.reflexReason : sup.dlssReason;
        if (why.find("started without") != std::string::npos) return -1;   // not loaded this session: nothing known
        return no((dlss_g ? "this graphics card or driver cannot run DLSS Frame Generation: " : reflex ? "this graphics card or driver cannot run NVIDIA Reflex: " :
                            "this graphics card or driver cannot run DLSS: ") + why);
    }
    const bool fsr = name.rfind("fsr_", 0) == 0, xess = name.rfind("xess_", 0) == 0;
    if (fsr || xess) {
        // File present and signed by its vendor (pre-warmed asynchronously at startup; waits here only if still running).
        auto& c = upscale_enum_cache();
        std::vector<upscale::Availability> snapshot;
        {
            std::lock_guard lock(c.mutex);
            if (!c.ready) {
                if (c.job.valid()) c.list = c.job.get();
                else c.list = upscale::enumerate(ctx->adapter_luid, ad.VendorId);
                c.started = true;
                c.ready = true;
            }
            snapshot = c.list;
        }
        for (const upscale::Availability& a : snapshot)
            if (a.technique == (fsr ? upscale::Technique::Fsr : upscale::Technique::Xess)) return a.available ? 1 : no(a.reason);
        return -1;
    }
#endif
    return -1;
}
void apply_presentation_settings(const std::vector<std::pair<std::string, std::string>>& variables) { apply(&variables); }
void remove_presenter_stages() {
    std::lock_guard lock(g_mutex);
#ifdef GDL_HAVE_POST
    if (g_post && std::getenv("GDL_PRESENT_LOG")) {
        const post::PresenterPostStage::Status st = g_post->status();
        std::fprintf(stderr, "POST stage: runtime %s (%s); active preset \"%s\"; loads=%llu failures=%llu%s%s; frames=%llu new images=%llu; beam span %.5f, clock from presenter %d, resyncs %llu, missed refreshes %llu\n",
                     st.runtime_available ? "available" : "missing", st.runtime_version.c_str(), st.active_preset.c_str(),
                     (unsigned long long)st.preset_loads, (unsigned long long)st.preset_failures, st.last_error.empty() ? "" : "; last error: ",
                     st.last_error.c_str(), (unsigned long long)st.frames, (unsigned long long)st.new_images, st.span, int(st.clock_from_presenter),
                     (unsigned long long)st.clock_resyncs, (unsigned long long)st.missed_refreshes);
    }
    set_post_stage(nullptr);
    g_post.reset();
#endif
#ifdef GDL_HAVE_UPSCALE
    if (g_upscale && std::getenv("GDL_PRESENT_LOG")) {
        const upscale::StageStatus st = g_upscale->status();
        std::fprintf(stderr, "UPSCALE stage: requested %s active %s quality %s render %ux%u output %ux%u; %s%s%s; evaluations=%llu pass-through=%llu copies=%llu resets=%llu recreations=%llu failures=%llu\n",
                     upscale::techniqueName(st.requested), upscale::techniqueName(st.active), upscale::qualityName(st.quality), st.renderW, st.renderH,
                     st.outW, st.outH, st.description.c_str(), st.fallbackReason.empty() ? "" : "; fallback: ", st.fallbackReason.c_str(),
                     (unsigned long long)st.evaluations, (unsigned long long)st.passThrough, (unsigned long long)st.copies, (unsigned long long)st.resets,
                     (unsigned long long)st.recreations, (unsigned long long)st.failures);
        std::fprintf(stderr, "UPSCALE motion blur: level %s blurred=%llu reset=%llu held=%llu%s%s; frame generation inputs: hud-free %llu without %llu\n",
                     upscale::motionBlurName(st.motionBlur), (unsigned long long)st.motionBlurFrames, (unsigned long long)st.motionBlurReset,
                     (unsigned long long)st.motionBlurHeld, st.motionBlurError.empty() ? "" : "; error: ", st.motionBlurError.c_str(),
                     (unsigned long long)st.hudFreeFrames, (unsigned long long)st.hudFreeMissing);
    }
    if (g_glue && std::getenv("GDL_PRESENT_LOG")) std::fprintf(stderr, "%s\n", g_glue->status_text().c_str());
    set_upscale_stage(nullptr);
    if (g_glue) g_glue->set_stage(nullptr);
    g_upscale.reset();
#endif
}
}
