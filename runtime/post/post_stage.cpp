// SPDX-License-Identifier: BSD-3-Clause
// PresenterPostStage: the post chain as the presenter's PostStage. See post_stage.h.
#include "post_stage.h"

#include "../perf_hub.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace gdl::post {

namespace {

using Clock = std::chrono::steady_clock;

// Optional fields that docs/post_chain.md proposes for presenter_stages.h.
// The stage uses them when the header has them and falls back otherwise, so
// it builds against the header before and after the change.
template <class T> double provided_source_clock(const T& t) {
    if constexpr (requires { t.source_clock; }) return static_cast<double>(t.source_clock);
    else return -1.0;
}
template <class T> int provided_color_space(const T& t) {
    if constexpr (requires { t.color_space; }) return static_cast<int>(t.color_space);
    else return -1;
}

// Where the newest image should sit on the beam clock when it arrives: half
// an emulated refresh before the beam starts drawing it. That leaves half a
// refresh of margin either way against arrival jitter.
constexpr double kLead = 0.5;
constexpr double kClockGain = 0.04;      // first-order correction per new image
constexpr double kResyncLimit = 3.0;     // emulated refreshes of error that re-anchor the clock

std::string join(const std::string& dir, const char* name) {
    if (dir.empty()) return name;
    const char last = dir.back();
    return (last == '/' || last == '\\') ? dir + name : dir + "/" + name;
}

}  // namespace

const char* look_name(Look look) {
    switch (look) {
        case Look::Off: return "off";
        case Look::Clean: return "clean";
        case Look::ArcadeCabinet: return "arcade_cabinet";
        case Look::ConsumerTV: return "consumer_tv";
        case Look::Royale: return "royale";
        case Look::Kurozumi: return "kurozumi";
        case Look::Guest: return "guest";
        case Look::GuestHD: return "guest_hd";
        case Look::Lottes: return "lottes";
        case Look::Zfast: return "zfast";
        case Look::Custom: return "custom";
    }
    return "off";
}

bool parse_look(const std::string& name, Look& look) {
    if (name == "off" || name == "none") look = Look::Off;
    else if (name == "clean") look = Look::Clean;
    else if (name == "arcade_cabinet" || name == "arcade_medium_res" || name == "arcade_medium_res_1080p" ||
             name == "arcade_medium_res_hdr") look = Look::ArcadeCabinet;
    else if (name == "consumer_tv") look = Look::ConsumerTV;
    else if (name == "royale") look = Look::Royale;
    else if (name == "kurozumi") look = Look::Kurozumi;
    else if (name == "guest") look = Look::Guest;
    else if (name == "guest_hd") look = Look::GuestHD;
    else if (name == "lottes") look = Look::Lottes;
    else if (name == "zfast") look = Look::Zfast;
    else if (name == "custom") look = Look::Custom;
    else return false;
    return true;
}

std::string PresenterPostStage::preset_for(Look look, const std::string& dir, const std::string& custom,
                                           uint32_t target_height, OutputColorSpace cs) {
    switch (look) {
        case Look::Off:
        case Look::Clean: return {};
        case Look::ArcadeCabinet:
            if (cs != OutputColorSpace::SDR) return join(dir, "arcade_medium_res_hdr.slangp");
            return join(dir, target_height >= 1800 ? "arcade_medium_res.slangp" : "arcade_medium_res_1080p.slangp");
        case Look::ConsumerTV: return join(dir, "consumer_tv.slangp");
        case Look::Royale: return join(dir, "crt_royale.slangp");
        case Look::Kurozumi: return join(dir, "crt_kurozumi.slangp");
        case Look::Guest: return join(dir, "crt_guest.slangp");
        case Look::GuestHD: return join(dir, "crt_guest_hd.slangp");
        case Look::Lottes: return join(dir, "crt_lottes.slangp");
        case Look::Zfast: return join(dir, "crt_zfast.slangp");
        case Look::Custom: return custom;
    }
    return {};
}

