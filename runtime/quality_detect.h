#ifndef GDL_QUALITY_DETECT_H
#define GDL_QUALITY_DETECT_H
// First-start quality detection (agent options_extras, 2026-11-26): the decision part, without timing or I/O, so that
// tests can drive it with made-up measurements (tests/options_extras_tests.cpp). The host (runtime/platform.cpp) shows
// each candidate on the running attract sequence through the menu's live-preview path, measures the scene renderer's
// GPU time per frame (scene_source_frame_stats) at the window's resolution, reports it here, and applies the result.
//
// Candidates, best first: High (with the best native anti-aliasing this PC has), High with a quality-mode upscaler
// (DLSS, FSR or XeSS Quality), Medium, Medium upscaled, Low, Low upscaled. The first that fits the frame budget wins;
// On a card that can trace rays, Medium with the ray-traced options off (and its upscaled form) is tried between Medium
// and Low: Medium's ray tracing costs about twice its other enhancements together (measured 2026-12-10, 1080p: 6.2 ms
// against 2.9 ms where Low is 0.7 ms), so a slow ray-tracing card keeps the materials, particles and effects instead of
// dropping straight to Low.
// Two more steps when the host enables them (audits c_presets-7 / c_presets-8, 2026-12-17): at an output of 2160p or more
// the levels with the full ray-tracing set are also tried with a Performance-mode upscaler after the Quality one (a
// quarter of the pixels; at 4K / 120 Hz the budget is 6.7 ms and Medium with DLSS Balanced measured 10 ms on an RTX 4090,
// so the Quality mode alone dropped ray tracing on the fastest card), and Medium with light ray tracing
// (apply_light_ray_tracing: traced shadows and occlusion with a conservative bounce, no reflections or volumetric light)
// comes between Medium and Medium without ray tracing.
// When none fits, Off. A candidate fits when its measured GPU time is at most kHeadroom of one frame at the target rate:
// the display's refresh rate with smooth motion (interpolation draws a frame per refresh), at most kMaxTargetHz, or the
// arcade's 60 without it; the frame-rate limit lowers it. Ray-traced options are left off when the card cannot trace rays.
#include "settings.h"
#include "hardware_profile.h"
#include <string>
#include <vector>

#ifdef _WIN32
namespace gdl::gpu {
#ifdef _MSC_VER
bool query_hardware_info_raw(std::string &adapter_name,uint32_t &vendor_id,uint32_t &device_id,
                             uint64_t &dedicated_vram_mb,uint64_t &shared_sys_mb,
                             bool &is_uma,bool &is_software,bool &dxr_supported);
#else
bool query_hardware_info_raw(std::string &adapter_name,uint32_t &vendor_id,uint32_t &device_id,
                             uint64_t &dedicated_vram_mb,uint64_t &shared_sys_mb,
                             bool &is_uma,bool &is_software,bool &dxr_supported) __attribute__((weak));
#endif
}
#endif

