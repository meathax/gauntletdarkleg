// The F8 diagnostic overlay (docs/perf_overlay.md): what the picture costs, as bars. Left panel: every pass of the frame,
// GPU time and the processor time spent recording it; right panel: frame times, the part that limits the frame rate, every
// group of threads of the process, memory and what is being drawn. The costs come from perf_hub.h; thread times and the
// system's own GPU engine counters are read by a low-priority sampler thread that exists only while the overlay is on.
#pragma once
#include <cstdint>
#include <memory>
#include <string>

namespace gdl::perf_overlay {

struct Session {                    // what the platform layer knows
    double game_speed = 0;
    bool scene_renderer = false, vsync = false;
    unsigned frame_cap = 0;
    std::string upscaler = "off", frame_generation = "off";
    uint64_t vram_used = 0, vram_budget = 0;
};

class Overlay {
public:
    Overlay();                      // GDL_PERF_OVERLAY=1: on from the start (headless captures)
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;
    bool on() const { return on_; }
    void toggle();
    void draw(const Session& session);      // between ImGui::NewFrame and ImGui::Render
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool on_ = false;
};

}  // namespace gdl::perf_overlay