OutputColorSpace PresenterPostStage::color_space_for(DXGI_FORMAT format, int cs) {
    if (cs >= 0) {
        if (cs == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) return OutputColorSpace::HDR10;
        if (cs == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709) return OutputColorSpace::scRGB;
        return OutputColorSpace::SDR;
    }
    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) return OutputColorSpace::scRGB;
    if (format == DXGI_FORMAT_R10G10B10A2_UNORM) return OutputColorSpace::HDR10;
    return OutputColorSpace::SDR;
}

PresenterPostStage::PresenterPostStage(ID3D12Device* device, ID3D12CommandQueue* queue, Init init)
    : chain_(std::make_unique<PostChain>(device, queue, init.runtime_dir)), preset_dir_(std::move(init.preset_dir)) {
    pending_settings_ = init.settings;
    cfg_ = init.settings;
    status_.runtime_available = chain_->shader_runtime_available();
    status_.runtime_version = chain_->shader_runtime_version();
    thread_ = std::thread([this] { worker(); });
}

PresenterPostStage::~PresenterPostStage() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    ready_.reset();
    chain_.reset();   // waits once for the queue, then frees the filter chains
}

// ---------------------------------------------------------------- any thread
void PresenterPostStage::configure(const StageSettings& settings) {
    {
        std::lock_guard lock(mutex_);
        pending_settings_ = settings;
        settings_dirty_ = true;
    }
    cv_.notify_all();
}

StageSettings PresenterPostStage::configuration() const {
    std::lock_guard lock(mutex_);
    return pending_settings_;
}

void PresenterPostStage::set_parameter(const std::string& name, float value) {
    std::lock_guard lock(mutex_);
    pending_params_.emplace_back(name, value);
}
void PresenterPostStage::clear_parameter(const std::string& name) {
    std::lock_guard lock(mutex_);
    pending_params_.emplace_back(name, std::nullopt);
}
void PresenterPostStage::clear_parameters() {
    std::lock_guard lock(mutex_);
    pending_params_.clear();
    clear_all_params_ = true;
}
void PresenterPostStage::reset_history() {
    std::lock_guard lock(mutex_);
    reset_pending_ = true;
}

PresenterPostStage::Status PresenterPostStage::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

bool PresenterPostStage::wait_until_loaded(double timeout_seconds) {
    const auto until = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(timeout_seconds));
    std::unique_lock lock(mutex_);
    // Only frame() installs; this reports when the preset thread has finished
    // (ready_ set or failed) for the wanted generation, or it is installed.
    return cv_.wait_until(lock, until, [&] {
        return stop_ || !status_.loading ||
               (ready_ && ready_gen_ == want_gen_) || (ready_failed_ && ready_gen_ == want_gen_);
    });
}

// ------------------------------------------------------------- preset thread
void PresenterPostStage::worker() {
    gdl::perf::name_thread("post_loader");
    std::unique_lock lock(mutex_);
    uint64_t built_gen = 0, stamp = 0;
    std::string built_path;
    auto next_check = Clock::now() + std::chrono::seconds(1);
    while (!stop_) {
        bool reload = false;
        if (want_gen_ == built_gen) {
            const bool watch = pending_settings_.hot_reload && !built_path.empty();
            // A live hot-reload toggle does not change the preset path or
            // generation. Wake on the toggle itself to start or stop polling.
            const auto changed = [&] {
                return stop_ || want_gen_ != built_gen || watch != (pending_settings_.hot_reload && !built_path.empty());
            };
            if (watch) cv_.wait_until(lock, next_check, changed);
            else cv_.wait(lock, changed);
            if (stop_) break;
            if (changed()) continue;
            if (want_gen_ == built_gen) {   // hot-reload tick
                next_check = Clock::now() + std::chrono::seconds(1);
                const std::string path = built_path;
                lock.unlock();
                const uint64_t now_stamp = PostChain::preset_fingerprint(path);
                lock.lock();
                if (now_stamp == stamp || want_gen_ != built_gen || !pending_settings_.hot_reload) continue;
                reload = true;
            }
        }
        const uint64_t gen = want_gen_;
        const std::string path = want_path_;
        if (path.empty()) {   // pass-through: installed directly by the presenter thread
            built_gen = gen;
            built_path.clear();
            continue;
        }
        lock.unlock();
        const uint64_t new_stamp = PostChain::preset_fingerprint(path);
        std::string error;
        std::unique_ptr<PreparedPreset> prepared = chain_->prepare_preset(path, &error);
        lock.lock();
        built_gen = gen;
        built_path = path;
        stamp = new_stamp;
        if (gen != want_gen_) continue;   // superseded while building
        ready_ = std::move(prepared);
        ready_gen_ = gen;
        ready_failed_ = !ready_;
        ready_error_ = ready_failed_ ? (error.empty() ? "preset failed to load" : error) : std::string();
        if (reload && !ready_failed_) ++status_.hot_reloads;
        cv_.notify_all();
    }
}

