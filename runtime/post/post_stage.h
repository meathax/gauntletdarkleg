// SPDX-License-Identifier: BSD-3-Clause
// The post chain (post_chain.h) as the presenter's PostStage
// (runtime/gpu/presenter_stages.h): CRT presets through librashader, the
// native beam simulator, simple adjustments and the SDR / HDR10 / scRGB
// encode, on the live game.
//
// Threads:
//   any thread        configure(), set_parameter(), clear_parameter(s)(),
//                     reset_history(), status(), wait_until_loaded().
//                     Changes are queued and take effect at the start of the
//                     next frame() (a frame boundary).
//   preset thread     owned by the stage: compiles presets and builds their
//                     filter chains (0.1 s to 8 s) so the presenter never
//                     stalls on a preset change or a hot reload; the old look
//                     keeps running until the new one is ready.
//   presenter thread  frame() only. Never waits for the GPU.
//
// docs/post_chain.md, section "Presenter stage", is the integration guide.
#pragma once

#include "presenter_stages.h"   // first: gpu_context.h sets NOMINMAX before windows.h
#include "post_chain.h"

#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace gdl::post {

// What the settings menu offers as "CRT / post look".
enum class Look : uint32_t {
    Off = 0,        // no shader preset: the picture scaled with the pass-through filter, adjustments still apply
    Clean,          // no shader preset: sharp-bilinear and contrast-adaptive sharpening 0.25 (unless set higher)
    ArcadeCabinet,  // presets/arcade_medium_res*.slangp: the cabinet's 27" medium-resolution monitor
                    // (4K variant from 1800 output lines up, 1080p/1440p variant below, HDR variant for HDR10/scRGB)
    ConsumerTV,     // presets/consumer_tv.slangp: a 27" home shadow-mask TV fed RGB (an interpretation)
    Royale, Kurozumi, Guest, GuestHD, Lottes, Zfast,
    Custom,         // any RetroArch .slangp (StageSettings::custom_preset)
};
const char* look_name(Look look);                       // "off", "clean", "arcade_cabinet", "consumer_tv", "custom"
bool parse_look(const std::string& name, Look& look);   // also accepts the settings.h names (none, arcade_medium_res*)

// Which picture the CRT preset is given when the image is larger than the
// arcade grid (source B, or source A above 1x). Ignored without a preset.
enum class CrtSource : uint32_t {
    Native = 0,     // box-downsampled in linear light to the arcade grid (384 lines, width by aspect):
                    // the tube's resolving power, anti-aliased (docs/post_chain.md "Higher-resolution sources" b)
    HighRes,        // full width on a 384-line scan structure (c): the "sharp" option
    AsIs,           // the full image into the preset (d); only presets made for it look right
};

struct StageSettings {
    Look look = Look::Off;
    std::string custom_preset;           // UTF-8 path of a .slangp, for Look::Custom
    CrtSource crt_source = CrtSource::Native;
    bool hot_reload = false;             // re-check preset files once a second and reload on change
    double beam_display_hz = 0;          // beam simulator: display rate to assume; 0 = the presenter's FrameTime
    float aspect_override = 0;           // >0: show the picture at this aspect instead of GpuImage::aspect
    bool native_grid = false;            // no preset: point-sample a larger picture to the arcade grid (F10 stock view)

    // Everything else: gamma, saturation, brightness, contrast, sharpen,
    // curvature, corners, bezel, integer scale, pass-through filter, beam
    // (enabled, gain, gamma, LCD anti-retention), paper white, peak, SDR
    // decode gamma, expand gamut, auto progressive fix, preset curvature,
    // viewport mode.
    // Set by the stage per frame and ignored here: source_mode, base_width,
    // base_height, base_aspect, display_aspect (see aspect_override) and
    // color_space (taken from the render target).
    Settings chain;
};

class PresenterPostStage final : public gdl::gpu::PostStage {
public:
    struct Init {
        std::wstring runtime_dir;    // folder with librashader.dll / dxcompiler.dll; empty = the executable's folder
        std::string preset_dir;      // folder with the project presets (arcade_medium_res*.slangp, consumer_tv.slangp)
        StageSettings settings;      // initial settings (the first preset starts building at once)
    };
    // `device` and `queue`: the presenter's (gdl::gpu::shared_context()); they must outlive the stage.
    PresenterPostStage(ID3D12Device* device, ID3D12CommandQueue* queue, Init init);
    // Unregister the stage (gdl::gpu::set_post_stage(nullptr)) before destroying it.
    // Waits for the GPU once (a filter chain is released).
    ~PresenterPostStage() override;
    PresenterPostStage(const PresenterPostStage&) = delete;
    PresenterPostStage& operator=(const PresenterPostStage&) = delete;