namespace gdl {
struct QualityEnvironment {
    double refresh_hz=0;        // of the window's display; 0 unknown (60 assumed)
    bool ray_tracing=true;      // the card can trace rays
    std::string native_aa;      // best native-resolution AA (dlaa, fsr_native, xess_native) or empty
    std::string upscaler;       // best quality-mode upscaler (dlss_quality, fsr_quality, xess_quality) or empty
    std::string gpu_name;
    int max_level=3;            // ceiling from GPU tier (1 Low, 2 Medium, 3 High)
    bool allow_rt_probe=true;   // false for Low/Mid tiers so RT shaders never stall probing
    int output_width=0,output_height=0;   // the window's back buffer in pixels; 0 unknown (no Performance-mode step)
    bool light_rt=false;        // try Medium with light ray tracing before Medium without ray tracing
};
struct QualityCandidate {
    int level=0;                // 0 Off .. 3 High (the Enhancements preset)
    std::string aa_mode="off";
    PcSettings settings;        // the full settings to show and measure
    double measured_ms=-1;      // < 0 not measured (yet), 0 measurement failed
    bool rt_off=false;          // the level's ray-traced options switched off on a card that could trace rays
    bool light_rt=false;        // the level with light ray tracing (apply_light_ray_tracing)
};
struct QualityResult {
    int level=0;
    std::string aa_mode="off";
    PcSettings settings;        // quality_source=detected
    double measured_ms=0,target_fps=60,budget_ms=1000.0/60;
    std::string title,detail;   // "Quality set to High", "for your NVIDIA GeForce RTX 4090"
    bool rt_off=false;          // chosen with the ray-traced options off although the card can trace rays
    bool light_rt=false;        // chosen with light ray tracing
};

constexpr double kQualityHeadroom=0.8;   // a candidate may use 80% of a frame (HUD, upscaler, presenter, spikes)
constexpr double kMaxTargetHz=120.0;
const char *quality_level_name(int level);  // Off, Low, Medium, High
std::string quality_aa_name(const std::string &aa_mode); // "DLSS Quality", "NVIDIA DLAA", ...; empty for off
// The Performance mode of a Quality-mode upscaler (dlss_quality -> dlss_performance); empty for anything else.
std::string quality_performance_upscaler(const std::string &aa_mode);
double quality_target_fps(const PcSettings &s,double refresh_hz);
bool quality_fits(double gpu_ms,double target_fps);
// The settings of a candidate: `base` with the level's enhancements and the anti-aliasing / upscaler.
PcSettings quality_candidate_settings(const PcSettings &base,int level,const std::string &aa_mode,const QualityEnvironment &env);

// Diagnostics (headless tests and captures): GDL_QUALITY_TEST_MS="12.5,7.1,..." stands in for the measurement of the
// n-th candidate shown (-1 when not set or past the list); GDL_QUALITY_TEST_ENV="hz=144;rt=1;native=dlaa;up=dlss_quality;
// gpu=NAME;max=3;rt_probe=1;out=3840x2160;light=1" overrides the environment the host found.
double quality_test_measurement(size_t index);
void quality_test_environment(QualityEnvironment &env);

class QualityProbe {
public:
    QualityProbe(const PcSettings &base,QualityEnvironment env);
    // The candidate to show and measure now; null once decided.
    const QualityCandidate *current()const;
    // The measured GPU ms per frame of current() (<= 0: could not measure; the candidate is skipped).
    void report(double gpu_ms);
    bool done()const{return next_>=candidates_.size();}
    QualityResult result()const;               // valid once done()
    const std::vector<QualityCandidate> &candidates()const{return candidates_;}
private:
    PcSettings base_;
    QualityEnvironment env_;
    std::vector<QualityCandidate> candidates_;
    size_t next_=0;
    int chosen_=-1;                             // index into candidates_, -1 = Off
    void skip_hopeless();
};

// The timing around a QualityProbe: each candidate is shown, left `settle` seconds (the scene renderer is recreated and
// its running mean follows), then its GPU time is sampled for `sample` seconds (every 0.1 s, median). tick() is called
// every frame with the current time and the scene renderer's running mean (<= 0 while nothing is drawn) and returns the
// settings to show when they change: each candidate, and at the end the result.
class QualityRun {
public:
    QualityRun(const PcSettings &base,QualityEnvironment env,double settle=2.5,double sample=2.0);
    bool tick(double now,double gpu_ms,PcSettings &show);
    // The window lost focus or is minimised: the candidate's settle and sample time start again (the GPU timings of a
    // background window are not those of the game).
    void restart_phase(double now){if(phase_start_>=0){phase_start_=now;samples_.clear();last_sample_=-1;}}
    bool done()const{return finished_;}
    QualityResult result()const{return probe_.result();}
    int step()const{return int(steps_done_)+1;}        // 1-based number of the candidate being measured
    int steps()const{return int(probe_.candidates().size());}
    int shown_index()const{return int(shown_)-1;}      // 0-based count of the candidates shown so far (skipped ones are not shown)
    const QualityProbe &probe()const{return probe_;}
private:
    QualityProbe probe_;
    double settle_,sample_,phase_start_=-1,last_sample_=-1;
    std::vector<double> samples_;
    size_t steps_done_=0,shown_=0;
    bool finished_=false;
};
}
#endif