// --------------------------------------------------------- presenter thread
void PresenterPostStage::apply_pending(uint32_t target_height, OutputColorSpace cs) {
    std::unique_ptr<PreparedPreset> install;
    bool params_changed = false;
    {
        std::lock_guard lock(mutex_);
        if (settings_dirty_) {
            cfg_ = pending_settings_;
            settings_dirty_ = false;
            need_process_ = true;
        }
        if (clear_all_params_) { chain_->clear_parameters(); clear_all_params_ = false; params_changed = true; }
        for (auto& [name, value] : pending_params_) {
            if (value) chain_->set_parameter(name, *value);
            else chain_->clear_parameter(name);
            params_changed = true;
        }
        pending_params_.clear();
        if (reset_pending_) { chain_->reset_history(); reset_pending_ = false; clock_valid_ = false; }

        const std::string path = preset_for(cfg_.look, preset_dir_, cfg_.custom_preset, target_height, cs);
        if (path != want_path_ || !installed_any_) {
            installed_any_ = true;
            if (path != want_path_) {
                want_path_ = path;
                ++want_gen_;
                ready_.reset();
                ready_failed_ = false;
            }
            requested_gen_ = want_gen_;
            status_.wanted_preset = path;
            status_.loading = path != active_path_ && !path.empty();
            if (path.empty()) {
                if (!active_path_.empty()) install = chain_->prepare_preset(std::string());   // pass-through, no build
            } else {
                cv_.notify_all();
            }
        }
        if (ready_ && ready_gen_ == want_gen_) install = std::move(ready_);
        if (ready_failed_ && ready_gen_ == want_gen_) {
            status_.last_error = ready_error_;
            ++status_.preset_failures;
            ready_failed_ = false;
            // Do not ask again until the settings change (or the files change, with hot reload).
            status_.loading = false;
            cv_.notify_all();
        }
    }
    if (install) {
        const std::string path = install->path();
        chain_->install_preset(std::move(install));
        need_process_ = true;
        params_changed = true;
        std::lock_guard lock(mutex_);
        if (!path.empty() && path != active_path_) ++status_.preset_loads;
        active_path_ = path;
        status_.active_preset = path;
        status_.last_error.clear();
        status_.loading = false;
        cv_.notify_all();
    }
    if (params_changed) {
        std::vector<Parameter> params = chain_->parameters();
        std::lock_guard lock(mutex_);
        status_.parameters = std::move(params);
    }
}