    // ---- any thread -------------------------------------------------------
    void configure(const StageSettings& settings);
    StageSettings configuration() const;
    // Preset parameter overrides (see PostChain::set_parameter); they survive
    // preset changes and reloads and are kept per name.
    void set_parameter(const std::string& name, float value);
    void clear_parameter(const std::string& name);
    void clear_parameters();
    // Drop shader and beam history at the next frame (state load, level cut).
    void reset_history();

    struct Status {
        bool runtime_available = false;
        std::string runtime_version;
        std::string active_preset;       // path of the preset in use; empty = pass-through
        std::string wanted_preset;       // path the current settings ask for
        bool loading = false;            // wanted != active and the preset thread is working on it
        std::string last_error;          // last preset load error (the previous look keeps running)
        uint64_t preset_loads = 0, preset_failures = 0, hot_reloads = 0;
        std::vector<Parameter> parameters;   // of the active preset
        Stats chain;                     // PostChain statistics after the last frame
        uint64_t frames = 0, new_images = 0;
        double source_clock = 0;         // beam simulator: emulated scanouts at the start of the last refresh
        double span = 0;                 // beam simulator: emulated scanouts per display refresh (0 = off)
        bool clock_from_presenter = false;   // FrameTime carried the simulation clock
        uint64_t clock_resyncs = 0;      // beam clock re-anchored after a jump
        uint64_t missed_refreshes = 0;   // display refreshes with no frame() call (from FrameTime::display_time)
        OutputColorSpace color_space = OutputColorSpace::SDR;
    };
    Status status() const;
    // Tools and tests: block until the wanted preset is active or failed.
    bool wait_until_loaded(double timeout_seconds);

    // Resolve a look to a preset path (empty = pass-through).
    static std::string preset_for(Look look, const std::string& preset_dir, const std::string& custom,
                                  uint32_t target_height, OutputColorSpace color_space);
    // Colour space the presenter's target asks for. Formats alone are ambiguous
    // for R10G10B10A2 (SDR 10-bit or HDR10); see RenderTarget::color_space in the docs.
    static OutputColorSpace color_space_for(DXGI_FORMAT format, int dxgi_color_space /* -1 = unknown */);

    // ---- presenter thread -------------------------------------------------
    void frame(const gdl::gpu::FrameTime& time, ID3D12GraphicsCommandList* cmd, const gdl::gpu::GpuImage* new_image,
               const gdl::gpu::GpuImage& current, const gdl::gpu::RenderTarget& target) override;

    // The chain itself, for tools on the presenter thread (statistics, read-only use).
    PostChain& chain() { return *chain_; }

private:
    void worker();
    void apply_pending(uint32_t target_height, OutputColorSpace cs);
    void per_image_settings(const gdl::gpu::GpuImage& img, OutputColorSpace cs, const gdl::gpu::RenderTarget& target);
    void apply_adjust(Settings& s, const gdl::gpu::RenderTarget& target, float already_sharpened) const;
    RefreshTiming beam_timing(const gdl::gpu::FrameTime& time, const gdl::gpu::GpuImage* new_image,
                              const gdl::gpu::GpuImage& current, double provided_clock);

    std::unique_ptr<PostChain> chain_;
    std::string preset_dir_;

    // Shared with other threads (mutex_).
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    StageSettings pending_settings_;
    bool settings_dirty_ = true;
    std::vector<std::pair<std::string, std::optional<float>>> pending_params_;   // nullopt = clear
    bool clear_all_params_ = false;
    bool reset_pending_ = false;
    std::string want_path_;              // preset the presenter thread asks the worker for
    uint64_t want_gen_ = 0;
    std::unique_ptr<PreparedPreset> ready_;
    uint64_t ready_gen_ = 0;
    std::string ready_error_;
    bool ready_failed_ = false;
    bool stop_ = false;
    Status status_;
    std::thread thread_;

    // Presenter thread only.
    StageSettings cfg_;
    std::string active_path_;
    uint64_t requested_gen_ = 0;
    bool installed_any_ = false;
    bool need_process_ = true;
    SourceMode last_mode_ = SourceMode::AsIs;
    uint32_t last_base_w_ = 0, last_base_h_ = 0;
    float last_aspect_ = 0;
    ID3D12Resource* last_color_ = nullptr;   // the image the chain holds
    uint64_t last_seq_ = ~0ull;
    uint32_t last_w_ = 0, last_h_ = 0;
    bool clock_valid_ = false;
    double clock_ = 0, last_span_ = 0, last_display_time_ = 0;
    uint64_t missed_refreshes_ = 0;
    uint64_t frames_ = 0, new_images_ = 0, clock_resyncs_ = 0;
};

}  // namespace gdl::post