// The settings' picture controls, handed over with the target (presenter_stages.h PictureAdjust). Before, the chain
// ran with its own defaults whenever a CRT look was on: gamma, saturation, brightness, contrast and sharpening of
// the settings had no effect with a look. Sharpening runs on the source picture only (no preset: Off / Clean); on a
// CRT preset's output it would sharpen the mask and scanlines. What an upscaler already applied (FSR RCAS) is taken off.
template <class T> const gdl::gpu::PictureAdjust* provided_adjust(const T& t) {
    if constexpr (requires { t.adjust; }) return &t.adjust;
    else return nullptr;
}
void PresenterPostStage::apply_adjust(Settings& s, const gdl::gpu::RenderTarget& target, float already_sharpened) const {
    const gdl::gpu::PictureAdjust* a = provided_adjust(target);
    if (a) {
        s.gamma = a->gamma > 0.0f ? a->gamma : 1.0f;
        s.saturation = a->saturation;
        s.brightness = a->brightness;
        s.contrast = a->contrast;
        s.colour_assist = a->colour_assist;
        s.colour_matrix = a->colour_matrix;
        s.sharpen = std::max(s.sharpen, a->sharpen);
    }
    if (cfg_.look == Look::Clean) s.sharpen = std::max(s.sharpen, 0.25f);
    s.sharpen = active_path_.empty() ? std::max(0.0f, s.sharpen - already_sharpened) : 0.0f;
}

void PresenterPostStage::per_image_settings(const gdl::gpu::GpuImage& img, OutputColorSpace cs, const gdl::gpu::RenderTarget& target) {
    Settings s = cfg_.chain;
    const bool has_preset = !active_path_.empty();
    const uint32_t bw = img.base_width ? img.base_width : img.width;
    const uint32_t bh = img.base_height ? img.base_height : img.height;
    float aspect = cfg_.aspect_override > 0 ? cfg_.aspect_override
                 : img.aspect > 0 ? img.aspect
                 : static_cast<float>(bw) / static_cast<float>(std::max(bh, 1u));
    s.display_aspect = aspect;
    s.base_aspect = aspect;     // GpuImage::base_width already follows the aspect (source B: 384 x aspect)
    s.base_width = bw;
    s.base_height = bh;
    SourceMode mode = SourceMode::AsIs;
    if (has_preset) {
        const bool larger = img.width > bw || img.height > bh;
        switch (cfg_.crt_source) {
            case CrtSource::Native: mode = larger ? SourceMode::DownsampleToBase : SourceMode::AsIs; break;
            case CrtSource::HighRes: mode = img.height != bh ? SourceMode::ScanStructure : SourceMode::AsIs; break;
            case CrtSource::AsIs: mode = SourceMode::AsIs; break;
        }
    } else if (cfg_.native_grid && (img.width > bw || img.height > bh)) {
        mode = SourceMode::PointToBase;   // the arcade renderer started above 1x: show its own 512x384 grid
    }
    s.source_mode = mode;
    if (cfg_.look == Look::Clean) s.passthrough_filter = PassThroughFilter::SharpBilinear;
    apply_adjust(s, target, img.sharpened);
    s.color_space = cs;
    if (mode != last_mode_ || bw != last_base_w_ || bh != last_base_h_ || aspect != last_aspect_) {
        need_process_ = true;
        last_mode_ = mode; last_base_w_ = bw; last_base_h_ = bh; last_aspect_ = aspect;
    }
    chain_->settings() = s;
}

RefreshTiming PresenterPostStage::beam_timing(const gdl::gpu::FrameTime& time, const gdl::gpu::GpuImage* new_image,
                                              const gdl::gpu::GpuImage& current, double provided) {
    const Settings& s = cfg_.chain;
    if (!s.beam.enabled || !time.vsync_locked) { clock_valid_ = false; last_span_ = 0; last_display_time_ = 0; return {}; }
    double hz = cfg_.beam_display_hz > 0 ? cfg_.beam_display_hz : time.display_hz;
    if (hz <= 0 && time.display_interval > 0) hz = 1.0 / time.display_interval;
    const double span = hz > 0 ? static_cast<double>(s.source_fps) / hz : 1.0;
    if (span >= 0.999) { clock_valid_ = false; last_span_ = 0; last_display_time_ = 0; return {}; }   // display not faster than the game
    last_span_ = span;
    if (provided >= 0) {
        // The presenter carried the simulation clock: use it, never backwards.
        if (clock_valid_ && provided < clock_) provided = clock_;
        clock_ = provided;
        clock_valid_ = true;
        return {clock_, span};
    }
    // Own clock: advances exactly one span per display refresh (smooth band),
    // slewed gently so that new images keep arriving half a refresh ahead of
    // the beam. Free-running between images (paused game, repeats).
    const gdl::gpu::GpuImage* img = new_image ? new_image : (current.color ? &current : nullptr);
    if (!clock_valid_) {
        if (!img) return {0.0, span};
        clock_ = img->source_time + kLead;
        clock_valid_ = true;
        last_display_time_ = time.display_time;
    } else {
        // Whole display refreshes since the previous call: a refresh the
        // presenter missed still moves the beam on (never replayed).
        uint64_t steps = 1;
        if (time.display_interval > 0 && last_display_time_ > 0) {
            const double n = std::round((time.display_time - last_display_time_) / time.display_interval);
            steps = static_cast<uint64_t>(std::clamp(n, 1.0, 8.0));
        }
        clock_ += span * static_cast<double>(steps);
        if (steps > 1) missed_refreshes_ += steps - 1;
    }
    last_display_time_ = time.display_time;
    if (new_image) {
        const double err = clock_ - (new_image->source_time + kLead);
        if (std::fabs(err) > kResyncLimit) {
            if (err > 0) chain_->reset_history();   // the clock would go backwards: start the history again
            clock_ = new_image->source_time + kLead;
            ++clock_resyncs_;
        } else {
            clock_ -= std::clamp(kClockGain * err, -0.1 * span, 0.1 * span);
        }
    }
    return {clock_, span};
}

void PresenterPostStage::frame(const gdl::gpu::FrameTime& time, ID3D12GraphicsCommandList* cmd,
                               const gdl::gpu::GpuImage* new_image, const gdl::gpu::GpuImage& current,
                               const gdl::gpu::RenderTarget& target) {
    const OutputColorSpace cs = color_space_for(target.format, provided_color_space(target));
    apply_pending(target.height, cs);
    ++frames_;

    // The image to prepare: the new one, or the current one when it is not the
    // picture the chain holds (source B fell back to source A, settings that
    // change the preparation, a preset switch between with and without shader).
    const gdl::gpu::GpuImage* img = new_image ? new_image : (current.color ? &current : nullptr);
    if (img && img->color) {
        per_image_settings(*img, cs, target);
        const bool other = img->color != last_color_ || img->sequence != last_seq_ ||
                           img->width != last_w_ || img->height != last_h_;
        if (new_image || other || need_process_) {
            chain_->process(cmd, img->color, target.width, target.height, img->width, img->height);
            last_color_ = img->color; last_seq_ = img->sequence; last_w_ = img->width; last_h_ = img->height;
            need_process_ = false;
            if (new_image) ++new_images_;
        }
    } else {
        Settings s = cfg_.chain;
        s.color_space = cs;
        apply_adjust(s, target, 0.0f);
        chain_->settings() = s;
    }

    const RefreshTiming timing = beam_timing(time, new_image, current, provided_source_clock(time));
    Output out;
    out.resource = target.resource;
    out.rtv = target.rtv;
    out.format = target.format;
    out.width = target.width;
    out.height = target.height;
    chain_->present(cmd, out, timing);

    std::lock_guard lock(mutex_);
    status_.chain = chain_->stats();
    status_.frames = frames_;
    status_.new_images = new_images_;
    status_.source_clock = clock_valid_ ? clock_ : 0.0;
    status_.span = clock_valid_ ? last_span_ : 0.0;
    status_.clock_from_presenter = provided_source_clock(time) >= 0;
    status_.clock_resyncs = clock_resyncs_;
    status_.missed_refreshes = missed_refreshes_;
    status_.color_space = cs;
}

}  // namespace gdl::post
