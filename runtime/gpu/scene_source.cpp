#include <optional>
#include "import/texture_cache.h"
// SPDX-License-Identifier: BSD-3-Clause
// Source B live (docs/integration_plan.md, docs/gpu_live.md): with
// GDL_SCENE_SOURCE=1 the game registers the scene capture handler, and the
// presenter thread turns the captures into displayed frames with SceneDriver
// and SceneRenderer, once per display refresh, on the presenter's device.
// Whenever there is no capture to show (start-up, system-text screens, gaps,
// renderer failure) image_for() returns false and the presenter shows source A.
//
// Linked into gdl_port as an object file. main.cpp calls gdl::gpu::start_scene_source()
// once its settings are in the environment; nothing here runs unless GDL_SCENE_SOURCE
// is then set to something but 0.
//
// Threads (round 3, docs/gpu_live.md):
//   simulation   SceneLive::pc_event: one capture and one 8 MiB RAM copy per logic frame, never a wait.
//   preparation  takes every published capture, copies it and its RAM snapshot, applies the port-side
//                cull, and builds everything the capture refers to that has not been seen since the last
//                level change: meshes are decoded, textures and light maps are read from the disk image,
//                decoded and put into GPU textures with filled upload buffers. Then the capture is queued.
//   presenter    per refresh: takes the queued captures in order, hands the prepared pieces to the
//                renderer (one copy command and one descriptor each), submits to the driver, renders.
//                It never reads the disk or decodes, so a new level or a new room costs it nothing; while
//                the preparation of a capture is still running it keeps showing what it has.
//
// Variables: GDL_SCENE_MSAA (4), GDL_SCENE_ANISO (1, 2, 4, 8, 16), GDL_SCENE_INTERPOLATE (1),
// GDL_SCENE_LATENCY (fields, 0 = automatic),
// GDL_SCENE_ASPECT (4:3 | 16:9 | 21:9 | window; wide aspects capture the culled objects and use the
// port-side cull with margin GDL_SCENE_CULL_MARGIN, default 1.15), GDL_SCENE_DISK (overrides the disk
// image path given by set_scene_disk_path), GDL_SCENE_PREPARE=0 (build caches on the presenter thread,
// as before round 3; for comparison), GDL_SCENE_PREWARM=0 (prepare only what a capture refers to),
// GDL_SCENE_STATS_FROM / _TO, GDL_SCENE_TRACE.
// Loads (round 6, docs/gpu_live.md): GDL_SCENE_LOAD_HOLD=0 (do not hold the newest capture while the game swaps
// nothing), GDL_SCENE_LOAD_FRAMES=0 (do not capture frames of the loading helper FUN_800135D8),
// GDL_SCENE_LIGHTMAP_CACHE=0 (light maps neither cached by content nor built in parallel); all three for comparison.
// Diagnostics, headless: GDL_SCENE_OFFSCREEN=WxH (offscreen presenter), GDL_SCENE_SHOTS=DIR@from:to:step,
// GDL_SCENE_OFFSCREEN_HZ (120), GDL_SCENE_LOG_UNCAPTURED=1, GDL_SCENE_PAIRS=DIR@from:to:step[:burst] (source A and
// source B frames back to back, for colour comparisons; round 7).
// Colour (round 7): GDL_SCENE_DAC=0 (gamma from the capture instead of the DAC tables of source A),
// GDL_SCENE_LAYER_GAMMA=0 (2D layer without the DAC table), GDL_SCENE_LOG_GAMMA=1 (log both when they change).
// Round 8: GDL_SCENE_BLEND_BIAS=0 (float path without the mean of the 5-6-5 blend), GDL_SCENE_PREWARM_LOW=0
// (pre-warming at normal priority); diagnostics GDL_SCENE_LOG_BLITS=1, GDL_SCENE_EXACT565=1, GDL_SCENE_SHOTS_SWITCH=N.
// 2D layer: GDL_HUD_STYLE=highres (default: HUD, text and blits in a layer at output resolution) | original
// (the layer on the arcade grid, 512 x 384 at 4:3, composited unfiltered) | inline (drawn into the 3D picture,
// as before round 3); GDL_HUD_SCALE=fit (default) | integer; GDL_HUD_FILTER=sharp (default) | nearest.
// In widescreen, the presenter centers the 4:3 HUD and the scene fills the bottom beside it.
// GDL_SCENE_FILL_BAND=0 disables that side fill. Diagnostics: GDL_SCENE_OFFSCREEN_INTEGER=1,
// GDL_SCENE_OFFSCREEN_STAGES=1 (offscreen presenter with integer scaling / with the upscaler and CRT stages).
#include "presenter_stages.h"
#include "presenter.h"
#include "presenter_picture.h"
#include "../perf_hub.h"
#include "scene_resolution.h"
#include "scene_source.h"
#include "scene_preview_capture.h"
#include <fstream>
#include <iterator>
#include "../combat_audio.h"
#include "../recomp.h"
#include "../voodoo_device.h"     // scanout_run_ahead
#include "../scene/scene_live.h"
#include "../scene/hero_perform.h"
#include "../scene/hero_perform_folder.h"
#include "../scene/scene_fsys_adapter.h"
#include "../scene_render/scene_driver.h"
#include "../scene_render/scene_renderer.h"
#include "../scene_render/scene_weather.h"
#include "../scene_render/scene_draw_distance.h"
#include "../scene_render/camera_rig_signal.h"
#include "../scene_render/hero_physics_signal.h"
#include "../scene_render/player_camera.h"
#include "../scene_render/split_view.h"
#include "../scene_render/split_signal.h"
#include "../user_data_path.h"
#include "rt/rt_lighting.h"      // gdl::rt::device_supported: the host greys the ray-tracing options when the card cannot trace
#include "rt/rt_guides.h"        // gdl::rt::clear(owner) on synchronous renderer swap
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <array>
#include <string>
#include <thread>
#include <condition_variable>
#include <unordered_map>
#include "scene_load_workers.h"
#include "../scene/particle_texture_lookup.h"
#include <unordered_set>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

extern "C" {
size_t gdl_guest_ram_written_pages(const void* base, size_t bytes, uint32_t* pages, size_t max) __attribute__((weak));   // runtime.cpp
void gdl_set_pc_event_handler(void (*handler)(recomp_context*, uint8_t*, uint32_t, void*), void* user);
}
// stage_glue.cpp (weak: the port builds without it); used by the headless offscreen diagnostic only
namespace gdl::gpu {
void install_presenter_stages() __attribute__((weak));
void remove_presenter_stages() __attribute__((weak));
}

namespace {
using gdl::gpu::GpuImage;
namespace picture = gdl::gpu::picture;
namespace fp = gdl::fp;
using gdl::scene::GuestRam;
using gdl::scene::SceneLive;
using gdl::scene::kNoTexture;
using Clock = std::chrono::steady_clock;
constexpr double field_hz = 60.386;     // guest vertical blank rate (docs/phase0_measurements.md)
constexpr uint32_t model_base_table = 0x80247F30u;

// Guest RAM pages written between captures, kept for the preparation thread (2026-12-11, perf pass). The capture
// copies only the written pages into its three buffers (SceneLive::copy_snapshot); the preparation thread then copied
// all 8 MiB of every capture into one of its own buffers (0.5 ms and 480 MB per second of memory traffic at 60
// captures per second). The same page lists now go with each capture's sequence number, so that copy also takes only
// the pages written since its buffer last held a snapshot (LiveSceneSource::copy_ram): the same bytes as a full copy
// (GDL_SCENE_RAM_VERIFY=1 compares every copy, GDL_SCENE_RAM_FULL=1 copies everything as before).
struct PageLog {
    struct Entry { uint64_t sequence = 0; bool all = false; std::vector<uint32_t> pages; };
    static constexpr size_t kMaxEntries = 256;   // more unread captures than this (no preparation thread): the lists are dropped
    std::mutex mutex;
    std::deque<Entry> entries;                   // ascending sequence; guest thread appends, preparation thread removes
    std::vector<std::vector<uint32_t>> spare;    // page lists the preparation thread has finished with (capacity kept)
    uint64_t reset_sequence = 0;                 // lists of the captures up to this one were dropped: older buffers copy everything
    Entry pending; bool pending_valid = false;   // guest thread only: the query of the capture being made
};
PageLog* g_page_log = nullptr;                   // the scene source's (one per process), set before the query is installed
// SceneLive::WrittenPages, guest thread: the runtime's query, its answer also noted for the capture being made.
size_t page_log_query(const void* base, size_t bytes, uint32_t* pages, size_t max) {
    const size_t n = gdl_guest_ram_written_pages(base, bytes, pages, max);
    if (PageLog* const log = g_page_log) {
        if (n == SIZE_MAX) log->pending.all = true;
        else log->pending.pages.insert(log->pending.pages.end(), pages, pages + n);
        log->pending_valid = true;
    }
    return n;
}

std::atomic<unsigned> g_last_result{9};   // diagnostic: result of the last image_for (trace codes; 5 = held)
std::atomic<bool> g_pacing_pressure{false};
std::atomic<bool> g_force_a{false};       // diagnostic GDL_SCENE_PAIRS: the next frames show source A (trace code 6)
std::atomic<uint32_t> g_last_cap_vbl{0}; // diagnostic: field counter of the capture shown last by source B
std::mutex g_disk_mutex;
std::string g_disk_path;                // set_scene_disk_path
// Whether the graphics card can trace rays (gdl::rt::device_supported), found once when the first renderer is created and
// read by the host through scene_source_ray_tracing(): -1 unknown, 0 not supported (g_rt_reason says why), 1 supported.
std::atomic<int> g_rt_support{-1};
// Captures of the game that ran before the last board reset have a sequence number below g_first_capture and are not shown
// any more (scene_source_board_reset). Both are written on the simulation thread.
std::atomic<uint64_t> g_next_capture{0}, g_first_capture{0};
std::atomic<uint64_t> g_creations{0};      // renderer creations so far (the GDL_SCENE_APPLY_SCRIPT diagnostic counts them)
std::atomic<bool> g_rebuilding{false};    // a new renderer is being built in the background (scene_source_rebuilding)
std::atomic<double> g_recent_gpu_ms{0.0};  // scene_source_frame_stats: running mean of the renderer's GPU ms per drawn frame
// [title camera] (scene_render/title_camera.h): the setting GDL_SCENE_TITLE_CAMERA (-1 = not read yet; unset = on) and
// whether the host shows its title over the attract sequence (scene_source_set_title_camera).
std::atomic<int> g_title_camera_setting{-1};
std::atomic<bool> g_title_camera_shown{false};
int title_camera_value(const char* v) { return v && (std::string(v) == "0" || std::string(v) == "off") ? 0 : 1; }
// Option preview capture (GDL_PREVIEW_JOB, scene_preview_capture.h): the newest taken capture's game state, field counter and
// count, and the director's request to pause the guest (main.cpp ORs it into the host pause).
std::atomic<uint32_t> g_take_state{0}, g_take_vbl{0};
std::atomic<uint64_t> g_take_count{0};
std::atomic<bool> g_preview_pause{false};
std::mutex g_rt_mutex;
std::string g_rt_reason;
void note_ray_tracing_support(ID3D12Device* device) {
    if (g_rt_support.load(std::memory_order_acquire) >= 0) return;
    std::string why;
    const bool supported = gdl::rt::device_supported(device, &why);
    { std::lock_guard lock(g_rt_mutex); g_rt_reason = supported ? std::string() : why; }
    g_rt_support.store(supported ? 1 : 0, std::memory_order_release);
}

// Scene options the menu changes at run time (scene_source_apply, from the UI thread) are kept here, not
// written into the process environment there: _putenv_s replaces (frees) a variable's string while another
// thread may be reading it with getenv (the presenter thread creates the renderer, which reads
// GDL_SCENE_RT, GDL_SCENE_RT_GI and GDL_SCENE_VOLUMETRICS with getenv). Every read in this file goes through
// scene_getenv (latest requested value first, then the startup environment). Stored strings are never freed,
// so a returned pointer stays valid. sync_scene_environment() copies the requested values into the process
// environment on the presenter thread, right before it constructs a renderer, so the renderer's own getenv
// reads see them without a cross-thread write.
std::mutex g_env_mutex;
std::unordered_map<std::string, std::deque<std::string>> g_env_set;
std::unordered_map<std::string, std::string> g_env_unsynced;
const char* scene_getenv(const char* name) {
    std::lock_guard lock(g_env_mutex);
    const auto found = g_env_set.find(name);
    return found != g_env_set.end() ? found->second.back().c_str() : std::getenv(name);
}
// A path option: the requested value (UTF-8, from the menu) or the startup environment read as wide characters.
std::filesystem::path scene_env_path(const char* name) {
    {
        std::lock_guard lock(g_env_mutex);
        const auto found = g_env_set.find(name);
        if (found != g_env_set.end()) return found->second.back().empty() ? std::filesystem::path() : std::filesystem::u8path(found->second.back());
    }
    return gdl::env_path(name);
}
void scene_putenv(const char* name, const std::string& value) {
    std::lock_guard lock(g_env_mutex);
    g_env_set[name].push_back(value);
    g_env_unsynced[name] = value;
}
void sync_scene_environment() {
    std::lock_guard lock(g_env_mutex);
    for (const auto& [name, value] : g_env_unsynced) _putenv_s(name.c_str(), value.c_str());
    g_env_unsynced.clear();
}
double env_number(const char* name, double fallback) {
    const char* v = scene_getenv(name);
    return v && *v ? std::strtod(v, nullptr) : fallback;
}
// GDL_SCENE_PILLARBOX is a startup switch (no menu option sets it): read once, not under the environment lock every frame.
bool backdrop_on() { static const bool on = env_number("GDL_SCENE_BACKDROP", 1) != 0; return on; }   // startup switch, read once
bool pillarbox_off() { static const bool off = env_number("GDL_SCENE_PILLARBOX", 0) == 0; return off; }
// Options that decide what the renderer builds (acceleration structures, shader variants, simulation and decal
// resources, prepared texture maps) and so are read only when it is created. A change recreates the renderer, whose empty
// caches make the preparation thread build everything again (create() sets forget_). The values come from
// scene_option_environment() in settings.cpp; the renderer constructor reads all of them with getenv except
// GDL_SCENE_GPU_FX and GDL_SCENE_DECALS, which create() puts into RenderOptions.
constexpr const char* kRecreateOptions[] = {
    "GDL_SCENE_RT_WORLD", "GDL_SCENE_RT_VOLUMETRICS", "GDL_SCENE_PT", "GDL_SCENE_CONTACT_SHADOWS", "GDL_SCENE_RT_SHADOW_LIGHTS", "GDL_SCENE_MATERIAL_MAPS",
    "GDL_SCENE_PARALLAX_RELIEF", "GDL_SCENE_WATER_QUALITY", "GDL_SCENE_GPU_FX", "GDL_SCENE_DECALS", "GDL_SCENE_DRAW_DISTANCE",
    "GDL_SCENE_SPECIAL_FX", "GDL_SCENE_SPFX_FLASH", "GDL_SCENE_SPFX_DISTORTION", "GDL_SCENE_REDUCED_MOTION",   // special_fx (renderer constructor)
    "GDL_SCENE_SKY",
    "GDL_SCENE_AUTO_EXPOSURE",   // auto exposure and tone curve (scene_exposure.h): its passes exist only when on
    "GDL_SCENE_LIGHTING_MOOD", "GDL_SCENE_RT_SPECULAR",   // lighting mood and traced specular (scene_relight.h)
    "GDL_SCENE_BAKED_LIGHTS", "GDL_SCENE_HERO_LIGHT", "GDL_SCENE_LIVING_FLAMES",   // light sources (scene_light_sources.h)
    "GDL_SCENE_WEATHERING",   // surface weathering (scene_weathering.h): shader text exists only when on
    "GDL_SCENE_LIVING_FOG",   // living fog (scene_fog_flow.h, rt_fog.hlsl): its passes exist only when on
    "GDL_HD_HEROES", "GDL_SCENE_CHARACTER_SHADING", "GDL_SCENE_CHARACTER_LIGHTING", "GDL_SCENE_DELIT",
    "GDL_SCENE_BOUNCE_QUALITY", "GDL_SCENE_BOUNCE_DEPTH", "GDL_SCENE_TRANSLUCENT_SHADOWS",   // bounce / shadow
    "GDL_SCENE_RT_REFLECTIONS", "GDL_SCENE_GOD_RAYS", "GDL_SCENE_WEATHER", "GDL_SCENE_INTERACTIVE_SURFACES", "GDL_SCENE_COLOR_GRADING",
    "GDL_SCENE_PROPS",    // 3D pickups: the pack is loaded when the renderer is created (load_props)
    "GDL_SCENE_ARROWS",   // smooth floor arrows (read by the renderer constructor)
    "GDL_SCENE_SLIME", "GDL_SCENE_SLIME_SPAWNERS"};   // living slimes / slime generators: both change the scene shader source
bool is_recreate_option(const std::string& name) {
    for (const char* key : kRecreateOptions) if (name == key) return true;
    return false;
}
// What the renderer makes of such a variable while it is unset, so that a first Apply that spells the default out does not
// recreate the renderer for nothing: nearby world geometry, standard maps while the PBR material model is on, else off.
std::string recreate_option_default(const std::string& name) {
    if (name == "GDL_SCENE_RT_WORLD") return "nearby";
    if (name == "GDL_SCENE_DELIT") return "auto";       // de-lit albedo (scene_delit.h): unset = auto
    if (name == "GDL_SCENE_DRAW_DISTANCE") return "arcade";
    if (name == "GDL_SCENE_LIGHTING_MOOD") return "arcade";   // lighting mood (scene_relight.h): unset = arcade
    if (name == "GDL_HD_HEROES") return "1";
    if (name == "GDL_SCENE_CHARACTER_LIGHTING") return "on";
    if (name == "GDL_SCENE_PROPS") return "0";          // 3D pickups: unset = off
    if (name == "GDL_SCENE_ARROWS") return "1";         // smooth floor arrows: unset = on
    if (name == "GDL_SCENE_SLIME" || name == "GDL_SCENE_SLIME_SPAWNERS") return "1";   // slime shading: unset = on
    if (name == "GDL_SCENE_RT_SHADOW_LIGHTS") return "4";   // gdl::rt::kDefaultShadowLights
    if (name == "GDL_SCENE_MATERIAL_MAPS") {
        const char* materials = scene_getenv("GDL_SCENE_MATERIALS");
        return materials && *materials && std::strtod(materials, nullptr) != 0 ? "standard" : "off";
    }
    if (name == "GDL_SCENE_GPU_FX" || name == "GDL_SCENE_DECALS") return "0";
    if (name == "GDL_SCENE_SPECIAL_FX" || name == "GDL_SCENE_REDUCED_MOTION") return "0";
    if (name == "GDL_SCENE_SPFX_FLASH" || name == "GDL_SCENE_SPFX_DISTORTION") return "1";
    if (name == "GDL_SCENE_BOUNCE_QUALITY") return "3";     // unset = high
    if (name == "GDL_SCENE_BOUNCE_DEPTH") return "2";        // unset = 2
    if (name == "GDL_SCENE_TRANSLUCENT_SHADOWS") return "0";
    return "off";
}
float scene_aspect(const std::string& value) {
    if (value == "window" || value == "auto") return 0.0f;
    if (value == "4:3" || value.empty()) return 4.0f / 3.0f;
    if (value == "16:9") return 16.0f / 9.0f;
    if (value == "16:10") return 16.0f / 10.0f;
    if (value == "21:9") return 21.0f / 9.0f;
    if (value == "32:9") return 32.0f / 9.0f;
    const double v = std::strtod(value.c_str(), nullptr);
    return v > 1.3 && v < 4.0 ? static_cast<float>(v) : 4.0f / 3.0f;
}
gdl::scene::GoreLevel env_gore_level() {
    const char* raw = scene_getenv("GDL_SCENE_GORE");
    const std::string value = raw ? raw : "";
    if (value == "carnage" || value == "5") return gdl::scene::GoreLevel::kCarnage;
    if (value == "extreme" || value == "4") return gdl::scene::GoreLevel::kExtreme;
    if (value == "low") return gdl::scene::GoreLevel::kLow;
    if (value == "medium" || value == "1") return gdl::scene::GoreLevel::kMedium;
    if (value == "high" || value == "3") return gdl::scene::GoreLevel::kHigh;
    if (value == "2") return gdl::scene::GoreLevel::kMedium;
    return gdl::scene::GoreLevel::kOff;
}
double seconds_of(Clock::time_point t) { return std::chrono::duration<double>(t.time_since_epoch()).count(); }
// Short polling waits of the preparation thread (2026-11-18, perf_pacing): std::this_thread::sleep_for(300 us)
// wakes on the system timer, 1 ms at best and 15.6 ms when the timer resolution request is not honoured; a new
// capture then waited up to that long before preparation (measured capture age at the presenter: mean 11 ms),
// and the interpolator ran past the newest capture. A high-resolution waitable timer wakes after about 0.3 ms.
void short_wait(std::chrono::microseconds length) {
#ifdef _WIN32
    struct Timer {
        HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        ~Timer() { if (h) CloseHandle(h); }
    };
    thread_local Timer timer;
    if (timer.h) {
        LARGE_INTEGER due; due.QuadPart = -static_cast<LONGLONG>(length.count()) * 10;
        if (SetWaitableTimer(timer.h, &due, 0, nullptr, nullptr, FALSE)) { WaitForSingleObject(timer.h, INFINITE); return; }
    }
#endif
    std::this_thread::sleep_for(length);
}

// The disk image is read by the preparation thread and, as a fallback, by the renderer.
// The game disk as the scene threads use it. Round 9: this wrapper used to hold one mutex around every lookup and read, so the
// light-map builders (several threads) queued behind each other for about 55 us per light map (a level change needs 2,000-2,700
// of them: 145 ms). FsysDisk is read-only after construction (path index, inode headers) and serialises its own stream reads
// (or reads through the positional hook given to it in create()), so the wrapper only needs to forward.
class LockedFiles final : public gdl::scene::FileSource {
public:
    explicit LockedFiles(gdl::scene::FileSource& inner) : inner_(inner) {}
    int64_t file_size(std::string_view path) override { return inner_.file_size(path); }
    size_t pread(std::string_view path, uint64_t offset, void* out, size_t length) override { return inner_.pread(path, offset, out, length); }
private:
    gdl::scene::FileSource& inner_;
};
#ifdef _WIN32
// A second handle on the disk image for positional reads: ReadFile with an OVERLAPPED offset on a synchronous handle reads at that
// offset whatever the file pointer is, so no seek is needed and the threads do not share a stream position.
struct DiskHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~DiskHandle() { close(); }
    void close() { if (handle != INVALID_HANDLE_VALUE) { CloseHandle(handle); handle = INVALID_HANDLE_VALUE; } }
    bool open(const std::filesystem::path& path) {
        close();
        handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
        return handle != INVALID_HANDLE_VALUE;
    }
};
#endif

class LiveSceneSource final : public gdl::gpu::ImageSource {
    static inline std::atomic<bool> g_source_destroyed{false};
public:
    LiveSceneSource() {
        g_source_destroyed.store(false, std::memory_order_release);
        live_.set_ram_snapshot(SceneLive::RamSnapshot::kEvery);
        // Incremental RAM snapshots (only the pages written since a buffer's last snapshot; same bytes).
        // GDL_SCENE_RAM_FULL=1 copies all 8 MiB each time as before; GDL_SCENE_RAM_VERIFY=1 compares every snapshot.
        if (gdl_guest_ram_written_pages && env_number("GDL_SCENE_RAM_FULL", 0) == 0) {
            // GDL_SCENE_RAM_POOL_FULL=1: the preparation thread's copy alone takes all 8 MiB as before (comparison)
            page_log_on_ = env_number("GDL_SCENE_RAM_POOL_FULL", 0) == 0;
            ram_verify_ = env_number("GDL_SCENE_RAM_VERIFY", 0) != 0;
            if (page_log_on_) g_page_log = &page_log_;
            live_.set_written_pages_query(page_log_on_ ? &page_log_query : &gdl_guest_ram_written_pages, ram_verify_);
        }
        load_frames_ = env_number("GDL_SCENE_LOAD_FRAMES", 1) != 0;
        hold_ = env_number("GDL_SCENE_LOAD_HOLD", 1) != 0;
        lm_cache_ = env_number("GDL_SCENE_LIGHTMAP_CACHE", 1) != 0;
        live_.set_sink(&LiveSceneSource::capture_sink, this);
        live_.set_motion(&hero_motion_);
        gdl_set_pc_event_handler(&LiveSceneSource::guest_event, this);
        picture::scene_startup.store(picture::SceneStartup::Preparing);
        gdl::gpu::set_scene_source(this);
        update_a_suppression();
        ram_pool_.resize(ram_buffers);
        for (unsigned i = 0; i < ram_buffers; ++i) ram_free_.push_back(static_cast<int>(i));
    }
    // The options are read at the first displayed frame, not at construction: the object may be created
    // before main() (GDL_SCENE_SOURCE in the environment) while main.cpp writes the other variables from
    // the settings later.
    void configure() {
        configured_ = true;
        msaa_ = static_cast<unsigned>(env_number("GDL_SCENE_MSAA", 4));
        stats_from_ = env_number("GDL_SCENE_STATS_FROM", 0);
        stats_to_ = env_number("GDL_SCENE_STATS_TO", 1e30);
        interpolate_ = env_number("GDL_SCENE_INTERPOLATE", 1) != 0;
        latency_fields_ = static_cast<float>(env_number("GDL_SCENE_LATENCY", 0));
        // GDL_SCENE_LATENCY_BUDGET_MS: extra display latency in ms against late captures; negative = automatic (the
        // measured lateness of captures, slew-limited). A paired A/B at cap 144 (2 runs each, 2026-11-18) showed no
        // measurable change in holds (on 86/48, off 22/120): the display clock then lagged any game below full speed by
        // more than a capture interval, which hid everything else. Unset (default since 2026-12-17): the latency servo
        // (LatencyServo), measured against the rate-fitted clock; GDL_SCENE_PACING_SERVO=0 turns it off (no extra latency).
        { const char* b = scene_getenv("GDL_SCENE_LATENCY_BUDGET_MS"); budget_env_set_ = b && *b; }
        budget_override_ms_ = env_number("GDL_SCENE_LATENCY_BUDGET_MS", 0);
        servo_on_ = env_number("GDL_SCENE_PACING_SERVO", 1) != 0;
        rate_clock_ = env_number("GDL_SCENE_RATE_CLOCK", 1) != 0;
        prepare_ = env_number("GDL_SCENE_PREPARE", 1) != 0;
        cull_margin_ = static_cast<float>(env_number("GDL_SCENE_CULL_MARGIN", 1.15));
        dac_ = env_number("GDL_SCENE_DAC", 1) != 0;
        log_gamma_ = env_number("GDL_SCENE_LOG_GAMMA", 0) != 0;
        log_blits_ = env_number("GDL_SCENE_LOG_BLITS", 0) != 0;
        if (const char* a = scene_getenv("GDL_SCENE_ASPECT")) aspect_ = scene_aspect(a);
        wide_ = aspect_ == 0.0f || aspect_ > 4.0f / 3.0f + 0.01f;
        update_rt_world();
        prewarm_enabled_ = env_number("GDL_SCENE_PREWARM", 1) != 0;
        prewarm_check_ = env_number("GDL_SCENE_PREWARM_CHECK", 0) != 0;
        prewarm_low_ = env_number("GDL_SCENE_PREWARM_LOW", 1) != 0;
        live_.set_enhancements(static_cast<unsigned>(env_number("GDL_SCENE_ENHANCEMENTS", 0)) & gdl::scene::kSceneEnhancementMask);
        live_.set_gore_level(env_gore_level());
        update_motion();
        const char* internal = scene_getenv("GDL_SCENE_INTERNAL");
        const char* scale = scene_getenv("GDL_RENDER_SCALE");
        internal_resolution_ = internal && *internal ? internal : scale && *scale ? scale : "match";
        auto env = [](const char* n) { const char* v = scene_getenv(n); return std::string(v ? v : ""); };
        set_hud(env("GDL_HUD_STYLE"), env("GDL_HUD_SCALE"), env("GDL_HUD_FILTER"));
        update_a_suppression();
    }
    // ---- guest thread
    // Frames drawn by the "draw one frame and wait for the field" helper FUN_800135D8 (MBDrawFrame called from
    // 0x800136B0, used by loading code) do not return through 0x80015528, so SceneLive never sees them
    // (docs/gpu_live.md "Round 6").
    //  - If 0x800136B8 (the return of that call) is ever added to vegas_event_pcs, it is captured exactly like
    //    0x80015528 (the RAM after the draw; the helper writes only the swap request before it spins).
    //  - Without that event: the helper requests the swap and then spins at 0x800136CC..0x800136D8 until the field
    //    counter changes. A vertical-blank swap (0x800FB548) that interrupted that spin (EPC there; the handler
    //    has cleared Status.EXL by the time of the event, so EXL is not tested) presents exactly the frame just
    //    drawn, with guest RAM still the state after the draw. Such a present, with no capture since the
    //    previous present, is captured here before SceneLive sees the present. When the draw took longer than a
    //    field the helper does not spin, the swap interrupts later loading code, and the frame stays uncaptured
    //    (measured once in the replay, at the 81 s coin-start load).
    // Reads guest state only. GDL_SCENE_LOAD_FRAMES=0: as before.
    static constexpr uint32_t kLoadDrawReturnPc = 0x800136B8u;
    static void guest_event(recomp_context* ctx, uint8_t* rdram, uint32_t pc, void* user) {
        // The handler cannot be unregistered singly and stays registered after the destructor: a guest thread still running
        // then must not touch the destroyed object.
        if (g_source_destroyed.load(std::memory_order_acquire)) return;
        LiveSceneSource* self = static_cast<LiveSceneSource*>(user);
        if (pc == SceneLive::kCapturePc) self->captured_since_present_ = true;
        else if (pc == kLoadDrawReturnPc) {
            if (self->load_frames_ && rdram) { self->live_.capture_event(rdram); self->capture_published(); self->load_captures_.fetch_add(1, std::memory_order_relaxed); self->captured_since_present_ = true; }
        } else if (pc == SceneLive::kPresentPc) {
            if (!self->captured_since_present_ && ctx && rdram) {
                const uint32_t status = static_cast<uint32_t>(ctx->cp0[12]), epc = static_cast<uint32_t>(ctx->cp0[14]);
                const bool in_spin = epc >= 0x800136CCu && epc < 0x800136DCu;
                if (in_spin && self->load_frames_) { self->live_.capture_event(rdram); self->capture_published(); self->load_captures_.fetch_add(1, std::memory_order_relaxed); }
                else {
                    if (self->uncaptured_presents_.fetch_add(1, std::memory_order_relaxed) < 32 && scene_getenv("GDL_SCENE_LOG_UNCAPTURED"))
                        std::fprintf(stderr, "SCENE uncaptured present: status %08X EPC %08X vbl %u state %04X\n", status, epc,
                                     *reinterpret_cast<const uint32_t*>(rdram + (0x8021CC94u - 0x80000000u)), *reinterpret_cast<const uint32_t*>(rdram + (0x8021CC00u - 0x80000000u)));
                }
            }
            self->captured_since_present_ = false;
        } else if (pc == SceneLive::kSystemSwapPc) self->captured_since_present_ = false;
        SceneLive::pc_event(ctx, rdram, pc, &self->live_);
        if (pc == SceneLive::kCapturePc) self->capture_published();
    }
    // The preparation thread waits for a capture on an event (2026-12-11, perf pass). It polled SceneLive::acquire()
    // every 0.3 ms on a high-resolution timer: 3,300 wake-ups per second for 60 captures, and a new capture still
    // waited for the next poll. The guest thread now signals after the capture is published (so the woken thread
    // always finds it) and the thread sleeps in between. While pre-warming is held back it keeps the 0.3 ms poll.
    // GDL_SCENE_PREP_POLL=1: the poll as before (comparison).
    HANDLE capture_signal_ = env_number("GDL_SCENE_PREP_POLL", 0) != 0 ? nullptr : CreateEventW(nullptr, FALSE, FALSE, nullptr);     // auto-reset; null: the poll
    void capture_published() { if (capture_signal_) SetEvent(capture_signal_); }
    void wait_for_capture() {
        // an event set while the thread was busy leaves it signalled: the wait then returns at once and acquire() decides
        if (capture_signal_) {
            if (!prewarm_.active) WaitForSingleObject(capture_signal_, 50);      // the timeout only bounds the stop check
            else WaitForSingleObject(capture_signal_, g_pacing_pressure.load(std::memory_order_relaxed) ? 3 : 2);
        } else short_wait(std::chrono::microseconds(300));
    }
    // Swaps (0x800FB548 and system-text presents) counted when each capture was made, by sequence number.
    static void capture_sink(const SceneLive::Published& p, const uint8_t* rdram, void* user) {
        LiveSceneSource* self = static_cast<LiveSceneSource*>(user);
        {   // code characters' select art (textures::hud_alias): what this very frame shows, kept with the capture.
            // Gate on character select (0x400A), active select-column states (4/5), or player/revision changes so
            // steady gameplay captures skip map allocation and alias_mutex_ locking when no aliases are active.
            const uint32_t gs = p.frame.state.game_state;
            const uint64_t hud_rev = gdl::textures::hud_revision.load(std::memory_order_relaxed);
            bool need_query = !self->last_alias_valid_ || (gs & 0xFFFFu) == 0x400Au ||
                              gs != self->last_alias_state_ || hud_rev != self->last_alias_hud_rev_;
            uint32_t players[8] = {};
            if (rdram) {
                constexpr uint32_t kPlayers = 0x8021E3F0u - 0x80000000u, kStride = 0x964u;
                for (uint32_t s = 0; s < 4; ++s) {
                    const uint32_t base = kPlayers + s * kStride;
                    uint32_t st = 0, mp = 0;
                    std::memcpy(&st, rdram + base + 0xC8u, 4);
                    std::memcpy(&mp, rdram + base + 0xD0u, 4);
                    players[s * 2] = st; players[s * 2 + 1] = mp;
                    if (st == 4 || st == 5 || st != self->last_alias_players_[s * 2] || mp != self->last_alias_players_[s * 2 + 1])
                        need_query = true;
                }
            }
            if (need_query) {
                self->last_capture_aliases_ = gdl::textures::capture_hud_aliases(rdram, gdl::scene::kGuestRamSize);
                self->last_alias_state_ = gs;
                self->last_alias_hud_rev_ = hud_rev;
                std::memcpy(self->last_alias_players_, players, sizeof players);
                self->last_alias_valid_ = true;
            }
            const size_t slot = p.sequence & 255;
            if (self->last_capture_aliases_ || self->alias_slot_set_[slot]) {
                std::lock_guard lock(self->alias_mutex_);
                self->aliases_at_[slot] = self->last_capture_aliases_;
                self->alias_slot_set_[slot] = self->last_capture_aliases_ ? 1 : 0;
            }
        }
        self->swaps_at_[p.sequence & 255].store(self->live_.presents() + self->live_.source_a_presents(), std::memory_order_relaxed);
        g_next_capture.store(p.sequence + 1, std::memory_order_relaxed);
        // The pages this capture's snapshot found written (page_log_query, a moment ago on this thread), filed under its
        // sequence number before the capture is published: the preparation thread finds them when it acquires it.
        if (PageLog& log = self->page_log_; log.pending_valid) {
            std::vector<uint32_t> next;
            {
                std::lock_guard lock(log.mutex);
                if (log.entries.size() >= PageLog::kMaxEntries) {
                    // nobody reads the lists (no preparation thread yet, or it waits for the presenter): drop them all,
                    // this capture's included; buffers that hold an older snapshot are copied whole again
                    for (PageLog::Entry& e : log.entries) if (log.spare.size() < 8) { e.pages.clear(); log.spare.push_back(std::move(e.pages)); }
                    log.entries.clear();
                    log.reset_sequence = p.sequence;
                    log.pending.pages.clear(); log.pending.all = false;
                } else {
                    if (!log.spare.empty()) { next = std::move(log.spare.back()); log.spare.pop_back(); }
                    log.pending.sequence = p.sequence;
                    log.entries.push_back(std::move(log.pending));
                    log.pending = PageLog::Entry{};
                    log.pending.pages = std::move(next);
                }
            }
            log.pending_valid = false;
        }
    }
    // Preparation thread: the capture's RAM snapshot into one of this source's buffers. With the page lists only the
    // pages written since the buffer's own snapshot are copied; every other page of it already holds the same bytes.
    void copy_ram(int slot, const SceneLive::Published& p) {
        std::vector<uint8_t>& ram = ram_pool_[static_cast<size_t>(slot)];
        constexpr size_t kPages = kRamPages;
        uint64_t copied = kPages;
        bool full = true;
        if (page_log_on_) {
            if (w_slot_dirty_.empty()) {
                w_slot_dirty_.assign(ram_pool_.size(), {});
                w_slot_seq_.assign(ram_pool_.size(), 0);
            }
            uint64_t reset = 0;
            bool all_dirty = false;
            std::array<uint64_t, kRamMaskWords> delta{};
            {
                std::lock_guard lock(page_log_.mutex);
                reset = page_log_.reset_sequence;
                // only the lists up to this capture: a later capture's pages stay for the buffer that takes that capture
                while (!page_log_.entries.empty() && page_log_.entries.front().sequence <= p.sequence) {
                    PageLog::Entry& e = page_log_.entries.front();
                    if (e.all) all_dirty = true;
                    else if (!all_dirty) {
                        for (const uint32_t page : e.pages)
                            if (page < kPages) delta[page >> 6] |= uint64_t{1} << (page & 63u);
                    }
                    if (page_log_.spare.size() < 8) { e.pages.clear(); page_log_.spare.push_back(std::move(e.pages)); }
                    page_log_.entries.pop_front();
                }
            }
            if (all_dirty) {
                for (auto& mask : w_slot_dirty_) mask.fill(~uint64_t{0});
            } else {
                for (auto& mask : w_slot_dirty_)
                    for (size_t w = 0; w < kRamMaskWords; ++w) mask[w] |= delta[w];
            }
            const uint64_t have = w_slot_seq_[static_cast<size_t>(slot)];     // the capture this buffer holds (0: none)
            full = !have || have < reset || have >= p.sequence || ram.size() != gdl::scene::kGuestRamSize || p.ram.size() != gdl::scene::kGuestRamSize;
            auto& dirty = w_slot_dirty_[static_cast<size_t>(slot)];
            if (!full) {
                copied = 0;
                const uint8_t* const src = p.ram.data();
                uint8_t* const dst = ram.data();
                size_t run_start = kPages;
                for (size_t w = 0; w < kRamMaskWords; ++w) {
                    uint64_t bits = dirty[w];
                    if constexpr (kPages % 64 != 0) {
                        if (w == kRamMaskWords - 1) bits &= (uint64_t{1} << (kPages % 64)) - 1u;
                    }
                    if (!bits) {
                        if (run_start < kPages) {
                            const size_t run_end = w * 64;
                            std::memcpy(dst + run_start * 4096, src + run_start * 4096, (run_end - run_start) * 4096);
                            copied += run_end - run_start;
                            run_start = kPages;
                        }
                        continue;
                    }
                    if (bits == ~uint64_t{0} && w * 64 + 64 <= kPages) {
                        if (run_start == kPages) run_start = w * 64;
                        continue;
                    }
                    unsigned bit = 0;
                    if (run_start < kPages) {
                        const unsigned ones = static_cast<unsigned>(std::countr_one(bits));
                        if (ones < 64) {
                            const size_t run_end = std::min(w * 64 + ones, kPages);
                            std::memcpy(dst + run_start * 4096, src + run_start * 4096, (run_end - run_start) * 4096);
                            copied += run_end - run_start;
                            run_start = kPages;
                        }
                        bit = ones;
                        bits = (ones >= 64) ? 0ull : (bits >> ones);
                    }
                    while (bits) {
                        const unsigned skip = static_cast<unsigned>(std::countr_zero(bits));
                        bit += skip;
                        bits >>= skip;
                        const unsigned ones = static_cast<unsigned>(std::countr_one(bits));
                        const size_t start = w * 64 + bit;
                        if (bit + ones >= 64 && w * 64 + 64 <= kPages) {
                            run_start = start;
                            break;
                        }
                        const size_t end = std::min(start + ones, kPages);
                        std::memcpy(dst + start * 4096, src + start * 4096, (end - start) * 4096);
                        copied += end - start;
                        bit += ones;
                        bits = (ones >= 64) ? 0ull : (bits >> ones);
                    }
                }
                if (run_start < kPages) {
                    std::memcpy(dst + run_start * 4096, src + run_start * 4096, (kPages - run_start) * 4096);
                    copied += kPages - run_start;
                }
                if (ram_verify_) {
                    uint64_t differing = 0;
                    for (size_t i = 0; i < gdl::scene::kGuestRamSize; ++i) differing += dst[i] != src[i];
                    pool_mismatches_.fetch_add(differing, std::memory_order_relaxed);
                }
            }
            dirty.fill(0);
            w_slot_seq_[static_cast<size_t>(slot)] = p.sequence;
        }
        if (full) ram = p.ram;                          // assignment keeps the capacity: no allocation in steady state
        pool_copies_.fetch_add(1, std::memory_order_relaxed);
        pool_pages_copied_.fetch_add(copied, std::memory_order_relaxed);
    }
    static constexpr size_t kRamPages = gdl::scene::kGuestRamSize / 4096;
    static constexpr size_t kRamMaskWords = (kRamPages + 63) / 64;
    PageLog page_log_;
    bool page_log_on_ = false, ram_verify_ = false;                 // set in the constructor
    std::vector<std::array<uint64_t, kRamMaskWords>> w_slot_dirty_; // preparation thread: per-slot dirty-page bitmask since that buffer's snapshot
    std::vector<uint64_t> w_slot_seq_;                              // preparation thread: per buffer the capture it holds
    std::atomic<uint64_t> pool_copies_{0}, pool_pages_copied_{0}, pool_mismatches_{0};
    std::atomic<double> prep_cpu_ms_{0.0};
    std::atomic<uint64_t> swaps_at_[256] = {};
    std::mutex alias_mutex_;                                             // aliases_at_: guest thread writes, worker reads
    std::shared_ptr<const gdl::textures::HudAliases> aliases_at_[256];   // by capture sequence, like swaps_at_
    uint32_t last_alias_state_ = ~0u;                                    // guest thread only
    uint64_t last_alias_hud_rev_ = 0;
    uint32_t last_alias_players_[8] = {};
    bool last_alias_valid_ = false;
    std::shared_ptr<const gdl::textures::HudAliases> last_capture_aliases_;
    uint8_t alias_slot_set_[256] = {};
    // Presenter thread: the aliases of the captures submitted to the driver, by sequence. The driver displays its newest
    // capture, a blend of the two newest or (latency) of the two before, so the table must follow the displayed pair,
    // not the newest submission: a global "newest two" table left the oldest held capture without its aliases and its
    // frames showed the plain base class (the select-screen flicker while walking the code characters).
    struct AliasSlot { uint64_t sequence = ~0ull; std::shared_ptr<const gdl::textures::HudAliases> aliases; };
    static constexpr size_t kAliasSlots = 8;                             // > the driver's 3 held captures
    AliasSlot submitted_aliases_[kAliasSlots];
    std::shared_ptr<const gdl::textures::HudAliases> shown_alias_a_, shown_alias_b_;
    std::shared_ptr<const gdl::textures::HudAliases> submitted_aliases(uint64_t sequence) const {
        const AliasSlot& s = submitted_aliases_[sequence % kAliasSlots];
        return s.sequence == sequence ? s.aliases : nullptr;
    }
    // SceneDriver::BeforeRender: B's table, plus A's for textures only A names (an interpolated frame mixes both).
    static void aliases_for_display(void* user, uint64_t sequence_a, uint64_t sequence_b) {
        LiveSceneSource* self = static_cast<LiveSceneSource*>(user);
        auto b = self->submitted_aliases(sequence_b);
        auto a = sequence_a ? self->submitted_aliases(sequence_a) : nullptr;
        if (a == self->shown_alias_a_ && b == self->shown_alias_b_) return;   // same tables as the last frame
        self->shown_alias_a_ = a; self->shown_alias_b_ = b;
        gdl::textures::HudAliases merged;
        if (b) merged = *b;
        if (a && a != b) merged.insert(a->begin(), a->end());
        gdl::textures::set_hud_aliases(std::move(merged));
    }
    bool load_frames_ = true, hold_ = true, captured_since_present_ = true;     // guest thread (true: the first present is not judged)
    // presenter thread: DAC tables (round 7)
    bool dac_ = true, log_gamma_ = false, log_blits_ = false;
    uint32_t lb_state_ = ~0u, lb_drawn_ = ~0u, lb_skipped_ = ~0u;
    uint64_t dac_version_ = 0, log_version_ = ~0ull;
    uint32_t log_state_ = ~0u;
    float log_gamma0_ = -1.0f;
    std::atomic<uint64_t> load_captures_{0}, uncaptured_presents_{0};
    std::string internal_resolution_ = "match";
    std::mutex scene_mutex_;
    std::string scene_request_[6];
    std::atomic<bool> scene_pending_{false};
public:
    void update_a_suppression() const {
        static const bool pairs = scene_getenv("GDL_SCENE_PAIRS") != nullptr;
        gdl::gpu::picture::b_suppresses_a.store(
            enabled_.load(std::memory_order_relaxed) && !failed_ && !g_force_a.load(std::memory_order_relaxed) &&
            !pairs && scanout_fallback_ == 0 && !returning_.load(std::memory_order_relaxed),
            std::memory_order_release);
    }
    void request_enabled(bool enabled) {
        enabled_.store(enabled, std::memory_order_release);
        update_a_suppression();
    }
    // Any thread (menu Apply): HUD style / scale / filter; applied at the next displayed frame (the targets are
    // recreated when the style changes). Empty strings keep the default. Names of the settings accepted too.
    void request_hud(const std::string& style, const std::string& scale, const std::string& filter) {
        std::lock_guard lock(hud_mutex_);
        hud_request_[0] = style; hud_request_[1] = scale; hud_request_[2] = filter;
        hud_pending_.store(true);
    }
    void request_scene(const std::string& internal, const std::string& aspect,
                       const std::string& msaa, const std::string& interpolate,
                       const std::string& latency, const std::string& margin) {
        std::lock_guard lock(scene_mutex_);
        scene_request_[0] = internal;
        scene_request_[1] = aspect;
        scene_request_[2] = msaa;
        scene_request_[3] = interpolate;
        scene_request_[4] = latency;
        scene_request_[5] = margin;
        scene_pending_.store(true);
    }
    // Scene options switched in the menu are read when the renderer is created,
    // so put them in the environment and recreate the renderer next frame.
    void request_rt(const std::string& level, const std::string& gi = {}, const std::string& volumetrics = {},
                    const std::string& depth_of_field = {},
                    const std::string& particles = {}, const std::string& materials = {},
                    const std::string& pbr_textures = {}, const std::string& transparency = {},
                    const std::string& environment = {}, const std::string& geometry = {},
                    const std::string& adaptive = {}, const std::string& gore = {},
                    const std::string& enhancements = {},
                    const std::vector<std::pair<std::string, std::string>>& recreate_options = {}) {
        bool options_changed = false;
        for (const auto& option : recreate_options) {
            const char* old_value = scene_getenv(option.first.c_str());
            if (option.second != (old_value && *old_value ? std::string(old_value) : recreate_option_default(option.first))) options_changed = true;
        }
        const char* cur = scene_getenv("GDL_SCENE_RT");
        const char* old_gi = scene_getenv("GDL_SCENE_RT_GI");
        const char* old_volumetrics = scene_getenv("GDL_SCENE_VOLUMETRICS");
        const char* old_depth_of_field = scene_getenv("GDL_SCENE_DOF");
        const char* old_particles = scene_getenv("GDL_SCENE_PARTICLES");
        const char* old_materials = scene_getenv("GDL_SCENE_MATERIALS");
        const char* old_pbr_textures = scene_getenv("GDL_SCENE_PBR_TEXTURES");
        const char* old_transparency = scene_getenv("GDL_SCENE_TRANSPARENCY");
        const char* old_environment = scene_getenv("GDL_SCENE_ENVIRONMENT");
        const char* old_geometry = scene_getenv("GDL_SCENE_GEOMETRY");
        const char* old_adaptive = scene_getenv("GDL_SCENE_ADAPTIVE");
        const char* old_enhancements = scene_getenv("GDL_SCENE_ENHANCEMENTS");
        const char* old_gore = scene_getenv("GDL_SCENE_GORE");
        if (!options_changed && (cur ? std::string(cur) : std::string("off")) == level &&
            (gi.empty() || std::string(old_gi ? old_gi : "") == gi) &&
            (volumetrics.empty() || std::string(old_volumetrics ? old_volumetrics : "") == volumetrics) &&
            (depth_of_field.empty() || std::string(old_depth_of_field ? old_depth_of_field : "") == depth_of_field) &&
            (particles.empty() || std::string(old_particles ? old_particles : "") == particles) &&
            (materials.empty() || std::string(old_materials ? old_materials : "") == materials) &&
            (pbr_textures.empty() || std::string(old_pbr_textures ? old_pbr_textures : "") == pbr_textures) &&
            (transparency.empty() || std::string(old_transparency ? old_transparency : "") == transparency) &&
            (environment.empty() || std::string(old_environment ? old_environment : "") == environment) &&
            (geometry.empty() || std::string(old_geometry ? old_geometry : "") == geometry) &&
            (adaptive.empty() || std::string(old_adaptive ? old_adaptive : "") == adaptive) &&
            (enhancements.empty() || enhancements == (old_enhancements ? old_enhancements : "0")) &&
            (gore.empty() || std::string(old_gore ? old_gore : "off") == gore)) return;
        scene_putenv("GDL_SCENE_RT", level.c_str());
        if (!gi.empty()) scene_putenv("GDL_SCENE_RT_GI", gi.c_str());
        if (!volumetrics.empty()) scene_putenv("GDL_SCENE_VOLUMETRICS", volumetrics.c_str());
        if (!depth_of_field.empty()) scene_putenv("GDL_SCENE_DOF", depth_of_field.c_str());
        if (!particles.empty()) scene_putenv("GDL_SCENE_PARTICLES", particles.c_str());
        if (!materials.empty()) scene_putenv("GDL_SCENE_MATERIALS", materials.c_str());
        if (!pbr_textures.empty()) scene_putenv("GDL_SCENE_PBR_TEXTURES", pbr_textures.c_str());
        if (!transparency.empty()) scene_putenv("GDL_SCENE_TRANSPARENCY", transparency.c_str());
        if (!environment.empty()) scene_putenv("GDL_SCENE_ENVIRONMENT", environment.c_str());
        if (!geometry.empty()) scene_putenv("GDL_SCENE_GEOMETRY", geometry.c_str());
        if (!adaptive.empty()) scene_putenv("GDL_SCENE_ADAPTIVE", adaptive.c_str());
        for (const auto& option : recreate_options) scene_putenv(option.first.c_str(), option.second);
        update_motion();
        if (!enhancements.empty()) {
            scene_putenv("GDL_SCENE_ENHANCEMENTS", enhancements.c_str());
            live_.set_enhancements(static_cast<unsigned>(env_number("GDL_SCENE_ENHANCEMENTS", 0)) & gdl::scene::kSceneEnhancementMask);
        }
        if (!gore.empty()) {
            scene_putenv("GDL_SCENE_GORE", gore.c_str());
            live_.set_gore_level(env_gore_level());
        }
        rt_pending_.store(true);
    }
private:
    // The heroes' own performances (scene/hero_perform.h). A player in first person keeps the arcade's: that view shows its arms.
    struct HeroMotion final : gdl::scene::HeroPerformer {
        void step(const GuestRam& ram) override {
            set_arcade(static_cast<unsigned>(fp::active.load(std::memory_order_relaxed)));
            HeroPerformer::step(ram);
        }
    };
    HeroMotion hero_motion_;
    void update_motion() {
        hero_motion_.open(gdl::scene::performances_wanted(scene_getenv("GDL_HD_HEROES"), scene_getenv("GDL_HERO_MOTION"))
                         ? gdl::scene::performance_folder() : std::filesystem::path{});
    }
    void set_hud(const std::string& style, const std::string& scale, const std::string& filter) {
        hud_style_ = style == "original" || style == "original_pixels" ? HudStyle::original
                   : style == "inline" ? HudStyle::in_picture : HudStyle::highres;
        hud_integer_ = scale == "integer";
        hud_nearest_ = filter == "nearest";
    }
    std::mutex hud_mutex_;
    std::string hud_request_[3];
    std::atomic<bool> hud_pending_{false};
    std::atomic<bool> rt_pending_{false};
public:
    // Aspect of the 3D view this source draws ("window" resolved); 0 until the renderer was first created.
    // The drawn 3D view's aspect: 4:3 unless the wide view is on (0 before the first frame).
    float view_aspect() const {
        if (!created_aspect_.load(std::memory_order_relaxed)) return 0.0f;
        return wide_.load(std::memory_order_relaxed) ? current_aspect_.load(std::memory_order_relaxed) : 4.0f / 3.0f;
    }
    ~LiveSceneSource() override {
        g_source_destroyed.store(true, std::memory_order_release);     // guest_event: no further use of this object
        gdl::gpu::picture::b_suppresses_a.store(false, std::memory_order_release);
        gdl::gpu::set_scene_source(nullptr);
        stop_.store(true);
        capture_published();      // wakes the preparation thread (the event itself stays open: the guest thread may still signal it)
        if (build_) { if (build_->thread.joinable()) build_->thread.join(); build_.reset(); g_rebuilding.store(false); }
        picture::scene_startup.store(picture::SceneStartup::Inactive);
        if (worker_.joinable()) worker_.join();
        { std::lock_guard lock(tb_mutex_); tb_stop_ = true; }
        tb_cv_.notify_all();
        for (std::thread& t : tb_threads_) if (t.joinable()) t.join();
        retire_cv_.notify_all();
        if (retirer_.joinable()) retirer_.join();
        if (scene_getenv("GDL_PRESENT_LOG")) report();
        if (trace_path_) if (std::FILE* f = std::fopen(trace_path_, "w")) {
            std::fprintf(f, "frame,t0,ms,result,new_capture,flush,kind,repeat,cut,gap,t,content,display,seq_b,vbl,textures,meshes,waits,starved,gpu_ms,render_cpu_ms,capture_age_ms,"
                            "built_textures,built_meshes,tex_load_ms,mesh_decode_ms,prep_ms,adopted,queue,capture_cost_ms,"
                            "a_published,a_since_capture,system_swaps,captures_live,cap_vbl,game_state,hold,swaps,swaps_at_capture,objects,reused,panes,late_pso\n");
            for (const TraceRow& r : trace_)
                std::fprintf(f, "%llu,%.6f,%.3f,%u,%u,%u,%u,%u,%u,%u,%.4f,%.4f,%.4f,%llu,%u,%u,%u,%u,%llu,%.3f,%.3f,%.3f,%u,%u,%.3f,%.3f,%.3f,%u,%u,%.4f,%llu,%llu,%llu,%llu,%u,0x%04X,%u,%llu,%llu,%u,%u,%u,%u\n", (unsigned long long)r.frame, r.t0, r.ms,
                             unsigned(r.result), unsigned(r.new_capture), unsigned(r.flush), unsigned(r.kind), unsigned(r.repeat), unsigned(r.cut), unsigned(r.gap),
                             double(r.t), r.content, r.display, (unsigned long long)r.seq_b, r.vbl, r.textures, r.meshes, r.waits, (unsigned long long)r.starved,
                             r.gpu_ms, r.render_cpu_ms, r.capture_age_ms, r.built_textures, r.built_meshes, r.tex_load_ms, r.mesh_decode_ms, r.prep_ms, r.adopted, r.queue, r.capture_cost_ms,
                             (unsigned long long)r.a_published, (unsigned long long)r.a_since_capture, (unsigned long long)r.system_swaps, (unsigned long long)r.captures_live,
                             r.cap_vbl, r.game_state, unsigned(r.hold), (unsigned long long)r.swaps, (unsigned long long)r.swaps_at_capture, r.objects, r.reused, r.panes, r.late_pso);
            std::fclose(f);
        }
        try {
            if (renderer_) renderer_->wait_for_gpu();
            // The retire thread stops without emptying its list: whatever it still holds (a discarded renderer, retired GPU
            // objects) goes now, while the texture sources it was built with (declared after garbage_) still exist.
            const auto drain_garbage = [this] {
                std::vector<std::shared_ptr<void>> drop;
                { std::lock_guard lock(queue_mutex_); drop.swap(garbage_); }
                drop.clear();
            };
            drain_garbage();
            queue_.clear(); last_item_.reset(); w_prewarm_item_.reset();
            if (content_adapter_) { content_adapter_->Release(); content_adapter_ = nullptr; }
            driver_.reset(); renderer_.reset(); release_targets();
            drain_garbage();
        } catch (...) {}
        // This object goes only when the process ends (the static in start_scene_source), and main() ends it directly after the
        // static destructors: the system takes the cached textures back at once. Releasing thousands of them one by one kept
        // the process running for 4 to 10 s after its window was gone, and past 10 s the exit deadline ended it.
        try { (void)new auto(std::move(w_content_)); (void)new auto(std::move(w_lm_content_)); } catch (...) {}
    }
    void request_recreate() { rt_pending_.store(true); }

    bool image_for(const gdl::gpu::FrameTime& time, ID3D12GraphicsCommandList* cmd, GpuImage& image) override {
        if (failed_) return false;
        if (!enabled_.load(std::memory_order_acquire)) {
            picture::scene_startup.store(picture::SceneStartup::Inactive);
            returning_.store(true, std::memory_order_relaxed);
            return false;
        }
        if (picture::scene_startup.load() == picture::SceneStartup::Inactive)
            picture::scene_startup.store(renderer_ ? picture::SceneStartup::Installed : picture::SceneStartup::Preparing);
        if (worker_failed_.load(std::memory_order_acquire)) {   // the preparation thread stopped on an error
            failed_ = true;
            picture::scene_startup.store(picture::SceneStartup::Failed);
            gdl::gpu::picture::b_suppresses_a.store(false, std::memory_order_release);
            return false;
        }
        try {
            row_ = TraceRow{};
            row_.frame = time.frame_index;
            const auto t0 = Clock::now();
            row_.t0 = seconds_of(t0);
            if (g_force_a.load(std::memory_order_relaxed)) {
                gdl::gpu::picture::b_suppresses_a.store(false, std::memory_order_relaxed);
                g_last_result.store(6u, std::memory_order_relaxed);
                return false;
            }
            update_a_suppression();
            bool shown = frame(time, cmd, image);
            if (shown && last_item_) g_last_cap_vbl.store(last_item_->vbl_count, std::memory_order_relaxed);
            // No arcade scanout ever (user, 2026-11-29): whenever the scene source has nothing new (a level / screen change
            // being prepared, a system-text swap, scanouts without a capture, the driver empty), the presenter keeps the last
            // scene-renderer picture (HD, widescreen, HD HUD) instead of the 4:3 low-resolution source A; before the first
            // picture it shows black. GDL_SCENE_SCANOUT_FALLBACK=1 restores the old hand-over.
            // Not after the player switched this source off and on (F10): its last picture is then as old as the switch, so the
            // arcade picture they are looking at stays until the first new one.
            if (shown && returning_.exchange(false, std::memory_order_relaxed)) update_a_suppression();
            if (!shown && !failed_ && scanout_fallback_ == 0 && !returning_.load(std::memory_order_relaxed)) shown = hold(cmd, image);
            g_last_result.store(shown ? (row_.hold ? 5u : 0u) : row_.result, std::memory_order_relaxed);
            if (!trace_path_) return shown;
            row_.ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            if (shown) row_.result = 0;
            if (renderer_) {
                const auto& rs = renderer_->stats();
                row_.textures = rs.textures + rs.lightmaps; row_.meshes = rs.meshes; row_.waits = rs.waits; row_.gpu_ms = rs.gpu_ms; row_.render_cpu_ms = rs.cpu_ms; row_.late_pso = rs.late_pso;
                if (shown && !row_.hold) { row_.objects = rs.objects; }
                if (shown) { row_.built_textures = rs.built_textures; row_.built_meshes = rs.built_meshes; row_.tex_load_ms = rs.tex_load_ms; row_.mesh_decode_ms = rs.mesh_decode_ms; }
            }
            if (driver_) { row_.starved = driver_->stats().starved; row_.panes = uint32_t(driver_->panes_drawn()); }
            row_.a_published = gdl::gpu::source_exchange().published.load(std::memory_order_relaxed);
            row_.a_since_capture = row_.a_published - a_published_at_capture_;
            row_.system_swaps = live_.source_a_presents(); row_.captures_live = live_.captures();
            row_.swaps = live_.presents() + live_.source_a_presents(); row_.swaps_at_capture = swaps_at_capture_;
            if (last_item_) { row_.cap_vbl = last_item_->vbl_count; row_.game_state = last_item_->frame.state.game_state; }
            trace_.push_back(row_);
            return shown;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "scene source stopped (%s); showing the Voodoo-level picture\n", e.what());
            failed_ = true;
            picture::scene_startup.store(picture::SceneStartup::Failed);
            gdl::gpu::picture::b_suppresses_a.store(false, std::memory_order_release);
            return false;
        }
    }
    // A capture is prepared and not shown yet (pre-warm items do not count).
    bool announces_images() override { return true; }
    bool image_waiting() override {
        std::lock_guard lock(queue_mutex_);
        return std::any_of(queue_.begin(), queue_.end(), [](const std::unique_ptr<Item>& q) { return q->ram >= 0; });
    }
    void end_frame(ID3D12GraphicsCommandList* cmd, bool) override {
        if (!sampled_) return;
        transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        sampled_ = false;
    }

private:
    // ---- one capture on its way from the preparation thread to the presenter
    struct PreparedTex {
        bool lightmap = false; uint32_t tid = 0, model = 0, offset_word = 0, texture_mode = 0;
        std::shared_ptr<gdl::scene_render::PreparedTexture> tex; int16_t uv_slot = -1; uint8_t aspect = 0;
    };
    struct Item {
        uint64_t camera_round = 0;
        uint64_t texture_revision=0;
        gdl::scene::SceneFrame frame;
        uint64_t sequence = 0, a_published = 0, system_swaps = 0, swaps_at_capture = 0;
        uint32_t vbl_count = 0, gaps_before = 0, dropped_before = 0, prev_present_vbl = 0;
        int64_t capture_time_ns = 0;
        uint32_t capture_cost_ns = 0;
        int ram = -1;
        bool flush = false;
        uint64_t readopt = 0;                  // the re-preparation for a renderer waiting to be installed (finish_readopt)
        std::vector<uint32_t> forget_models;   // model slots whose model was replaced in place (no flush): the renderer forgets what it learnt of them
        std::shared_ptr<const gdl::textures::HudAliases> hud_aliases;   // code characters' select art at this capture
        double prep_ms = 0;
        double ready_lag_ms = 0;   // capture (guest thread) to queued for the presenter (after preparation)
        std::vector<PreparedTex> textures;
        std::vector<std::pair<uint32_t, std::unique_ptr<gdl::scene::Mesh>>> meshes;
    };
    struct MeshRefs {
        uint32_t model = 0, base = 0; std::vector<uint32_t> tids; std::vector<gdl::scene::LightMapDesc> lightmaps;
        uint64_t hash = 0; bool prewarmed = false, checked = false;
    };
    template <class T> static void mix(uint64_t& h, const std::vector<T>& v) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(v.data());
        for (size_t i = 0, n = v.size() * sizeof(T); i < n; ++i) { h ^= p[i]; h *= 0x100000001B3ull; }
    }
    static uint64_t mesh_hash(const gdl::scene::Mesh& m) {
        uint64_t h = 0xCBF29CE484222325ull;
        mix(h, m.pos); mix(h, m.uv); mix(h, m.uv2); mix(h, m.nrm); mix(h, m.shade);
        for (const gdl::scene::MeshTri& t : m.tris) { const uint32_t w[6] = {t.i0, t.i1, t.i2, t.tex, static_cast<uint32_t>(t.lightmap), uint32_t(t.cull) << 8 | t.sign}; for (uint32_t x : w) { h ^= x; h *= 0x100000001B3ull; } }
        return h;
    }
    static constexpr unsigned ram_buffers = 8;

    // ------------------------------------------------------------ preparation thread
    void work() {
        gdl::perf::name_thread("scene_prepare");
        // kEvery supplies RAM on every capture. The triple buffer keeps the
        // last acquired slot exclusively ours across unsuccessful polls.
        const SceneLive::Published* snapshot = nullptr;
        while (!stop_.load()) {
            const SceneLive::Published* p = live_.acquire();
            if (p) snapshot = p->has_ram ? p : nullptr;
            // With fast loading the loading state lasts a moment only and the level's first frame (0x400B) runs ahead of real
            // time behind a held picture: still a load, all builders go on.
            tb_loading_.store(prewarm_full_builders(w_last_state_) ||
                              ((w_last_state_ & 0xFFFFu) == 0x400Bu && gdl::graphics::scanout_run_ahead.load(std::memory_order_relaxed)),
                              std::memory_order_relaxed);
            // A new renderer waits to be installed (poll_build): everything is prepared again for it, here, while the current
            // one keeps drawing; from now on textures are made with the new one (worker_renderer).
            const uint64_t readopt = readopt_request_.load(std::memory_order_acquire);
            const bool readopt_now = readopt != w_readopt_done_;
            if (readopt_now) { std::lock_guard lock(renderer_mutex_); readopt_renderer_ = pending_renderer_; }
            if (readopt_now && !p) { readopt_from_snapshot(snapshot, readopt); w_readopt_done_ = readopt; continue; }
            if (!p) {
                bool worked = false;
                tb_merge();
                // While a level loads (0x400D) nothing is shown that waits for this work and the guest is not interactive, so the
                // pre-warming goes on even when the simulation is late (a faster load makes it late all the time) and at normal priority.
                const bool loading = (w_last_state_ & 0xFFFFu) == 0x400Du;
                const bool pressure = g_pacing_pressure.load(std::memory_order_relaxed);
                if (snapshot && prewarm_.active && (!pressure || loading)) {
                    // background work: never in the way of the simulation or the presenter on a busy machine
                    const bool lower = prewarm_low_ && !loading;
                    if (lower) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                    const auto s0 = Clock::now(); const double cpu0 = trace_path_ ? thread_cpu_ms() : 0.0;
                    worked = prewarm_step(snapshot->ram, prewarm_budget_ms(pressure));
                    if (!live_.pending()) content_enforce(); // otherwise enforced by prepare below
                    if (lower) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
                    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - s0).count();
                    if (ms > prewarm_step_max_ms_) prewarm_step_max_ms_ = ms;
                    w_idle_step_ms_ = ms; w_idle_step_low_ = lower; w_idle_steps_ms_ += ms; ++w_idle_steps_;
                    if (ms > 20.0) { ++prewarm_slow_steps_; if (trace_path_) std::fprintf(stderr, "SCENE PREWARM slow step: %.1f ms (thread CPU %.1f ms, low priority %d, state 0x%04X)\n", ms, thread_cpu_ms() - cpu0, int(lower), w_last_state_ & 0xFFFFu); }
                }
                if (!worked) wait_for_capture();
                continue;
            }
            // GDL_SCENE_TRACE: a capture that waited for this thread (taken later than 50 ms after it was made), and what the
            // thread did meanwhile: the pre-warm steps since the capture before it, and the wait for a RAM buffer below
            const double taken_late_ms = (double(steady_ns()) - double(p->capture_time_ns)) * 1e-6;
            const auto slot_wait_t0 = Clock::now();
            int slot = -1;
            while (!stop_.load()) {
                { std::lock_guard lock(queue_mutex_); if (!ram_free_.empty()) { slot = ram_free_.back(); ram_free_.pop_back(); } }
                if (slot >= 0) break;
                // the presenter is stalled: captures are replaced meanwhile. Source switched off (nobody takes the queue):
                // a slow poll instead of 3,300 wake-ups a second for as long as it stays off
                short_wait(std::chrono::microseconds(enabled_.load(std::memory_order_relaxed) ? 300 : 5000));
            }
            if (slot < 0) break;
            if (trace_path_) {
                const double slot_ms = std::chrono::duration<double, std::milli>(Clock::now() - slot_wait_t0).count();
                if (taken_late_ms > 50.0 || slot_ms > 25.0)
                    std::fprintf(stderr, "SCENE WORK late: capture vbl %u state 0x%04X taken %.1f ms after it was made (replaced before it: %u); since the previous capture: %llu pre-warm steps, %.1f ms in all, last %.1f ms (low priority %d); waited %.1f ms for a RAM buffer\n",
                                 p->vbl_count, p->frame.state.game_state & 0xFFFFu, taken_late_ms, unsigned(p->dropped_before), (unsigned long long)w_idle_steps_, w_idle_steps_ms_, w_idle_step_ms_, int(w_idle_step_low_), slot_ms);
            }
            w_idle_steps_ = 0; w_idle_steps_ms_ = 0; w_idle_step_ms_ = 0;
            try {
            const auto t0 = Clock::now();
            auto item = std::make_unique<Item>();
            // the frame of an item the presenter has finished with: its vectors keep their capacity, so the copy below does not
            // allocate and page-fault a fresh set per capture (0.19 ms against 0.01 ms for 1,000 objects, measured)
            { std::lock_guard lock(queue_mutex_); if (!spare_frames_.empty()) { item->frame = std::move(spare_frames_.back()); spare_frames_.pop_back(); } }
            item->texture_revision=gdl::textures::world_revision.load();
            if(w_texture_revision_!=item->texture_revision){w_texture_revision_=item->texture_revision;content_clear();item->flush=true;}
            item->frame = p->frame;
            if (item->frame.gore.combat_sounds)
                gdl::pending_combat_sounds.fetch_or(item->frame.gore.combat_sounds, std::memory_order_relaxed);
            item->sequence = p->sequence; item->vbl_count = p->vbl_count; item->gaps_before = p->gaps_before;
            item->dropped_before = p->dropped_before; item->prev_present_vbl = p->prev_present_vbl; item->capture_time_ns = p->capture_time_ns; item->capture_cost_ns = p->capture_cost_ns;
            item->a_published = gdl::gpu::source_exchange().published.load(std::memory_order_relaxed);
            item->system_swaps = live_.source_a_presents();
            item->swaps_at_capture = swaps_at_[p->sequence & 255].load(std::memory_order_relaxed);
            { std::lock_guard lock(alias_mutex_); item->hud_aliases = aliases_at_[p->sequence & 255]; }
            item->ram = slot;
            std::vector<uint8_t>& ram = ram_pool_[static_cast<size_t>(slot)];
            if (p->has_ram) copy_ram(slot, *p);         // the pages written since this buffer's snapshot (the same bytes as all of it)
            const bool have_ram = ram.size() >= gdl::scene::kGuestRamSize;
            if (have_ram) {
                const GuestRam gr(ram.data());
                const auto& st = item->frame.state;
                // a model reloaded in place (a hero picked at continue) keeps its index, base and the count: compare
                // the directory names too, or the old hero's cached meshes and textures are drawn for the new one
                const uint64_t sig = gdl::scene::model_set_signature(gr);
                // Within a screen (a level in play) the model set changes whenever a hero leaves or comes back (defeated,
                // continue, join): flushing everything for that froze the picture for 0.6 to 2.3 s each time (measured
                // 2026-12-09, four players, 30 flushes in 140 s). Everything cached is keyed by a model slot (textures,
                // light maps) or by addresses inside the model's block (meshes), so only the pieces of the hero slots
                // that hold another model now are dropped and prepared again (models_changed(), forget_slots()).
                // The level's intro (0x400B) and its play state (0x400F) are one loaded level: same level and realm id (guest 0x8021CBE8 /
                // 0x8021CE90), same models. Flushing there (a GPU idle wait plus every cache) cost a 50 to 100 ms hitch at the first
                // frame of play. The caches are keyed by model slot / model-block addresses, and what the guest loads on top of the
                // level (heroes, monsters) is handled by the model-set check below exactly as it is within play, so nothing is kept
                // that the next frames could not draw correctly. A level change always goes through the loading state 0x400D.
                const uint32_t level_id = gr.u32(0x8021CBE8u), realm_id = gr.u32(0x8021CE90u);
                const auto in_level = [](uint32_t state) { state &= 0xFFFFu; return state == 0x400Bu || state == 0x400Fu; };
                static const bool keep_level = env_number("GDL_SCENE_LEVEL_KEEP", 1) != 0;
                const bool state_changed = w_have_last_ && st.game_state != w_last_state_;
                const bool entering_load = (st.game_state & 0xFFFFu) == 0x400Du && (w_last_state_ & 0xFFFFu) != 0x400Du;
                const bool level_changed_in_play = w_have_last_ && in_level(st.game_state) && in_level(w_last_state_) &&
                                                   (level_id != w_last_level_ || realm_id != w_last_realm_);
                // Carry the boundary on every capture. Fast loading can skip all
                // displayed map frames, even when replaying the same level.
                if (in_level(st.game_state) && (!in_level(w_last_state_) || level_changed_in_play)) ++w_camera_round_;
                item->camera_round = w_camera_round_;
                w_last_level_ = level_id; w_last_realm_ = realm_id;
                if (state_changed) {
                    if (!keep_level || entering_load || level_changed_in_play) { item->flush = true; ++level_state_flushes_; }
                    else ++level_keeps_;
                }
                if (!item->flush && w_have_last_ && (st.model_count != w_last_models_ || sig != w_last_model_sig_)) {
                    // a level load (0x400D, and its hand-over to the intro) began with a flush: the slots it fills are forgotten
                    const bool loading = (st.game_state & 0xFFFFu) == 0x400Du || (w_last_state_ & 0xFFFFu) == 0x400Du;
                    if (models_changed(gr, st.model_count, item->forget_models, loading)) {
                        item->flush = true; item->forget_models.clear();
                        if (state_changed) { --level_keeps_; ++level_state_flushes_; }
                    } else if (!item->forget_models.empty()) forget_slots(item->forget_models);
                }
                if (state_changed && trace_path_)
                    std::fprintf(stderr, "SCENE LEVEL %s: capture vbl %u state 0x%04X -> 0x%04X, level 0x%X realm 0x%X (GDL_SCENE_LEVEL_KEEP=%d, forgot %zu slots)\n",
                                 item->flush ? "FLUSH" : "KEEP (no flush)",
                                 item->vbl_count, w_last_state_ & 0xFFFFu, st.game_state & 0xFFFFu, level_id, realm_id, int(keep_level), item->forget_models.size());
                if (item->flush || !w_have_last_) remember_models(gr, st.model_count, true);
                w_last_state_ = st.game_state; w_last_models_ = st.model_count; w_last_model_sig_ = sig; w_have_last_ = true;
                if (readopt_now) { item->readopt = readopt; w_readopt_done_ = readopt; }      // this capture is the re-preparation
                const bool forget = forget_.exchange(false);
                if (item->flush || forget || !w_started_ || item->readopt)
                    reset_prepared(item->readopt ? readopt_variant_.load() : content_variant_.load());
                // Models added to empty slots while a screen loads do not flush (models_changed): pre-warming that had finished
                // starts again for them (the models it already did are skipped), so that a level loading over several captures is
                // ready when its first frame is drawn.
                const uint64_t pw_sig = sig ^ (uint64_t(st.model_count) << 48);
                if (!prewarm_.active && prewarm_enabled_ && prepare_ && prewarm_.armed_signature != pw_sig) {
                    prewarm_.active = true; prewarm_.stage = prewarm_.model = prewarm_.index = prewarm_.lod = 0;
                    prewarm_.tids.clear(); prewarm_.lightmaps.clear();
                }
                prewarm_.armed_signature = pw_sig;
                cull_for_prepare(*item, gr);
                // a level / screen change: its capture is not ready for a while (light maps, textures): the presenter
                // shows the arcade scanout meanwhile (frame(), flush_prepare_since_ns_) instead of the old scene
                if (item->flush) {
                    flush_a_generation_.store(gdl::gpu::picture::a_generation.load(std::memory_order_acquire), std::memory_order_relaxed);
                    flush_prepare_since_ns_.store(steady_ns(), std::memory_order_release);
                }
                if (prepare_) {
                    const double pcpu0 = trace_path_ ? thread_cpu_ms() : 0.0;
                    const double rd = w_read_ms_, cr = w_create_ms_, me = w_mesh_ms_, lm = w_lightmap_ms_; const uint64_t nb = w_built_, nm = w_meshes_built_, nl = w_lightmaps_built_, lmc = lm_built_.load(), lmh = lm_hits_.load(), tch = content_hits_.load();
                    try { prepare(*item, gr); } catch (const std::exception&) {}
                    content_enforce();     // after the capture's textures are in the item: the budget of the content cache
                    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
                    if (ms > prepare_log_ms_ && trace_path_)
                        std::fprintf(stderr, "SCENE PREPARE slow: capture vbl %u state 0x%04X flush %d: %.1f ms; textures built %llu (read+decode %.1f ms, GPU create %.1f ms), meshes %llu (%.1f ms), light maps %llu (%.1f ms; %llu created, %llu cached), texture contents cached %llu; thread CPU %.1f ms\n",
                                     item->vbl_count, item->frame.state.game_state, int(item->flush), ms, (unsigned long long)(w_built_ - nb), w_read_ms_ - rd, w_create_ms_ - cr,
                                     (unsigned long long)(w_meshes_built_ - nm), w_mesh_ms_ - me, (unsigned long long)(w_lightmaps_built_ - nl), w_lightmap_ms_ - lm,
                                     (unsigned long long)(lm_built_.load() - lmc), (unsigned long long)(lm_hits_.load() - lmh), (unsigned long long)(content_hits_.load() - tch), thread_cpu_ms() - pcpu0);
                }
            }
            item->prep_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            if (trace_path_) prep_cpu_ms_.store(thread_cpu_ms(), std::memory_order_relaxed);     // GDL_SCENE_TRACE: this thread's CPU time so far (report())
            item->ready_lag_ms = (double(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count()) - double(item->capture_time_ns)) * 1e-6;
            std::lock_guard lock(queue_mutex_);
            queue_.push_back(std::move(item));
            flush_prepare_since_ns_.store(0, std::memory_order_release);
            } catch (const std::exception& e) {
                // An exception outside prepare() (allocation failure, ...) must not terminate the process. The capture is lost, so the
                // source stops as image_for() does on its own errors (the presenter shows the Voodoo-level picture); the slot is
                // returned exactly as take() would return it, and the worker ends.
                std::fprintf(stderr, "scene source preparation stopped (%s); showing the Voodoo-level picture\n", e.what());
                { std::lock_guard lock(queue_mutex_); ram_free_.push_back(slot); }
                flush_prepare_since_ns_.store(0, std::memory_order_release);
                worker_failed_.store(true, std::memory_order_release);
                return;
            }
        }
    }
    // What SceneDriver::submit would draw of a capture (the same culls, here, so that the prepared set is the drawn set).
    void cull_for_prepare(Item& item_ref, const GuestRam& gr) {
        Item* item = &item_ref;
        // Keep offscreen roofs and reflection candidates before either cull compacts the tree.
        const float rig_need = std::max(1.0f, gdl::scene_render::camrig::g_cull_need.load(std::memory_order_relaxed));
        const unsigned selected=fp::requested.load()&15u;
        const int player=selected ? __builtin_ctz(selected) : 0;
        const bool first=selected && !(selected&(selected-1)) && !gdl::scene_render::split::active(item->frame) &&
            !fp::split_required.load() && item->frame.heroes_valid && item->frame.heroes[player].present &&
            gdl::scene_render::camera_in_gameplay(item->frame);
        const bool view_cull = first || wide_.load() || draw_distance_.load() > 0 || rig_need > 1.0f ||
                               gdl::scene_render::split::active(item->frame);
        const float rr = rt_world_radius_.load(std::memory_order_relaxed);
        if (retain_hidden_world_.load()) item->frame.retain_water_world(!view_cull && rr <= 0.0f);
        // ray-traced world geometry: the culled objects near the camera, before the wide cull drops them
        if (rr > 0.0f)
            gdl::scene_render::collect_rt_world(&gr, item->frame, rr, rt_world_max_.load(std::memory_order_relaxed),
                                                !view_cull,
                                                current_aspect_.load());
        // the cull that SceneDriver::submit would do, here, so that the prepared set is the drawn set
        // [player camera] a pulled-back or panned view shows more than the game's: the cull widens with it
        if(first){
            const auto eye=gdl::scene_render::FirstPersonCamera::capture_view(item->frame,player,item->frame.view.cam_matrix);
            const float asp = view_aspect();
            const float fp_aspect = asp > 0.0f ? asp : (wide_.load(std::memory_order_relaxed) ? current_aspect_.load(std::memory_order_relaxed) : 4.0f / 3.0f);
            gdl::scene_render::select_draw_distance(gr,item->frame,fp_aspect,3.1f,true,
                                                    draw_distance_.load(),&eye,
                                                    gdl::fp::fov.load(std::memory_order_relaxed));
        } else if (gdl::scene_render::split::active(item->frame))   // the game's split header (runtime/splitscreen.h)
            gdl::scene_render::select_wide(gr, item->frame, current_aspect_.load(), nullptr,
                                           cull_margin_.load(std::memory_order_relaxed) * rig_need, current_fill_band_.load());
        else if (const int dd = draw_distance_.load(std::memory_order_relaxed); dd > 0) {
            const bool wide = wide_.load(std::memory_order_relaxed);
            gdl::scene_render::select_draw_distance(gr, item->frame, wide ? current_aspect_.load() : 4.0f / 3.0f,
                                                    (wide ? cull_margin_.load(std::memory_order_relaxed) : 1.0f) * rig_need,
                                                    wide && current_fill_band_.load(), dd);
        } else if (wide_.load(std::memory_order_relaxed))
            gdl::scene_render::select_wide(gr, item->frame, current_aspect_.load(), nullptr,
                                           cull_margin_.load(std::memory_order_relaxed) * rig_need,
                                           current_fill_band_.load());
        else if (rig_need > 1.0f)
            gdl::scene_render::select_wide(gr, item->frame, 4.0f / 3.0f, nullptr, rig_need, false);
    }
    // Everything this thread remembers having sent to the renderer is forgotten: the next prepare sends it all again (from
    // the content caches). variant: the texture variant of the renderer that will adopt it (another one clears the cache).
    void reset_prepared(uint32_t variant) {
        if (variant != w_content_variant_) { content_clear(); w_content_variant_ = variant; }
        w_epoch_.fetch_add(1, std::memory_order_relaxed);   // what the content cache held for the previous screen may now be evicted
        w_meshes_.clear(); w_textures_.clear(); w_lightmaps_.clear(); w_tex_pending_.clear(); w_lm_pending_.clear(); if (w_tsrc_) { w_tsrc_->reset(); w_prewarm_tsrc_->reset(); }
        prewarm_ = Prewarm{}; prewarm_.active = prewarm_enabled_ && prepare_; w_started_ = true;
    }
    // A renderer rebuilt for changed options (the game paused in the menu: no capture comes): the newest capture this thread
    // has (its RAM is still ours, see work()) is prepared again from the content caches into an adopt-only item. The presenter
    // installs the new renderer when it takes the item (finish_readopt), so the new renderer's first frame has everything
    // adopted. Before (2026-12-17, s_transitions-3) it drew the held frame with nothing adopted, and every texture and mesh
    // was read, decoded and built one at a time on the presenter thread (seconds of frozen menu with HD textures).
    void readopt_from_snapshot(const SceneLive::Published* snap, uint64_t id) {
        auto item = std::make_unique<Item>();
        item->readopt = id;
        try {
            item->texture_revision = gdl::textures::world_revision.load();
            if (w_texture_revision_ != item->texture_revision) { w_texture_revision_ = item->texture_revision; content_clear(); }
            reset_prepared(readopt_variant_.load());
            if (snap && prepare_ && snap->ram.size() >= gdl::scene::kGuestRamSize) {
                const GuestRam gr(snap->ram.data());
                item->frame = snap->frame;
                cull_for_prepare(*item, gr);
                try { prepare(*item, gr); } catch (const std::exception&) {}
                content_enforce();
                item->frame = gdl::scene::SceneFrame{};     // adopt-only: the presenter draws its own last capture
            }
        } catch (const std::exception&) {}
        std::lock_guard lock(queue_mutex_);
        queue_.push_back(std::move(item));
    }
    std::atomic<bool> worker_failed_{false};
    // optional = pre-warming: a texture that cannot be read now is left for the capture that needs it
    void need_texture(Item& item, const GuestRam& ram, uint32_t tid, bool optional = false) {
        tid = w_tsrc_->frame_id(ram, tid);
        if (tid == kNoTexture || !w_textures_.insert(tid).second) return;
        PreparedTex out; out.tid = tid;
        gdl::scene::TextureDesc d; gdl::scene::TextureKey key;
        if (w_tsrc_->describe(ram, tid, d) && w_tsrc_->resolve(ram, tid, key)) {
            out.texture_mode = d.texture_mode;
            if ((d.flags & 0x20) && d.uv_slot < 20) out.uv_slot = static_cast<int16_t>(d.uv_slot);
            out.aspect = static_cast<uint8_t>((d.tlod >> 20) & 7);
            const auto it = w_content_.find(key);
            if (it != w_content_.end()) {
                ++content_hits_;
                out.tex = content_touch(it->second);
                item.textures.push_back(std::move(out));
                return;
            }
            if (!optional) {
                w_tex_pending_.push_back(PendingTex{std::move(out), std::move(key)});
                return;
            }
            out.tex = content(key);
            if (!out.tex && !have_renderer()) { w_textures_.erase(tid); return; }     // not created yet: the renderer builds it itself
        } else if (optional) { w_textures_.erase(tid); return; }
        item.textures.push_back(std::move(out));
    }
    // World textures missed in w_content_ during prepare(): deduplicated by content key and built across
    // lm_threads_ threads (HD texture PNG/WebP decode, mip chain, material pack, placed D3D12 upload), just as
    // build_lightmaps() does, so level / hub transitions (e.g. character select -> journey hub) do not stall on
    // one core for ~1.5 s.
    void build_textures(Item& item) {
        if (w_tex_pending_.empty()) return;
        std::vector<PendingTex> list; list.swap(w_tex_pending_);
        std::vector<gdl::scene::TextureKey> unique_keys;
        std::vector<size_t> key_idx(list.size());
        std::unordered_map<gdl::scene::TextureKey, size_t, KeyHash> seen;
        seen.reserve(list.size());
        for (size_t i = 0; i < list.size(); ++i) {
            auto [it, inserted] = seen.emplace(list[i].key, unique_keys.size());
            if (inserted) { unique_keys.push_back(list[i].key); tb_withdraw(list[i].key); }
            key_idx[i] = it->second;
        }
        std::vector<std::shared_ptr<gdl::scene_render::PreparedTexture>> built(unique_keys.size());
        std::atomic<int64_t> read_ns{0}, create_ns{0};
        std::atomic<uint64_t> built_count{0};
        {
            std::shared_ptr<gdl::scene_render::SceneRenderer> renderer = worker_renderer();
            if (!renderer) { for (const auto& p : list) w_textures_.erase(p.out.tid); return; }
            std::atomic<size_t> next{0};
            auto run = [&] {
                for (size_t i; (i = next.fetch_add(1)) < unique_keys.size();) {
                    try {
                        gdl::scene::Image img;
                        const auto r0 = Clock::now();
                        const bool read_ok = w_tsrc_->read(unique_keys[i], img);
                        const auto r1 = Clock::now();
                        read_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(r1 - r0).count(), std::memory_order_relaxed);
                        if (!read_ok) continue;
                        built[i] = renderer->prepare_texture(img.rgba.data(), img.width, img.height, 0, true, unique_keys[i].character_model);
                        create_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - r1).count(), std::memory_order_relaxed);
                        built_count.fetch_add(1, std::memory_order_relaxed);
                    } catch (const std::exception&) {}
                }
            };
            const unsigned threads = unique_keys.size() >= 4 ? std::min<unsigned>(lm_threads_, static_cast<unsigned>(unique_keys.size())) : 1u;
            // run() throws std::exception only while it creates helper threads, before any of them has the task (the
            // task itself catches them): the batch is then done on this thread instead of being lost with its ids marked
            try { load_workers_.run(threads, run, init_load_worker); } catch (const std::exception&) { run(); }
        }
        w_read_ms_ += double(read_ns.load(std::memory_order_relaxed)) * 1e-6;
        w_create_ms_ += double(create_ns.load(std::memory_order_relaxed)) * 1e-6;
        const uint64_t n = built_count.load(std::memory_order_relaxed);
        w_built_ += n;
        content_built_ += n;
        for (size_t i = 0; i < unique_keys.size(); ++i)
            if (built[i]) content_insert(w_content_, std::move(unique_keys[i]), built[i]);
        for (size_t i = 0; i < list.size(); ++i) {
            list[i].out.tex = built[key_idx[i]];
            item.textures.push_back(std::move(list[i].out));
        }
    }
    bool have_renderer() { return worker_renderer() != nullptr; }
    // The renderer the preparation side makes textures with: the one drawing, or the one waiting to be installed once the
    // preparation thread has started preparing for it (readopt_renderer_; dropped when installed or abandoned).
    std::shared_ptr<gdl::scene_render::SceneRenderer> worker_renderer() {
        std::lock_guard lock(renderer_mutex_);
        if (readopt_renderer_ && (readopt_renderer_ == renderer_ || readopt_renderer_ != pending_renderer_)) readopt_renderer_.reset();
        return readopt_renderer_ ? readopt_renderer_ : renderer_;
    }
    // The GPU texture with these texels: from the content cache, or read from the disk image, decoded and
    // created now. The cache is keyed by where the texels are, not by texture id, so it stays valid when the
    // game rewrites a texture record (docs/scene_render.md 14.1: a texture is resolved from the RAM of the
    // capture that first uses it) and across level changes. Null when the texels cannot be read.
    std::shared_ptr<gdl::scene_render::PreparedTexture> content(const gdl::scene::TextureKey& key, bool* built = nullptr) {
        const auto it = w_content_.find(key);
        if (it != w_content_.end()) { ++content_hits_; return content_touch(it->second); }
        gdl::scene::Image img;
        const auto r0 = Clock::now();
        const bool read_ok = w_tsrc_->read(key, img);
        const auto r1 = Clock::now();
        w_read_ms_ += std::chrono::duration<double, std::milli>(r1 - r0).count();
        if (!read_ok) return nullptr;
        std::shared_ptr<gdl::scene_render::PreparedTexture> tex;
        {
            const std::shared_ptr<gdl::scene_render::SceneRenderer> renderer = worker_renderer();
            if (!renderer) return nullptr;
            tex = renderer->prepare_texture(img.rgba.data(), img.width, img.height, 0, true, key.character_model);
        }
        w_create_ms_ += std::chrono::duration<double, std::milli>(Clock::now() - r1).count();
        ++w_built_;
        content_insert(w_content_, key, tex);       // the budget is applied by content_enforce(); textures in use stay alive in the renderer
        ++content_built_;
        if (built) *built = true;
        return tex;
    }
    // Light maps (round 6): a level's first capture can refer to 200-2,600 of them, and building each (texels from
    // the disk image, mip chain, two committed resources) cost about 0.7 ms on the preparation thread: 0.16-1.8 s
    // before that capture could be shown, with source A on screen meanwhile (docs/gpu_live.md "Round 6"). They are
    // now cached by content (where their texels are on disk and their mode word), so a light map made once is
    // reused after any later flush, and the ones a capture still needs are built on several threads at once.
    // A light map: the cached or newly built texture, null when its texels cannot be read.
    // pre: where the first call (build = false, a miss) leaves the work it did (file offset, model path, cache key), for the
    // second call that builds; a call with pre->valid set does not compute them again.
    struct LmCacheKey {
        char path[50] = {};
        uint32_t off = 0;
        uint32_t texture_mode = 0;
        uint32_t tlod = 0;
        uint16_t width = 0, height = 0;
        uint8_t format = 0;
        uint8_t path_len = 0;
        bool operator==(const LmCacheKey& o) const {
            return off == o.off && texture_mode == o.texture_mode && tlod == o.tlod &&
                   width == o.width && height == o.height && format == o.format &&
                   path_len == o.path_len && std::memcmp(path, o.path, path_len) == 0;
        }
    };
    struct LmCacheKeyHash {
        size_t operator()(const LmCacheKey& k) const {
            uint64_t h = 14695981039346656037ull;
            for (uint8_t i = 0; i < k.path_len; ++i) { h ^= static_cast<uint8_t>(k.path[i]); h *= 1099511628211ull; }
            h ^= uint64_t(k.off) * 0x9E3779B97F4A7C15ull;
            h ^= (uint64_t(k.texture_mode) << 32) | k.tlod;
            h *= 0x9E3779B97F4A7C15ull;
            h ^= (uint64_t(k.width) << 24) | (uint64_t(k.height) << 8) | k.format;
            return static_cast<size_t>(h ^ (h >> 33));
        }
    };
    static void fill_model_dir(const GuestRam& s, uint32_t model, char out[50], uint8_t& len) {
        const uint32_t a = 0x80244F40u + model * 0x30u;
        len = 0;
        if (!s.ok(a, 0x30u)) return;
        char raw[48];
        unsigned n = 0;
        for (; n < 48; ++n) {
            const char c = static_cast<char>(s.u8(a + n));
            if (!c) break;
            raw[n] = c;
        }
        unsigned b = 0, e = n;
        while (b < e && raw[b] == '/') ++b;
        while (e > b && raw[e - 1] == '/') --e;
        out[0] = '/';
        const unsigned copy = e - b;
        if (copy) std::memcpy(out + 1, raw + b, copy);
        len = static_cast<uint8_t>(1 + copy);
    }
    struct LmKey { bool valid = false; LmCacheKey key; };
    std::shared_ptr<gdl::scene_render::PreparedTexture> lightmap_texture(gdl::scene_render::SceneRenderer& renderer, const GuestRam& ram,
                                                                         const gdl::scene::LightMapDesc& lm, LmKey* pre = nullptr,
                                                                         bool build = true) {
        LmKey local;
        LmKey& k = pre ? *pre : local;
        if (!k.valid) {
            uint32_t off = 0;
            if (!w_tsrc_->lightmap_file_offset(ram, lm, off)) return nullptr;
            k.key = LmCacheKey{};
            fill_model_dir(ram, lm.model, k.key.path, k.key.path_len);
            k.key.off = off;
            k.key.texture_mode = lm.texture_mode;
            k.key.tlod = lm.tlod;
            k.key.width = static_cast<uint16_t>(lm.width);
            k.key.height = static_cast<uint16_t>(lm.height);
            k.key.format = static_cast<uint8_t>(lm.format);
            k.valid = true;
        }
        if (lm_cache_) {
            std::lock_guard lock(lm_cache_mutex_);
            const auto it = w_lm_content_.find(k.key);
            if (it != w_lm_content_.end()) { ++lm_hits_; return content_touch(it->second); }
        }
        if (!build) return nullptr;
        const std::string model_path(k.key.path, k.key.path_len);
        gdl::scene::Image img;
        const auto lm_t0 = Clock::now();
        if (!w_tsrc_->read_lightmap(model_path, lm, k.key.off, img)) return nullptr;
        const auto lm_t1 = Clock::now();
        auto tex = renderer.prepare_texture(img.rgba.data(), img.width, img.height, lm.texture_mode, false);     // original lightmaps
        lm_read_ns_ += std::chrono::duration_cast<std::chrono::nanoseconds>(lm_t1 - lm_t0).count();
        lm_prepare_ns_ += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - lm_t1).count();
        std::lock_guard lock(lm_cache_mutex_);
        ++lm_built_;
        if (!lm_cache_) return tex;
        content_insert(w_lm_content_, k.key, tex);
        return tex;
    }
    // Membership only. Keep the full model slot in the high word for forget_slots().
    // The pending list still determines build order.
    static uint64_t lightmap_id(const gdl::scene::LightMapDesc& lm) {
        return (uint64_t(lm.model) << 32) | lm.offset_word_address;
    }
    // optional = pre-warming. Captures collect their light maps (w_lm_pending_) and build_lightmaps() makes them.
    void need_lightmap(Item& item, const GuestRam& ram, const gdl::scene::LightMapDesc& lm, bool optional = false) {
        if (!w_lightmaps_.insert(lightmap_id(lm)).second) return;
        if (!optional) { w_lm_pending_.push_back(lm); return; }
        PreparedTex out; out.lightmap = true; out.model = lm.model; out.offset_word = lm.offset_word_address;
        const auto l0 = Clock::now();
        {
            const std::shared_ptr<gdl::scene_render::SceneRenderer> renderer = worker_renderer();
            if (!renderer) { w_lightmaps_.erase(lightmap_id(lm)); return; }
            // a throw must not leave the id marked: the capture that needs this light map would then never build it
            try { out.tex = lightmap_texture(*renderer, ram, lm); } catch (...) { w_lightmaps_.erase(lightmap_id(lm)); throw; }
        }
        w_lightmap_ms_ += std::chrono::duration<double, std::milli>(Clock::now() - l0).count(); ++w_lightmaps_built_;
        if (!out.tex) { w_lightmaps_.erase(lightmap_id(lm)); return; }
        item.textures.push_back(std::move(out));
    }
    void build_lightmaps(Item& item, const GuestRam& ram) {
        if (w_lm_pending_.empty()) return;
        const auto l0 = Clock::now();
        std::vector<gdl::scene::LightMapDesc> list; list.swap(w_lm_pending_);
        std::vector<std::shared_ptr<gdl::scene_render::PreparedTexture>> tex(list.size());
        const std::shared_ptr<gdl::scene_render::SceneRenderer> renderer = worker_renderer();
        if (!renderer) { for (const auto& lm : list) w_lightmaps_.erase(lightmap_id(lm)); return; }
        // Cached light maps first, on this thread: a level whose light maps were pre-warmed is nearly all hits, and 16 threads
        // contending for the cache mutex took 7 us per hit against about 2 us uncontended (and 15 threads were started for
        // nothing). Only the misses go to the pool.
        std::vector<size_t> miss; miss.reserve(list.size());
        std::vector<LmKey> keys(list.size());      // the misses keep what the first look computed
        for (size_t i = 0; i < list.size(); ++i) {
            try { tex[i] = lightmap_texture(*renderer, ram, list[i], &keys[i], false); } catch (const std::exception&) {}
            if (!tex[i]) miss.push_back(i);
        }
        std::atomic<size_t> next{0};
        auto run = [&] {
            for (size_t k; (k = next.fetch_add(1)) < miss.size();) {
                const size_t i = miss[k];
                try { tex[i] = lightmap_texture(*renderer, ram, list[i], &keys[i]); } catch (const std::exception&) {}
            }
        };
        const unsigned threads = miss.size() >= 16 && lm_cache_ ? lm_threads_ : 1;
        try { load_workers_.run(threads, run, init_load_worker); } catch (const std::exception&) { run(); }   // as in build_textures()
        for (size_t i = 0; i < list.size(); ++i) {
            PreparedTex out; out.lightmap = true; out.model = list[i].model; out.offset_word = list[i].offset_word_address; out.tex = std::move(tex[i]);
            item.textures.push_back(std::move(out));      // null: not available (the renderer does not try again)
        }
        w_lightmap_ms_ += std::chrono::duration<double, std::milli>(Clock::now() - l0).count(); w_lightmaps_built_ += list.size();
    }
    // Decodes the mesh of a LOD record unless it is known; returns its references (null: optional and not decodable).
    const MeshRefs* need_mesh(Item& item, const GuestRam& ram, uint32_t model, uint32_t lodrec, bool optional = false) {
        const uint32_t base = ram.ok(model_base_table + 4 * model) ? ram.u32(model_base_table + 4 * model) : 0;
        auto it = w_meshes_.find(lodrec);
        if (it != w_meshes_.end() && it->second.model == model && it->second.base == base) {
            if (prewarm_check_ && !optional && it->second.prewarmed && !it->second.checked) {
                // test mode: the mesh decoded ahead of time against the RAM of the capture that uses it
                it->second.checked = true;
                gdl::scene::Mesh now;
                const bool ok = gdl::scene::decode_lod(ram, model, lodrec, now);
                ++mesh_checks_;
                if (!ok || mesh_hash(now) != it->second.hash) ++mesh_mismatches_;
            }
            return &it->second;
        }
        MeshRefs refs; refs.model = model; refs.base = base; refs.prewarmed = optional;
        auto mesh = std::make_unique<gdl::scene::Mesh>();
        const auto m0 = Clock::now();
        const bool decoded = gdl::scene::decode_lod(ram, model, lodrec, *mesh);
        w_mesh_ms_ += std::chrono::duration<double, std::milli>(Clock::now() - m0).count(); ++w_meshes_built_;
        if (decoded) {
            if (prewarm_check_) refs.hash = mesh_hash(*mesh);
            // Most meshes use only a few textures. Check the output vector directly until it
            // grows large enough to justify a hash table. Light-map indices are already dense.
            constexpr size_t hash_threshold = 16;
            std::unordered_set<uint32_t> seen;
            std::vector<uint8_t> seen_lm(mesh->lightmaps.size());
            for (const gdl::scene::MeshTri& t : mesh->tris) {
                if (t.tex != kNoTexture) {
                    if (refs.tids.size() < hash_threshold) {
                        if (std::find(refs.tids.begin(), refs.tids.end(), t.tex) == refs.tids.end()) refs.tids.push_back(t.tex);
                        if (refs.tids.size() == hash_threshold) seen.insert(refs.tids.begin(), refs.tids.end());
                    } else if (seen.insert(t.tex).second) refs.tids.push_back(t.tex);
                }
                const size_t lm = static_cast<size_t>(t.lightmap);
                if (lm < seen_lm.size() && !seen_lm[lm]) {
                    seen_lm[lm] = 1;
                    refs.lightmaps.push_back(mesh->lightmaps[lm]);
                }
            }
        } else if (optional) return nullptr;
        else mesh.reset();
        item.meshes.emplace_back(lodrec, std::move(mesh));
        return &w_meshes_.insert_or_assign(lodrec, std::move(refs)).first->second;
    }
    // Pre-warming: after a level change the textures, meshes and light maps of every loaded model are
    // prepared in the gaps between captures (about 1.5 ms at a time), so that a room entered later needs
    // nothing built. Textures are only queued here: the builder threads make them (texture_builder(), below), because one
    // HD texture is a 12-37 ms piece of work that a capture arriving meanwhile had to wait for (2026-12-17, s_mem-3: 'SCENE
    // PREWARM slow step' 25-37 ms in play), and the texture stage, done one texture at a time before any mesh or light map,
    // never reached the light maps during a fast level load (s_transitions-1). Meshes and light maps (sub-millisecond each)
    // stay on this thread. Layout: model base +0x60 objects, +0x64 textures, object records of 0x8C bytes from
    // +0x68, LOD records of 0x20 bytes from +0xC of an object record. Returns false when there is nothing to do.
    // Time one step may take: 1.5 ms in the interactive screens (a capture waits for it), more where the picture is not
    // interactive: a level loading (0x400D), the map (0x400E), the intro (0x400B), character select (0x400A). The step is
    // bounded by wall time, but the work it does is not counted in frames: the thread runs it whenever no capture is waiting.
    double prewarm_budget_ms(bool pressure) const {
        switch (w_last_state_ & 0xFFFFu) {
            case 0x400Du: return pressure ? 4.0 : 12.0;
            case 0x400Bu: return pressure ? 1.5 : 5.0;
            case 0x400Au: case 0x400Eu: case 0x4012u: return pressure ? 1.0 : 2.0;
            default: return 1.5;
        }
    }
    // The key of a model slot's identity for Prewarm::done: 0 = unknown (never skipped).
    static uint64_t model_key(uint64_t name, uint32_t base) { return base ? (name * 0x9E3779B97F4A7C15ull ^ base) | 1u : 0u; }
    bool prewarm_step(const std::vector<uint8_t>& snapshot, double budget_ms) {
        if (live_.pending() || snapshot.size() < gdl::scene::kGuestRamSize || !w_tsrc_) return false;
        { std::lock_guard lock(queue_mutex_); if (queue_.size() > 48) return false; }
        tb_merge();
        const GuestRam ram(snapshot.data());
        const uint32_t models = std::min<uint32_t>(w_last_models_, 0x700);
        if (!w_prewarm_item_) w_prewarm_item_ = std::make_unique<Item>();
        Item& item = *w_prewarm_item_;
        const auto t0 = Clock::now();
        Prewarm& s = prewarm_;
        try {
            while (s.active && !live_.pending() && std::chrono::duration<double, std::milli>(Clock::now() - t0).count() < budget_ms) {
                // one texture or light map at a time: a mesh can refer to a hundred of them, and a capture
                // must never wait longer than one piece of work (a capture not taken within a logic frame is lost)
                if (!s.tids.empty()) { gdl::scene::TextureKey key; if (w_prewarm_tsrc_->resolve(ram, s.tids.back(), key)) prewarm_texture(key); s.tids.pop_back(); continue; }
                if (!s.lightmaps.empty()) {
                    if (w_textures_.size() + w_lightmaps_.size() < prewarm_limit) need_lightmap(item, ram, s.lightmaps.back(), true);
                    s.lightmaps.pop_back(); continue;
                }
                if (s.model >= models) { if (s.stage == 0) { s.stage = 1; s.model = s.index = s.lod = 0; continue; } s.active = false; break; }
                const uint32_t base = ram.ok(model_base_table + 4 * s.model) ? ram.u32(model_base_table + 4 * s.model) : 0;
                const int32_t count = ram.ok(base, 0x68) ? ram.i32(base + (s.stage == 0 ? 0x64 : 0x60)) : 0;
                if (s.index == 0 && s.lod == 0) {      // entering a model: one already done for this very model (a re-arm) is skipped
                    if (s.done[s.stage].size() < 0x700) s.done[s.stage].resize(0x700, 0);
                    { const ModelId id = model_id(ram, s.model); s.key = model_key(id.name, id.base); }
                    if (s.key && s.done[s.stage][s.model] == s.key) { ++s.model; continue; }
                }
                if (count <= 0 || count > 4096 || s.index >= static_cast<uint32_t>(count)) {
                    if (s.key) s.done[s.stage][s.model] = s.key;
                    ++s.model; s.index = s.lod = 0; continue;
                }
                if (s.stage == 0) {
                    // textures: only into the content cache (no id is bound here; that happens from the RAM of the capture that uses it)
                    gdl::scene::TextureKey key;
                    if (w_prewarm_tsrc_->resolve(ram, (s.model << 16) | s.index, key)) prewarm_texture(key);
                    ++s.index; ++prewarmed_; continue;
                }
                const uint32_t od = base + 0x68 + s.index * 0x8Cu;
                const int32_t lods = ram.ok(od, 0x8C) ? ram.i32(od + 8) : 0;
                if (lods <= 0 || lods > 4 || s.lod >= static_cast<uint32_t>(lods)) { ++s.index; s.lod = 0; continue; }
                if (const MeshRefs* refs = need_mesh(item, ram, s.model, od + 0xC + s.lod * 0x20u, true)) {
                    for (uint32_t tid : refs->tids) if (!w_textures_.count(tid)) s.tids.push_back(tid);   // normally all cached by stage 0
                    for (const gdl::scene::LightMapDesc& lm : refs->lightmaps) if (!w_lightmaps_.count(lightmap_id(lm))) s.lightmaps.push_back(lm);
                }
                ++s.lod; ++prewarmed_;
            }
        } catch (const std::exception&) { s.active = false; }
        if (!item.textures.empty() || !item.meshes.empty()) { std::lock_guard lock(queue_mutex_); queue_.push_back(std::move(w_prewarm_item_)); }
        return true;
    }
    void prepare(Item& item, const GuestRam& ram) {
        if (!w_tsrc_) return;
        tb_merge();       // textures the builder threads finished: hits below
        for (const gdl::scene::SceneObject& o : item.frame.objects) {
            if (!o.lodrec || !(o.vis & 0x10)) continue;
            const MeshRefs* refs = need_mesh(item, ram, o.obj_id >> 16, o.lodrec);
            for (uint32_t tid : refs->tids) need_texture(item, ram, tid);
            if (o.tex_override) need_texture(item, ram, o.tex_override);
            for (const gdl::scene::LightMapDesc& lm : refs->lightmaps) need_lightmap(item, ram, lm);
        }
        if (item.frame.rt_world)
            for (const gdl::scene::SceneObject& o : *item.frame.rt_world) {
                if (!o.lodrec) continue;
                const MeshRefs* refs = need_mesh(item, ram, o.obj_id >> 16, o.lodrec);
                for (uint32_t tid : refs->tids) need_texture(item, ram, tid);
                if (o.tex_override) need_texture(item, ram, o.tex_override);
                for (const gdl::scene::LightMapDesc& lm : refs->lightmaps) need_lightmap(item, ram, lm);
            }
        build_lightmaps(item, ram);
        for (const auto& sprite : item.frame.sprites) need_texture(item, ram, sprite.blit.tex);
        for (const gdl::scene::Poly& p : item.frame.polys) need_texture(item, ram, p.tex);
        // UI has its own original-only renderer cache; never adopt an enhanced world texture into it.
        const uint32_t models = item.frame.state.model_count;
        gdl::scene::ParticleTextureLookup particle_textures;
        for (const gdl::scene::ParticleSystem& ps : item.frame.psys) {
            const auto tid = particle_textures.find(ram, ps.texture_record, models);
            if (tid != gdl::scene::kNoTexture) need_texture(item, ram, tid);
        }
        build_textures(item);
    }

    // ------------------------------------------------------------ presenter thread
    void adopt(Item& item) {
        for (PreparedTex& t : item.textures) {
            if (t.lightmap) renderer_->adopt_lightmap(t.model, t.offset_word, std::move(t.tex));
            else renderer_->adopt_texture(t.tid, std::move(t.tex), t.texture_mode, t.uv_slot, t.aspect);
            ++row_.adopted;
        }
        for (auto& m : item.meshes) { renderer_->adopt_mesh(m.first, std::move(m.second)); ++row_.adopted; }
        item.textures.clear(); item.meshes.clear();
    }
    void take(std::unique_ptr<Item> item) {
        if (item->ram < 0) { if (renderer_) adopt(*item); return; }     // pre-warmed pieces, no capture
        if (item->dropped_before) captures_dropped_ += item->dropped_before;
        // Field clock: guest fields against host seconds, rate and offset fitted to the captures (FieldClock, scene_source.h).
        // GDL_SCENE_RATE_CLOCK=0: the earlier clock (fixed real-time rate, offset averaged; A/B only).
        if (item->vbl_count != last_clock_vbl_ || !clock_.valid()) {
            if (clock_.valid() && item->vbl_count > last_clock_vbl_) capture_interval_ = std::clamp(double(item->vbl_count - last_clock_vbl_), 1.0, 6.0);
            clock_.add(double(item->capture_time_ns) * 1e-9, double(item->vbl_count));
            last_clock_vbl_ = item->vbl_count;
            const double sample = double(item->vbl_count) - double(item->capture_time_ns) * 1e-9 * field_hz;
            if (!have_ema_clock_ || std::fabs(sample - ema_offset_) > 30.0) { ema_offset_ = sample; have_ema_clock_ = true; }
            else ema_offset_ += 0.05 * (sample - ema_offset_);
        }
        const uint8_t* ram = ram_pool_[static_cast<size_t>(item->ram)].size() >= gdl::scene::kGuestRamSize ? ram_pool_[static_cast<size_t>(item->ram)].data() : nullptr;
        if (renderer_ && ram) {
            if (item->camera_round != camera_round_) {
                driver_->start_round();
                camera_round_ = item->camera_round;
            }
            if (item->flush) { renderer_->flush_caches(); textures_->reset(); driver_->reset(); ++flushes_; row_.flush = 1; flushed_since_shown_ = true; }
            if (!item->flush && !item->forget_models.empty()) { for (uint32_t m : item->forget_models) renderer_->forget_model(m); textures_->reset(); }
            if(item->texture_revision==gdl::textures::world_revision.load())adopt(*item);
            renderer_->refresh_texture_state(GuestRam(ram));
            {   // Code characters' select art: kept by capture; installed per displayed frame (aliases_for_display).
                AliasSlot& slot = submitted_aliases_[item->sequence % kAliasSlots];
                slot.sequence = item->sequence; slot.aliases = item->hud_aliases;
            }
            const GuestRam gr(ram);
            driver_->submit(item->frame, item->sequence, item->vbl_count, item->gaps_before, &gr, item->prev_present_vbl);
            pending_submit_ = false;      // the newest capture is in the (new) driver: no re-submit of the one before
        }
        a_published_at_capture_ = item->a_published;
        system_swaps_at_capture_ = item->system_swaps;
        swaps_at_capture_ = item->swaps_at_capture;
        ++captures_;
        prep_sum_ += item->prep_ms; if (item->prep_ms > prep_max_) prep_max_ = item->prep_ms;
        row_.new_capture = 1; row_.vbl = item->vbl_count; row_.capture_cost_ms = item->capture_cost_ns * 1e-6; row_.prep_ms = std::max(row_.prep_ms, item->prep_ms);
        row_.capture_age_ms = (double(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count()) - double(item->capture_time_ns)) * 1e-6;
        age_sum_ += row_.capture_age_ms; if (row_.capture_age_ms > age_max_) age_max_ = row_.capture_age_ms;
        // Latency budget (2026-11-18, perf_pacing round 2): a capture is usable only after preparation, a few
        // milliseconds after its capture time, but the display clock is built from capture times. Without a
        // margin the interpolator reaches the newest capture before the next one is ready and holds it for those
        // milliseconds (measured: about 500 holds in 35 s of combat). The margin follows the recent peak of that
        // delay (slow decay, captures delayed by loads or cache flushes over 40 ms ignored), at most 12 ms.
        // Lateness of this capture's availability against the display clock: preparation time plus the capture's
        // own arrival jitter (the clock is a smoothed fit of capture times).
        const double ready_s = double(item->capture_time_ns) * 1e-9 + item->ready_lag_ms * 1e-3;
        const double late_ms = (ready_s - (rate_clock_ ? clock_.time_of(double(item->vbl_count)) : (double(item->vbl_count) - ema_offset_) / field_hz)) * 1e3;
        if (late_ms > 0 && late_ms < 40.0)
            budget_target_ms_ = std::max(late_ms + 0.5, budget_target_ms_ * 0.995);
        else budget_target_ms_ *= 0.995;
        budget_target_ms_ = std::min(budget_target_ms_, 12.0);
        // The applied margin moves towards the target by at most 0.05 ms per capture (1.5 ms per second, a 0.15%
        // rate change of the display clock): a sudden step back of the clock would hold the picture.
        budget_ms_ += std::clamp(budget_target_ms_ - budget_ms_, -0.05, 0.05);
        if (last_item_) {   // nothing reads the replaced item's frame any more (the driver holds its own copy)
            std::lock_guard lock(queue_mutex_); ram_free_.push_back(last_item_->ram);
            if (spare_frames_.size() < 3) spare_frames_.push_back(std::move(last_item_->frame));
        }
        last_item_ = std::move(item);
        ram_ = ram;
        g_take_state.store(last_item_->frame.state.game_state, std::memory_order_relaxed);
        g_take_vbl.store(last_item_->vbl_count, std::memory_order_relaxed);
        g_take_count.fetch_add(1, std::memory_order_release);
        gdl::gpu::picture::note_take(last_item_->frame.state.game_state, last_item_->vbl_count);   // front_end.cpp Start Game lift
    }
    uint64_t texture_revision_=0;
    bool frame(const gdl::gpu::FrameTime& time, ID3D12GraphicsCommandList* cmd, GpuImage& image) {
        const auto tr=gdl::textures::world_revision.load();if(texture_revision_!=tr){texture_revision_=tr;want_recreate();}
        if (!configured_) configure();
        if (rt_pending_.exchange(false)) want_recreate();   // new renderer with the new options (built in the background)
        // GDL_SCENE_TEST_REBUILD_EVERY=S (diagnostic, headless replays): an option-change rebuild every S host seconds once a
        // renderer is drawing, to measure what a rebuild costs the presenter (install frame, presenter-thread builds).
        if (test_rebuild_every_s_ > 0 && renderer_ && !build_ && last_item_) {
            const double now_s = std::chrono::duration<double>(Clock::now() - created_).count();
            if (test_rebuild_next_s_ <= 0) test_rebuild_next_s_ = now_s + test_rebuild_every_s_;
            else if (now_s >= test_rebuild_next_s_) { test_rebuild_next_s_ = now_s + test_rebuild_every_s_; want_recreate(); }
        }
        if (scene_pending_.exchange(false)) {
            std::string r[6];
            { std::lock_guard lock(scene_mutex_); for (int k = 0; k < 6; ++k) r[k] = scene_request_[k]; }
            bool recreate = false, retime = false;
            if (!r[0].empty() && r[0] != internal_resolution_) { internal_resolution_ = r[0]; recreate = true; }
            if (!r[1].empty()) {
                const float next = scene_aspect(r[1]);
                if (next != aspect_) { aspect_ = next; recreate = true; }
            }
            if (!r[2].empty()) {
                const unsigned next = static_cast<unsigned>(std::strtoul(r[2].c_str(), nullptr, 10));
                if (next && next != msaa_) { msaa_ = next; recreate = true; }
            }
            if (!r[3].empty()) {
                const bool next = r[3] != "0" && r[3] != "off" && r[3] != "false";
                if (next != interpolate_) { interpolate_ = next; retime = true; }
            }
            if (!r[4].empty()) {
                const float next = std::strtof(r[4].c_str(), nullptr);
                if (next != latency_fields_) { latency_fields_ = next; retime = true; }
            }
            if (!r[5].empty()) cull_margin_ = std::strtof(r[5].c_str(), nullptr);
            wide_ = aspect_ == 0.0f || aspect_ > 4.0f / 3.0f + 0.01f || split_culled_;
            update_rt_world();
            // Only the timing of the pictures changes: the running driver takes it over, the renderer (and its ray-tracing,
            // temporal and cloth history) stays. A renderer still being built reads the members when it is installed.
            if (retime && driver_) {
                driver_->set_timing(interpolate_, latency_fields_);
                servo_ = {};
                reused_frame_.reset();
            }
            if (recreate) want_recreate();   // a new size is caught by the size test below (rebuilt at once)
        }
        if (hud_pending_.exchange(false)) {
            std::string r[3];
            { std::lock_guard lock(hud_mutex_); for (int k = 0; k < 3; ++k) r[k] = hud_request_[k]; }
            const HudStyle before = hud_style_;
            set_hud(r[0], r[1], r[2]);
            if (hud_style_ != before) {
                width_ = 0;      // new targets (layer size) at the next create()
                if (!renderer_ && build_) want_recreate();
            }
        }
        const double seconds = std::chrono::duration<double>(Clock::now() - created_).count();
        const bool in_window = seconds >= stats_from_ && seconds < stats_to_;
        gdl::gpu::SourceExchange& a = gdl::gpu::source_exchange();
        // Size: the aspect rectangle of the back buffer. The renderer exists before the first capture, so
        // that the preparation thread can create textures from the start.
        const float window_aspect = std::max(4.0f / 3.0f, float(image.target_width) / float(std::max<uint32_t>(image.target_height, 1)));
        float aspect = aspect_ > 0 ? aspect_ : window_aspect;
        // A wide shape narrower than the window would pillarbox the 3D picture with black bars where the extra width must
        // show scenery (HUD centring rule, docs/pc_graphics_options.md): the chosen shape is then the narrowest view and the
        // picture takes the window's shape. A window narrower than the shape still letterboxes. GDL_SCENE_PILLARBOX=1: the
        // exact shape with bars, as before.
        if (aspect_ > 4.0f / 3.0f + 0.01f && window_aspect > aspect_ * 1.004f && pillarbox_off()) aspect = window_aspect;
        // Split screen (runtime/splitscreen.h): the panes always fill the whole window, whatever the aspect setting
        // (a 4:3 or 21:9 choice would leave bars around every pane). The view widens (hor+) as a wide aspect does.
        const bool split_on = __atomic_load_n(&gdl_splitscreen, __ATOMIC_ACQUIRE) != 0 &&   // written by the game thread
                              gdl::scene_render::split::g_split_wanted.load(std::memory_order_acquire);   // an off is standard at once
        if (split_on) aspect = window_aspect;
        uint32_t h = image.target_height, w = static_cast<uint32_t>(std::lround(h * double(aspect)));
        if (w > image.target_width) { w = image.target_width; h = static_cast<uint32_t>(std::lround(w / double(aspect))); }
        if (!w || !h) return false;
        if (!disk_) {
            // The window can exist before main.cpp has parsed --disk: wait for the path (a few seconds at
            // most, then the default in the working directory) before the disk image is opened.
            const char* env = scene_getenv("GDL_SCENE_DISK");
            bool known = env && *env;
            if (!known) { std::lock_guard disk_lock(g_disk_mutex); known = !g_disk_path.empty(); }
            if (!known && seconds < 5.0) { row_.result = 1; count_fallback(in_window); return false; }
        }
        // Render size and jitter from the upscale stage (docs/upscalers.md 16.3).
        // With no temporal resize request, GDL_RENDER_SCALE selects the real native
        // scene target rather than changing only the Voodoo path.
        if (split_on != split_culled_) {
            split_culled_ = split_on;   // other players' panes need what the drawn view culled
            wide_ = aspect_ == 0.0f || aspect_ > 4.0f / 3.0f + 0.01f || split_on;   // the window's shape (above)
            update_include_culled();
        }
        gdl::gpu::RenderRequest req; req.width = w; req.height = h;
        if (image.upscale) req = image.upscale->render_request(w, h);
        if (!req.width || !req.height) { req.width = w; req.height = h; req.jitter = false; }
        if (!req.jitter && req.width == w && req.height == h) {
            const gdl::gpu::SceneRenderSize native =
                gdl::gpu::scene_render_size(internal_resolution_, w, h, aspect);
            req.width = native.width;
            req.height = native.height;
        }
        // The very first shader build can take minutes on a cold cache.
        // Keep presenting the boot overlay while the worker runs. A resize or
        // a superseded build must not signal readiness between attempts.
        // Keep the preparation workers stopped until the renderer is installed.
        if (!renderer_ && async_rebuild_) {
            if (build_) {
                if (!build_->done.load(std::memory_order_acquire)) return false;
                // A resize during compilation must never join a running worker
                // or install targets for an obsolete resolution.
                if (build_->plan.w != req.width || build_->plan.h != req.height ||
                    w != region_w_ || h != region_h_ || req.jitter != jitter_ ||
                    (req.jitter && req.jitter_phases != jitter_phases_))
                    abandon_build();
                else
                    poll_build(aspect);
            }
            region_w_ = w; region_h_ = h; jitter_ = req.jitter; jitter_phases_ = req.jitter ? req.jitter_phases : 0;
            if (!renderer_) {
                start_build(req.width, req.height, aspect);
                return false;
            }
        } else if (!renderer_ || req.width != width_ || req.height != height_ || req.jitter != jitter_ || w != region_w_ || h != region_h_ ||
            (req.jitter && req.jitter_phases != jitter_phases_)) {
            // A new picture size (window, render resolution, upscaler): the upscaler and presenter expect the new size from this
            // frame on, so the renderer is made here and now. A background build for the old size is dropped.
            abandon_build();
            region_w_ = w; region_h_ = h; jitter_ = req.jitter; jitter_phases_ = req.jitter ? req.jitter_phases : 0;
            recreate_wanted_ = false;
            create(req.width, req.height, aspect);
        } else {
            // Same size, other options (quality preset, ray tracing, materials, effects, MSAA ...): the new renderer (shader
            // variants, pipelines, ray-tracing state) is built on a background thread while the current one keeps drawing, then
            // swapped in at a frame boundary. Before, it was built here: the picture (and the paused menu) froze until every
            // pipeline existed, minutes when the preset needed shader variants that were not compiled yet.
            poll_build(aspect);
            if (recreate_wanted_ && !build_) {
                if (async_rebuild_) start_build(req.width, req.height, aspect);
                else { recreate_wanted_ = false; create(req.width, req.height, aspect); }
            }
        }
        if (!worker_.joinable()) worker_ = std::thread([this] { work(); });
        if (!retirer_.joinable()) retirer_ = std::thread([this] { retire(); });        // Captures the preparation thread has finished, in order.
        // Drain all live captures (and any prewarm items preceding them) immediately under a single lock,
        // capping trailing pure-prewarm items per frame so prewarm bursts never cause a single-frame upload spike.
        constexpr unsigned kMaxPrewarmPerFrame = 3;
        drain_scratch_.clear();
        {
            std::lock_guard lock(queue_mutex_);
            size_t last_live = 0;
            bool has_live = false;
            for (size_t i = 0; i < queue_.size(); ++i) {
                if (queue_[i]->ram >= 0) { last_live = i; has_live = true; }
            }
            unsigned prewarm_adopted = 0;
            size_t take_n = 0;
            for (size_t i = 0; i < queue_.size(); ++i) {
                const bool is_prewarm = queue_[i]->ram < 0;
                if (is_prewarm && prewarm_adopted >= kMaxPrewarmPerFrame && (!has_live || i > last_live)) break;
                if (is_prewarm) ++prewarm_adopted;
                ++take_n;
            }
            drain_scratch_.reserve(take_n);
            for (size_t i = 0; i < take_n; ++i) {
                drain_scratch_.push_back(std::move(queue_.front()));
                queue_.pop_front();
            }
            row_.queue = static_cast<uint32_t>(queue_.size());
        }
        for (auto& item : drain_scratch_) {
            bool installed_readopt = false;
            if (item->readopt && build_ && build_->readopt_id == item->readopt) {
                const auto* prev_renderer = renderer_.get();
                finish_readopt(true);
                installed_readopt = renderer_.get() != prev_renderer;
            }
            if (item->readopt && !installed_readopt) item->textures.clear();   // abandoned or failed rebuild: never adopt mismatched variants into the old renderer
            take(std::move(item));
        }
        drain_scratch_.clear();
        if (!last_item_ || !ram_ || before_reset()) { row_.result = 1; count_fallback(in_window); return false; }
        // A level / screen change whose capture is still being prepared (more than about a frame and a half): the old scene is
        // stale, the game already draws the new one, so the arcade scanout is shown until the capture is ready, then the scene
        // cuts in (as the arcade itself cuts). Short preparations (a few ms, most flushes) keep showing the old picture.
        // Only once the scanout has a newly swapped frame since the flush capture was picked up: until then it still shows the very frame the
        // old scene shows (measured at Start Game: one 4:3 pillarboxed, low-resolution copy of the attract castle between the
        // widescreen castle and the select screen, build/agent_transitions), so the old scene is held instead.
        // Not while a movie plays: a stage movie runs over the level load, whose models arrive one by one, each a flush whose
        // preparation competes with the load. The old scene is then the movie frame before, not a stale screen, and the scanout
        // is the low-resolution arcade movie frame at the arcade's brighter level: single bright, soft frames in the HD movie
        // (measured on a player's recording of the Sky stage movie: 20 of 110 frames, mean level x 1.5).
        if (const int64_t since = flush_prepare_since_ns_.load(std::memory_order_acquire);
            since && flush_fallback_ms_ > 0 && last_item_->frame.movie_frame < 0 && steady_ns() - since > int64_t(flush_fallback_ms_ * 1e6) &&
            gdl::gpu::picture::a_generation.load(std::memory_order_acquire) != flush_a_generation_.load(std::memory_order_relaxed)) {
            row_.result = 5;
            count_fallback(in_window);
            ++flush_fallbacks_;
            return false;
        }
        // Frames that did not pass the capture point: a system-text swap since the
        // last capture, or scanouts still arriving with no capture for 12 of them.
        // Hold (round 6): while the game swaps nothing after the newest capture taken here, the arcade
        // keeps scanning out that very frame (a level or screen load with no frame drawn: measured, no
        // 0x800FB548 swap at all during the 81 s load of the replay), so source B keeps showing it at
        // full resolution instead of handing over to the low-resolution copy of the same picture.
        // The swap that presents the newest capture itself is the first one after it; a second one
        // means the arcade shows something newer than this source has.
        if (live_.source_a_presents() != system_swaps_at_capture_) {
            row_.result = 2;
            count_fallback(in_window);
            return false;
        }
        if (a.published.load(std::memory_order_relaxed) - a_published_at_capture_ > 12) {
            const uint64_t swaps_now = live_.presents() + live_.source_a_presents();
            if (!hold_ || swaps_now - swaps_at_capture_ >= 2) {
                row_.result = 3;
                count_fallback(in_window);
                return false;
            }
            row_.hold = 1;
            if (in_window) ++held_;
        }
        // Switched on again (F10): the preparation thread first hands over the captures it had when nobody took them. They
        // count as new above (the scanouts are counted from their preparation), but the game has swapped many frames since.
        if (returning_.load(std::memory_order_relaxed) && live_.presents() + live_.source_a_presents() - swaps_at_capture_ >= 8) {
            row_.result = 3;
            count_fallback(in_window);
            return false;
        }
        const bool new_scene = pending_submit_;
        if (pending_submit_) {
            const GuestRam gr(ram_);
            driver_->submit(last_item_->frame, last_item_->sequence, last_item_->vbl_count, last_item_->gaps_before, &gr, last_item_->prev_present_vbl);
            pending_submit_ = false;
        }
        // Colour (round 7): the picture goes through the DAC table source A is scanned out with. The gamma the
        // capture reads from RAM ((*0x8021D404) + 0x70) is not what the DAC holds on most screens.
        bool dac_changed = false;
        {
            uint8_t dac[128] = {};
            const uint64_t version = dac_ ? gdl::gpu::dac_tables(dac) : 0;
            if (version != dac_version_) { renderer_->set_dac_tables(version ? dac : nullptr); dac_version_ = version; dac_changed = true; }
            if (log_gamma_) {
                const float* g = last_item_->frame.state.gamma;
                const uint32_t gs = last_item_->frame.state.game_state;
                if (gs != log_state_ || g[0] != log_gamma0_ || version != log_version_) {
                    std::fprintf(stderr, "SCENE GAMMA state %04X vbl %u RAM gamma %.4f %.4f %.4f DAC v%llu r16 %u g32 %u b16 %u r31 %u\n", gs, last_item_->vbl_count,
                                 g[0], g[1], g[2], (unsigned long long)version, dac[16], dac[32 + 32], dac[96 + 16], dac[31]);
                    log_state_ = gs; log_gamma0_ = g[0]; log_version_ = version;
                }
            }
        }
        // Extra latency: the servo (LatencyServo, scene_source.h) by default; GDL_SCENE_LATENCY_BUDGET_MS set selects the
        // earlier budget instead (a fixed value in ms, or negative: the measured lateness of the captures' preparation).
        const double budget_fields = budget_env_set_ ? (budget_override_ms_ >= 0 ? budget_override_ms_ : budget_ms_) * 1e-3 * clock_.rate()
                                                     : servo_.extra;
        const double display_fields = (rate_clock_ ? clock_.fields_at(time.display_time) : ema_offset_ + time.display_time * field_hz) - budget_fields;
        const uint64_t starved_before = driver_->stats().starved;
        gdl::scene_render::DisplayedFrame shown;
        {   // [title camera] setting and host state for this displayed frame
            int setting = g_title_camera_setting.load(std::memory_order_relaxed);
            if (setting < 0) { setting = title_camera_value(scene_getenv("GDL_SCENE_TITLE_CAMERA")); g_title_camera_setting.store(setting, std::memory_order_relaxed); }
            driver_->title_camera().set_enabled(setting != 0);
            driver_->title_camera().set_target(g_title_camera_shown.load(std::memory_order_relaxed));
        }
        gdl::scene_render::OutputTargets out;
        out.colour = rtv(0).ptr; out.motion = rtv(1).ptr; out.depth = dsv_->GetCPUDescriptorHandleForHeapStart().ptr;
        if (layer_) out.layer2d = rtv(2).ptr;
        if (mask_) out.particle_mask = rtv(3).ptr;
        row_.display = display_fields;
        if (inputs_in_read_) {
            // handed to a frame generator in shader-resource state last frame (GpuImage::inputs_readable)
            input_transition(cmd, kInputRead, false);
            inputs_in_read_ = false;
        }
        // Without interpolation, jitter, frame generation or RT accumulation, another
        // refresh of the same capture has exactly the same resolved scene and HUD.
        const bool reusable = !interpolate_ && !jitter_ && !image.inputs_readable &&
                              renderer_->rt_level() == 0 && renderer_->rt_gi_level() == 0 &&
                              !driver_->title_camera().moving() &&    // [title camera] the drift moves the same capture
                              !player_camera_busy();                  // [player camera] so do a settling spring and a held stick
        if (reusable && reused_frame_ && reused_frame_->sequence_b == last_item_->sequence &&
            !new_scene && !dac_changed && !flushed_since_shown_) {
            shown = *reused_frame_;
            shown.repeat = true;
            shown.reset_history = shown.cut = shown.gap = false;
            row_.reused = 1;
        } else {
            reused_frame_.reset();
            if (!driver_->present(display_fields, GuestRam(ram_), out, shown)) {
                row_.result = 4;
                count_fallback(in_window);
                return false;
            }
            if (reusable) reused_frame_ = shown;
            publish_camera_cull();   // [player camera]
            if (interpolate_ && !budget_env_set_ && servo_on_) {
                // the latency the driver keeps: GDL_SCENE_LATENCY, else one capture interval (the larger of the last two)
                const double latency = latency_fields_ > 0 ? double(latency_fields_) : capture_interval_;
                // held past the newest capture by less than two capture intervals: a capture was late. More is a pause, a
                // menu or a stall (no capture is coming), which extra latency would not help.
                const double overshoot = shown.latency_fields - latency;
                if (driver_->stats().starved != starved_before) {
                    if (overshoot < 2.0 * capture_interval_) servo_.starved(overshoot, capture_interval_, time.display_time);
                }
                else if (shown.kind == gdl::scene_render::DisplayedFrame::kInterpolated && shown.sequence_b == last_item_->sequence)
                    servo_.headroom((1.0 - double(shown.t)) * capture_interval_, capture_interval_, time.display_time);
            }
        }
        if (log_blits_) {
            const auto& rs = renderer_->stats();
            const uint32_t gs = last_item_->frame.state.game_state;
            if (gs != lb_state_ || rs.blits != lb_drawn_ || rs.blits_no_desc + rs.blits_no_tex != lb_skipped_) {
                std::fprintf(stderr, "SCENE BLITS state %04X vbl %u drawn %u not-describable %u not-available %u ids", gs, last_item_->vbl_count, rs.blits, rs.blits_no_desc, rs.blits_no_tex);
                for (unsigned k = 0; k < std::min(8u, rs.blits_no_desc + rs.blits_no_tex); ++k) std::fprintf(stderr, " %08X", rs.blit_skip_tex[k]);
                std::fprintf(stderr, "\n");
                lb_state_ = gs; lb_drawn_ = rs.blits; lb_skipped_ = rs.blits_no_desc + rs.blits_no_tex;
            }
        }
        if (!row_.reused) {
            // Options menu readout (scene_source_frame_stats): a mean over the last ~10 drawn frames.
            const double g = renderer_->stats().gpu_ms, e = g_recent_gpu_ms.load(std::memory_order_relaxed);
            if (g > 0) g_recent_gpu_ms.store(e <= 0 ? g : e + 0.1 * (g - e), std::memory_order_relaxed);
        }
        row_.kind = shown.kind; row_.repeat = shown.repeat; row_.cut = shown.cut; row_.gap = shown.gap; row_.t = shown.t;
        row_.content = shown.content_fields; row_.seq_b = shown.sequence_b;
        transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        sampled_ = true;
        image.color = colour_; image.width = image.texture_width = width_; image.height = image.texture_height = height_;
        const bool split_frame = split_count_ > 0 && (row_.reused ? split_last_ : driver_->panes_drawn() > 0);
        split_last_ = split_frame;
        if (split_frame || shared_hud_) {   // the split HUD is drawn over this picture (ui/split_hud.h)
            gdl::scene_render::split::g_picture_aspect.store(render_aspect_, std::memory_order_relaxed);
            gdl::scene_render::split::g_last_split_ms.store(gdl::scene_render::split::steady_ms(), std::memory_order_relaxed);
        }
        image.format = DXGI_FORMAT_R8G8B8A8_UNORM; image.aspect = render_aspect_;
        image.fresh = !shown.repeat; image.sequence = shown.sequence_b; image.source_time = shown.content_fields;
        image.game_state = shown.game_state;
        image.player_view = shown.player_view;
        // CameraTitleHold counts down to 1, including when a player skips it.
        // Do not expose the stationary wide split view above the map.
        picture::split_intro_held.store(split_count_ > 1 && shown.game_state == 0x400Fu && !shown.player_view &&
            gdl::scene_render::camera_flying_in(last_item_->frame) && GuestRam(ram_).i32(0x8021CED0u) > 1,
            std::memory_order_release);
        image.depth = depth_; image.motion = motion_; image.jitter[0] = shown.info.jitter_x; image.jitter[1] = shown.info.jitter_y;
        // temporal inputs for an upscale stage (docs/upscalers.md 16.3)
        // a split picture is valid too: every pane has its own motion vectors and depth in its rectangle, one jitter
        image.temporal_inputs_valid = true;
        image.reset_history = shown.reset_history || flushed_since_shown_ || split_layout_changed_;
        split_layout_changed_ = false;
        flushed_since_shown_ = false;
        image.particle_mask = mask_;
        image.depth_state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        image.motion_state = image.mask_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (image.inputs_readable) {
            // FSR frame generation reads depth and motion after the frame in a shader-resource state; they stay so
            // until the next image_for (docs/gpu_live.md "Round 5").
            input_transition(cmd, kInputRead, true);
            inputs_in_read_ = true;
            image.depth_state = image.motion_state = kInputRead;
        }
        {
            gdl::gpu::TemporalCamera& c = image.camera;
            c.valid = true;
            std::memcpy(c.view, shown.info.view, sizeof c.view); std::memcpy(c.prev_view, shown.info.prev_view, sizeof c.prev_view);
            std::memcpy(c.projection, shown.info.projection, sizeof c.projection); std::memcpy(c.prev_projection, shown.info.prev_projection, sizeof c.prev_projection);
            std::memcpy(c.camera_position, shown.info.camera_position, sizeof c.camera_position);
            c.near_plane = shown.info.near_z;
        }
        image.base_width = static_cast<uint32_t>(std::lround(384.0 * double(render_aspect_))); image.base_height = 384;
        if (layer_) {
            image.layer = layer_; image.layer_width = layer_width_; image.layer_height = layer_height_;
            // original: arcade pixels, sharp bilinear (whole-pixel blocks) or nearest; high resolution: one texel per pixel
            image.layer_filter = hud_style_ == HudStyle::original ? (hud_nearest_ ? 0 : 2) : 1;
            image.layer_integer = hud_style_ == HudStyle::original && hud_integer_;
            image.layer_aspect = layer_aspect_;
            // a 2D screen: nothing of the 3D world drawn, or the game's own 2D art covers the whole 4:3 frame (the world
            // behind it is then not part of the picture). The presenter keeps everything beside the 4:3 area black (or
            // the ambient light glow) instead of showing the wide picture there.
            const bool screen_2d = renderer_->stats().objects == 0 || renderer_->stats().full_frame_2d;
            image.layer_backdrop = layer_aspect_ > 0.0f && screen_2d && renderer_->stats().blits > 0 &&
                                   backdrop_on();
            image.layer_over_scene = renderer_->stats().objects > 0 && !(layer_aspect_ > 0.0f && image.layer_backdrop);
            std::copy_n(shown.info.logo_rect, 4, image.layer_logo_rect);
        }
        if (in_window) {
            ++frames_;
            if (!shown.repeat) ++distinct_;
            if (shown.kind == gdl::scene_render::DisplayedFrame::kInterpolated) ++interpolated_;
            if (shown.cut) ++cuts_;
            const double gpu = row_.reused ? 0 : renderer_->stats().gpu_ms, cpu = row_.reused ? 0 : renderer_->stats().cpu_ms;
            gpu_sum_ += gpu; cpu_sum_ += cpu;
            if (gpu > gpu_max_) gpu_max_ = gpu;
            if (cpu > cpu_max_) cpu_max_ = cpu;
            if (!row_.reused) built_on_presenter_ += renderer_->stats().built_textures + renderer_->stats().built_meshes;
            if (first_ < 0) first_ = seconds;
            last_ = seconds;
        }
        held_image_ = image;
        return true;
    }
    void count_fallback(bool in_window) { if (in_window) ++fallback_; }
    // The last picture again (or black before the first one) in place of source A: what frame() leaves in colour_ / layer_ is
    // the last presented picture (fallback paths draw nothing), so it is handed over exactly as the reuse path does.
    bool hold(ID3D12GraphicsCommandList* cmd, GpuImage& image) {
        if (!renderer_ || !colour_ || sampled_) return false;
        if (before_reset()) held_image_.reset();    // the board restarts: black, as before the first picture
        const uint32_t tw = image.target_width, th = image.target_height;
        gdl::gpu::UpscaleStage* const up = image.upscale;
        const bool readable = image.inputs_readable;
        if (held_image_) {
            image = *held_image_;
        } else {
            // nothing shown yet: black picture, empty HUD layer
            const float black[4] = {0, 0, 0, 1}, clear[4] = {0, 0, 0, 0};
            cmd->ClearRenderTargetView(rtv(0), black, 0, nullptr);
            if (layer_) cmd->ClearRenderTargetView(rtv(2), clear, 0, nullptr);
            image = GpuImage{};
            image.color = colour_; image.width = image.texture_width = width_; image.height = image.texture_height = height_;
            image.format = DXGI_FORMAT_R8G8B8A8_UNORM; image.aspect = render_aspect_;
            image.base_width = static_cast<uint32_t>(std::lround(384.0 * double(render_aspect_))); image.base_height = 384;
            if (layer_) { image.layer = layer_; image.layer_width = layer_width_; image.layer_height = layer_height_; image.layer_aspect = layer_aspect_; }
        }
        image.target_width = tw; image.target_height = th; image.upscale = up; image.inputs_readable = readable;
        image.fresh = false; image.reset_history = false; image.held = true;
        // Held frames reuse the previous picture; motion vectors and prev_view belong to the prior move and would
        // smear temporal upscalers / frame generators if fed as live motion.
        image.temporal_inputs_valid = false;
        if (held_image_ && readable && !inputs_in_read_ && depth_ && motion_) {
            input_transition(cmd, kInputRead, true);
            inputs_in_read_ = true;
        }
        image.depth_state = inputs_in_read_ ? kInputRead : D3D12_RESOURCE_STATE_DEPTH_WRITE;
        image.motion_state = inputs_in_read_ ? kInputRead : D3D12_RESOURCE_STATE_RENDER_TARGET;
        transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        sampled_ = true;
        row_.hold = 2;
        ++scanout_holds_;
        return true;
    }
    bool before_reset() const { return last_item_ && last_item_->sequence < g_first_capture.load(std::memory_order_acquire); }
    std::optional<GpuImage> held_image_;
    const double scanout_fallback_ = env_number("GDL_SCENE_SCANOUT_FALLBACK", 0);
    uint64_t scanout_holds_ = 0;
    static constexpr D3D12_RESOURCE_STATES kInputRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    bool inputs_in_read_ = false;
    // depth and motion between their render states and `read` (to_read: render -> read, else read -> render)
    void input_transition(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES read, bool to_read) {
        D3D12_RESOURCE_BARRIER b[2]{};
        ID3D12Resource* r[2] = {depth_, motion_};
        const D3D12_RESOURCE_STATES render[2] = {D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_RENDER_TARGET};
        UINT n = 0;
        for (int k = 0; k < 2; ++k) {
            if (!r[k]) continue;
            b[n].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[n].Transition.pResource = r[k];
            b[n].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b[n].Transition.StateBefore = to_read ? render[k] : read; b[n].Transition.StateAfter = to_read ? read : render[k];
            ++n;
        }
        if (n) cmd->ResourceBarrier(n, b);
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv(unsigned i) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * rtv_size_;
        return h;
    }
    void transition(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = colour_;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
        cmd->ResourceBarrier(1, &b);
        if (layer_) { b.Transition.pResource = layer_; cmd->ResourceBarrier(1, &b); }
    }
    void release_targets() {
        reused_frame_.reset();
        held_image_.reset();
        inputs_in_read_ = false;
        for (ID3D12Resource** r : {&colour_, &motion_, &depth_, &layer_, &mask_}) if (*r) { (*r)->Release(); *r = nullptr; }
        if (rtv_) { rtv_->Release(); rtv_ = nullptr; }
        if (dsv_) { dsv_->Release(); dsv_ = nullptr; }
        release_split();
    }
    // ---- [player camera] (scene_render/player_camera.h)
    // A stick is held or a spring is still settling: another refresh of the same capture is not the same picture.
    bool player_camera_busy() const {
        if(fp::requested.load()!=0 || fp::active.load()!=0)return true;
        if (driver_->player_camera().moving()) return true;
        if (!gdl::scene_render::camrig::g_stick_enabled.load(std::memory_order_relaxed)) return false;
        for (int k = 0; k < 4; ++k) {
            const float x = gdl::scene_render::camrig::g_stick_x[k].load(std::memory_order_relaxed), y = gdl::scene_render::camrig::g_stick_y[k].load(std::memory_order_relaxed);
            if (x * x + y * y > 0.03f) return true;
        }
        return false;
    }
    // What the rig's poses need of the port-side cull (camera_rig_signal.h g_cull_need): raised at once, lowered only after
    // it has been lower for a while, in steps, so that the captured set does not change with every small move.
    void publish_camera_cull() {
        float need = driver_->player_camera().cull_need();
        if(fp::requested.load()!=0)need=std::max(need,1.1f);
        need = need > 1.001f ? std::ceil(need * 10.0f) * 0.1f : 1.0f;
        const auto now = Clock::now();
        if (need >= camera_need_) { camera_need_ = need; camera_need_since_ = now; }
        else if (std::chrono::duration<double>(now - camera_need_since_).count() > 1.5) { camera_need_ = need; camera_need_since_ = now; }
        if (camera_need_ != gdl::scene_render::camrig::g_cull_need.load(std::memory_order_relaxed)) {
            gdl::scene_render::camrig::g_cull_need.store(camera_need_, std::memory_order_relaxed);
            update_include_culled();
        }
    }
    void update_include_culled() {
        live_.set_include_culled(wide_ || retain_hidden_world_.load() || rt_world_radius_.load() > 0.0f || draw_distance_.load() > 0 || split_culled_ ||
                                 gdl::scene_render::camrig::g_cull_need.load(std::memory_order_relaxed) > 1.0f);
    }
    float camera_need_ = 1.0f;
    Clock::time_point camera_need_since_{};
    // ---- split screen (scene_render/split_view.h; GDL_SPLITSCREEN=1, experimental)
    // Each pane is a render with that player's camera into its own rectangle of the same targets (split_view.h).
    // The arcade's bottom HUD band without the HUD the split HUD replaces (ui/split_hud.h). index >= 0: pane `index`
    // (its help scroll is moved into the player's pane); -1: a shared frame (the scroll stays).
    void filter_hud(int index, const gdl::scene::SceneFrame& shown, gdl::scene::SceneFrame& out) const {
        // The arcade's bottom HUD (player plates, numbers, prompts, pickup cards: rows 0x118..0x17F of 384) is replaced by
        // the split HUD (ui/split_hud.h); hint scrolls, the level title paper and the continue box stay.
        const auto keep = [](const gdl::scene::BlitRecord& b) {
            return b.address == 0x8019253Cu || b.address == 0x801524F8u || (b.address >= 0x80234D10u && b.address < 0x80234D10u + 0x400u);
        };
        // The help scroll (paper + its glyphs) was placed by the game above its player with the shared camera, so its
        // arcade position means nothing in a pane: it is taken out here and placed into its player's pane below.
        std::vector<gdl::scene::BlitRecord> help;
        const gdl::scene::BlitRecord* paper = nullptr;
        if (shown.help_active && shown.help_blit)
            for (const auto& b : shown.blits)
                if (b.cls == gdl::scene::kBlitHud && b.address == shown.help_blit && b.w > 0 && b.h > 0) { paper = &b; break; }
        // its glyphs: the help colour, within the paper's columns and near its rows (the level-up message's three lines
        // can stand out of the arcade paper; the renderer's HD paper grows to them)
        const auto help_glyph = [&](const gdl::scene::BlitRecord& b) {
            if (!paper || b.cls != gdl::scene::kBlitText || ((b.colour ^ shown.help_colour) & 0xFFFFFFu)) return false;
            const int32_t top = 383 - (paper->y < 0 ? -paper->y : paper->y), gtop = 383 - (b.y < 0 ? -b.y : b.y);
            return b.x >= paper->x - 4 && b.x + std::max(b.w, 0) <= paper->x + paper->w + 4 && gtop <= top + 24 && gtop >= top - paper->h - 24;
        };
        std::vector<uint16_t> dropped_text;
        size_t w = 0;
        for (size_t k = 0; k < out.blits.size(); ++k) {
            const gdl::scene::BlitRecord& b = out.blits[k];
            if (paper && (&shown.blits[k] == paper || help_glyph(b))) {
            if (index >= 0) { help.push_back(b); continue; }
            if (w != k) out.blits[w] = b;   // a shared frame: the scroll stays where the game put it
            ++w; continue;
        }
            const int32_t row = (b.y < 0 ? -b.y : b.y) & 0xFFF;
            const bool hud = (b.cls == gdl::scene::kBlitHud || b.cls == gdl::scene::kBlitText) && row >= 0x118 && row < 0x1A0 && !keep(b);
            if (hud) { if (b.cls == gdl::scene::kBlitText) dropped_text.push_back(b.owner); continue; }
            if (w != k) out.blits[w] = b;
            ++w;
        }
        out.blits.resize(w);
        if (!help.empty()) split_place_help(index, shown, help, out);
        if (!dropped_text.empty()) {
            std::vector<uint16_t> kept;
            for (const auto& b : out.blits) if (b.cls == gdl::scene::kBlitText) kept.push_back(b.owner);
            out.text_runs.erase(std::remove_if(out.text_runs.begin(), out.text_runs.end(), [&](const gdl::scene::TextRun& r) {
                return std::find(dropped_text.begin(), dropped_text.end(), r.owner) != dropped_text.end() &&
                       std::find(kept.begin(), kept.end(), r.owner) == kept.end();
            }), out.text_runs.end());
        }
    }
    static bool split_pane_frame(void* user, int index, const gdl::scene::SceneFrame& shown, gdl::scene::SceneFrame& out) {
        auto* self = static_cast<LiveSceneSource*>(user);
        if (index < 0) {   // a shared frame while split screen is on (boss fights, level intros): the split HUD stays
            // ... and the Minimal HUD (option minimal_hud) in the standard game: the same frame without the arcade plates
            // (online with one own seat the picture is a standard one: the HUD is the player's choice)
            self->shared_hud_ = ((shown.split_mode && !gdl::scene_render::split::own_view()) || gdl::scene_render::split::g_minimal_hud.load(std::memory_order_relaxed)) &&
                                (shown.state.game_state & 0xFFFFu) == 0x400Fu && self->split_count_ == 0;
            if (!self->shared_hud_) return false;
            out = shown;
            out.blit_place.clear();
            self->filter_hud(index, shown, out);
            // the scene fills the band the arcade HUD kept (its 3D window leaves it out), as in the panes
            out.view.clip_xmin = 0.0f; out.view.clip_xmax = 512.0f; out.view.clip_ymin = 0.0f; out.view.clip_ymax = 384.0f;
            return true;
        }
        if (index >= gdl::scene_render::kPanePrevious) {   // the previous displayed frame as pane (index - 16) saw it
            const int i = index - gdl::scene_render::kPanePrevious;
            if (i >= self->split_count_) return false;
            if (self->split_layout_changed_) return false;   // another arrangement: every history (RT, denoiser, upscaler) restarts
            const gdl::scene_render::split::Pane& pane = self->split_panes_[i];
            if (!(shown.split_mask >> pane.player & 1u) || shown.split_owner > 3 || !(shown.split_mask >> shown.split_owner & 1u)) return false;
            out = shown;
            self->pose_pane(out, shown, pane, true);
            return true;
        }
        if (index == 0) {
            self->split_count_ = 0; self->shared_hud_ = false;
            if (!gdl::scene_render::split::active(shown)) { self->renderer_->set_pane_window(nullptr); return false; }
            self->split_count_ = gdl::scene_render::split::layout(shown, self->width_, self->height_, self->renderer_->game_width(), self->split_panes_);
            // another arrangement (players, layout setting, size): the history of the picture before is of other panes
            uint64_t sig = uint64_t(self->split_count_);
            for (int k = 0; k < self->split_count_; ++k) {
                const gdl::scene_render::split::Pane& q = self->split_panes_[k];
                sig = sig * 1099511628211ull ^ (uint64_t(q.player) << 60 | uint64_t(q.x) << 45 | uint64_t(q.y) << 30 | uint64_t(q.w) << 15 | q.h);
            }
            if (sig != self->split_layout_sig_) { self->split_layout_sig_ = sig; self->split_layout_changed_ = true; }
        }
        if (index >= self->split_count_) { self->renderer_->set_pane_window(nullptr); return false; }
        {   // only this pane's window of the render is copied out: the rest is not drawn
            const gdl::scene_render::split::Pane& pane = self->split_panes_[index];
            const float W = float(self->width_), H = float(self->height_);
            const float win[4] = {pane.sx / W, pane.sy / H, (pane.sx + pane.w) / W, (pane.sy + pane.h) / H};
            self->renderer_->set_pane_window(win, index, pane.player);
        }
        out = shown;
        out.blit_place.clear();
        // online, one own player over the whole picture (split_view.h): the game's HUD stays unless they chose the
        // Minimal HUD; its 3D window keeps the arcade's (the HUD band) then, as in the standard picture
        const bool own_arcade_hud = self->split_count_ == 1 && gdl::scene_render::split::own_view() && !gdl::scene_render::split::g_minimal_hud.load(std::memory_order_relaxed);
        if (!own_arcade_hud) self->filter_hud(index, shown, out);
        self->pose_pane(out, shown, self->split_panes_[index]);
        if (own_arcade_hud) {
            out.view.clip_xmin = shown.view.clip_xmin; out.view.clip_xmax = shown.view.clip_xmax;
            out.view.clip_ymin = shown.view.clip_ymin; out.view.clip_ymax = shown.view.clip_ymax;
        }
        // First-person projection already removed the local torso from draw_order.
        if(out.first_person_slot<0)gdl::scene::rebuild_draw_order(out);
        return true;
    }
    // `out` (a copy of `shown`) seen by the pane's player: their camera, the pane's zoom and projection centre.
    // previous: `shown` is the previous displayed frame (motion vectors): the player's rig pose of that frame.
    void pose_pane(gdl::scene::SceneFrame& out, const gdl::scene::SceneFrame& shown, const gdl::scene_render::split::Pane& pane, bool previous = false) const {
        // weather, the shelter map and the reach of trap, transporter and death effects centre on this player
        if (uint32_t(pane.player) != shown.split_owner) gdl::scene_render::split::follow_target(shown, pane.player, out.camera.target);
        const auto& eye=driver_->first_person(pane.player,previous);
        if(eye.owner()==pane.player){
            eye.project_pane(GuestRam(ram_),out,pane,width_,height_,renderer_->game_width(),previous);
            return;
        }
        gdl::scene::Mat34 rel = gdl::scene_render::split::relative(shown, pane.player);
        float zoom = pane.zoom, shift = 0.0f;
        {   // [player camera] this player's own smoothing, zoom and pan on their own game camera
            gdl::scene_render::PlayerCameraRig& rig = driver_->player_camera();
            // half of what the pane shows of its render, as a tangent
            const float half = shown.view.xscale > 0.0f && width_ ? 0.5f * renderer_->game_width() * (float(pane.w) / float(width_)) / (shown.view.xscale * pane.zoom) : 0.0f;
            // Split cameras can be published while camera 2 still draws the
            // approach. Each pane lands at its own saved distance.
            const bool fly_in = gdl::scene_render::camera_flying_in(shown);
            const float follow_depth = shown.split_depth[pane.player];
            const gdl::scene_render::RigPose& rp = previous ? rig.previous(pane.player)
                : rig.pose(pane.player, shown.split_cam[pane.player],
                           fly_in ? gdl::scene_render::camera_focus_depth(shown) : follow_depth,
                           half, !fly_in, driver_->smoothing_allowed(), fly_in ? follow_depth : 0.f);
            if (!rp.identity) { rel = gdl::scene::mat_concat(rel, rp.cn); zoom *= rp.zoom; shift = rp.shift * 0.5f * renderer_->game_width() * float(pane.w) / float(std::max<uint32_t>(width_, 1)); }
        }
        gdl::scene_render::TitleCamera::transform(out, rel, zoom);
        out.view.xcenter += pane.cx - shift; out.view.ycenter += pane.cy;
        // The arcade's 3D window leaves out its HUD band (and the widescreen fill clears the band's 4:3 columns); a pane
        // can show any part of its render (side by side: the full height), and the split HUD replaces the arcade's.
        out.view.clip_xmin = 0.0f; out.view.clip_xmax = 512.0f; out.view.clip_ymin = 0.0f; out.view.clip_ymax = 384.0f;
        // what the capture derived from the drawn camera: yaw billboards face this camera, translucent order is this view's
        for (auto& o : out.objects) {
            if (o.billboard_applied == 1) { o.model_view = o.mv_raw; gdl::scene::apply_billboard(o.model_view, 1, o.has_scale != 0, out.state.billboard_rot); }
            o.sort_key = gdl::scene::alpha_sort_key(o.model_view, o.flags);
        }
    }
    // The help scroll `help` (paper first, as the game queued it) into its player's pane, or every pane for a message to
    // everyone: centred across the pane, its bottom 15% of the pane height up (the split HUD strip is below), at the pane's
    // scale of the 512 x 384 HUD. With a 2D layer only the last pane's layer is shown, over the whole picture: all copies go
    // into that render (earlier panes get none) at the panes' places in the picture. Without one (HUD in the picture)
    // each pane render draws its own copy at its window of the render (Pane::sx/sy).
    void split_place_help(int index, const gdl::scene::SceneFrame& shown, const std::vector<gdl::scene::BlitRecord>& help,
                          gdl::scene::SceneFrame& out) const {
        const bool layered = layer_ != nullptr;
        if (layered && index + 1 < split_count_) return;
        // HUD pixels across the picture: x = 256 + (u - 0.5) * game_w (u: 0..1 of the picture), y = 384 * (1 - v)
        const float game_w = renderer_->game_width(), W = float(width_), H = float(height_);
        // a 4:3 layer (hud_layout::layer_rect) covers only the centred columns of a wide picture: keep the scroll on it
        const float band = 0.5f * game_w * (layered && layer_aspect_ > 0.1f ? std::min(1.0f, layer_aspect_ / render_aspect_) : 1.0f);
        const gdl::scene::BlitRecord& p = help.front();
        float x0 = float(p.x), x1 = float(p.x + p.w), top = 383.0f - float(p.y < 0 ? -p.y : p.y), bottom = top - float(p.h);
        for (const auto& b : help) {
            if (b.w <= 0 || b.h <= 0) continue;
            const float t = 383.0f - float(b.y < 0 ? -b.y : b.y);
            x0 = std::min(x0, float(b.x)); x1 = std::max(x1, float(b.x + b.w)); top = std::max(top, t); bottom = std::min(bottom, t - float(b.h));
        }
        // the HD paper grows to at least w / 6.4 (max 56) rows (scene_renderer.cpp help_height): room for it
        const float height = std::max(top - bottom, std::min(56.0f, std::round(float(p.w) / 6.4f)));
        const float cx = 0.5f * (x0 + x1), cy = 0.5f * (top + bottom);
        bool placed = shown.help_global;
        for (int k = 0; k < split_count_; ++k) placed = placed || uint32_t(split_panes_[k].player) == shown.help_player;
        for (int k = 0; k < split_count_; ++k) {
            const gdl::scene_render::split::Pane& pane = split_panes_[k];
            if (!shown.help_global && uint32_t(pane.player) != shown.help_player) continue;
            if (!layered && k != index) continue;
            const float px = float(layered ? pane.x : pane.sx), py = float(layered ? pane.y : pane.sy);
            const float s = std::min(float(pane.w) / W * game_w / 512.0f, float(pane.h) / H);
            const float hx0 = 256.0f + (px / W - 0.5f) * game_w, hx1 = 256.0f + ((px + pane.w) / W - 0.5f) * game_w;
            const float lo = std::max(hx0, 256.0f - band), hi = std::min(hx1, 256.0f + band), half = 0.5f * (x1 - x0) * s;
            const float tx = lo + half <= hi - half ? std::clamp(0.5f * (hx0 + hx1), lo + half, hi - half) : 0.5f * (lo + hi);
            const float pane_bottom = 384.0f * (1.0f - (py + pane.h) / H), pane_h = 384.0f * float(pane.h) / H;
            const float ty = pane_bottom + 0.15f * pane_h + 0.5f * height * s;
            if (out.blit_place.size() < out.blits.size()) out.blit_place.resize(out.blits.size());
            for (const auto& b : help) {
                out.blits.push_back(b);
                out.blit_place.push_back({s, tx - cx * s, ty - cy * s});
            }
        }
        if (!placed)   // its player has no pane: where the game put it
            for (const auto& b : help) { out.blits.push_back(b); if (!out.blit_place.empty()) out.blit_place.push_back({0, 0, 0}); }
    }
    static void split_pane_rendered(void* user, int index) {
        auto* self = static_cast<LiveSceneSource*>(user);
        if (index + 1 >= self->split_count_) self->renderer_->set_pane_window(nullptr);
    }
    void release_split() { split_count_ = 0; split_last_ = false; split_layout_sig_ = 0; }
    static void ok(HRESULT hr, const char* what) { if (FAILED(hr)) throw std::runtime_error(std::string("scene source: ") + what); }
    // What a renderer is built from, decided on the presenter thread (plan_renderer); the 2D layer size is applied only when the
    // renderer is installed, so a background build never changes what the current renderer draws into.
    struct RendererPlan {
        gdl::scene_render::RenderOptions ro;
        uint32_t w = 0, h = 0; float aspect = 0.0f;
        uint32_t layer_width = 0, layer_height = 0; float layer_aspect = 0.0f;
    };
    // A renderer under construction on its own thread (start_build); the presenter installs it when done (poll_build).
    struct PendingBuild {
        RendererPlan plan;
        std::unique_ptr<gdl::scene_render::SceneRenderer> renderer;
        std::shared_ptr<gdl::scene_render::SceneRenderer> pending;      // built, waiting for its re-preparation (readopt_id)
        uint64_t readopt_id = 0;
        std::chrono::steady_clock::time_point readopt_since;
        std::exception_ptr error;
        std::atomic<bool> done{false};
        uint64_t generation = 0;
        std::chrono::steady_clock::time_point started;
        std::thread thread;
    };
    std::unique_ptr<PendingBuild> build_;
    // Install after re-preparation (readopt_from_snapshot / finish_readopt). GDL_SCENE_READOPT=0: install at once, as before.
    const bool readopt_enabled_ = env_number("GDL_SCENE_READOPT", 1) != 0;
    const double readopt_timeout_ms_ = env_number("GDL_SCENE_READOPT_TIMEOUT_MS", 1500);
    uint64_t readopt_seq_ = 0;
    std::atomic<uint64_t> readopt_request_{0};             // presenter -> preparation thread: the newest request
    std::atomic<uint32_t> readopt_variant_{0};             // the texture variant of the renderer it is for
    uint64_t w_readopt_done_ = 0;                          // preparation thread
    std::shared_ptr<gdl::scene_render::SceneRenderer> pending_renderer_, readopt_renderer_;   // under renderer_mutex_
    uint64_t readopts_ = 0, readopt_timeouts_ = 0;
    const double test_rebuild_every_s_ = env_number("GDL_SCENE_TEST_REBUILD_EVERY", 0);
    double test_rebuild_next_s_ = 0;
    bool recreate_wanted_ = false;
    uint64_t recreate_generation_ = 0;
    const bool async_rebuild_ = env_number("GDL_SCENE_ASYNC_REBUILD", 1) != 0;   // 0: the old in-frame rebuild (diagnostic)
    void want_recreate() { recreate_wanted_ = true; ++recreate_generation_; }
    gdl::scene_render::DeviceBinding device_binding() {
        gdl::gpu::GpuContext& context = gdl::gpu::shared_context();
        gdl::scene_render::DeviceBinding binding;
        binding.device = context.device; binding.queue = context.queue;
        return binding;
    }
    // An unused renderer goes to the retire thread (its destructor waits for its own GPU work), not the presenter.
    void discard_renderer(std::shared_ptr<gdl::scene_render::SceneRenderer> r) {
        if (!r) return;
        if (retirer_.joinable()) {
            { std::lock_guard sink_lock(queue_mutex_); garbage_.push_back(std::shared_ptr<void>(std::move(r))); }
            retire_cv_.notify_one();
        } else r.reset();
    }
    void start_build(uint32_t w, uint32_t h, float aspect) {
        recreate_wanted_ = false;
        auto b = std::make_unique<PendingBuild>();
        b->plan = plan_renderer(w, h, aspect);
        b->generation = recreate_generation_;
        b->started = std::chrono::steady_clock::now();
        sync_scene_environment();   // here, on the presenter thread: the build thread's constructor only reads the environment
        PendingBuild* raw = b.get();
        gdl::scene::TextureSource* textures = textures_.get();
        const gdl::scene_render::DeviceBinding binding = device_binding();
        g_rebuilding.store(true);
        if (scene_getenv("GDL_PRESENT_LOG")) std::fprintf(stderr, "SCENE SOURCE: building a new renderer in the background (%ux%u)\n", w, h);
        b->thread = std::thread([raw, textures, binding] {
            try { raw->renderer = std::make_unique<gdl::scene_render::SceneRenderer>(raw->plan.ro, textures, binding); }
            catch (...) { raw->error = std::current_exception(); }
            raw->done.store(true, std::memory_order_release);
        });
        build_ = std::move(b);
    }
    // Waits for a build in flight (a new size needs a renderer now) and throws its result away.
    void abandon_build() {
        if (!build_) return;
        if (build_->thread.joinable()) build_->thread.join();
        discard_renderer(std::move(build_->renderer));
        if (build_->pending) {     // its re-preparation may be in the queue: what it holds is re-sent to the next renderer
            { std::lock_guard lock(renderer_mutex_); pending_renderer_.reset(); }
            discard_renderer(std::move(build_->pending));
            forget_.store(true);
        }
        build_.reset();
        g_rebuilding.store(false);
    }
    // Presenter thread: installs the renderer whose re-preparation arrived (prepared) or took too long (not prepared: it
    // starts empty, as every renderer did before).
    void finish_readopt(bool prepared) {
        std::unique_ptr<PendingBuild> b = std::move(build_);
        g_rebuilding.store(false);
        ++readopts_; if (!prepared) ++readopt_timeouts_;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b->readopt_since).count();
        if (scene_getenv("GDL_PRESENT_LOG") || ms > 250.0)
            std::fprintf(stderr, "SCENE SOURCE: new renderer installed after %s in %.0f ms\n", prepared ? "re-preparing the scene for it" : "waiting for its re-preparation (timed out)", ms);
        install_renderer(b->plan, std::move(b->pending), true, prepared);
    }
    void poll_build(float aspect) {
        if (!build_ || !build_->done.load(std::memory_order_acquire)) return;
        if (build_->readopt_id) {      // built; waiting for the preparation thread (finish_readopt from the queue in frame())
            if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - build_->readopt_since).count() > readopt_timeout_ms_ ||
                worker_failed_.load(std::memory_order_acquire))
                finish_readopt(false);
            return;
        }
        build_->thread.join();
        std::unique_ptr<PendingBuild> b = std::move(build_);
        g_rebuilding.store(false);
        if (b->error) {
            // A background build that fails (an option the device cannot run, out of memory) must not take the whole scene source
            // down: the renderer that is drawing stays, and nothing is rebuilt until an option changes again.
            if (!renderer_) std::rethrow_exception(b->error);
            try { std::rethrow_exception(b->error); }
            catch (const std::exception& e) { std::fprintf(stderr, "SCENE SOURCE: the new renderer could not be built (%s); keeping the current one\n", e.what()); }
            catch (...) { std::fprintf(stderr, "SCENE SOURCE: the new renderer could not be built; keeping the current one\n"); }
            return;
        }
        // Options changed again while it was being built (the menu previews every highlighted choice): drop it, the next build
        // has the latest options. Only the last of a quick series of changes is ever installed.
        if (b->generation != recreate_generation_ || b->plan.aspect != aspect) {
            discard_renderer(std::move(b->renderer));
            recreate_wanted_ = true;
            return;
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b->started).count();
        if (scene_getenv("GDL_PRESENT_LOG") || ms > 250.0) std::fprintf(stderr, "SCENE SOURCE: new renderer built in the background in %.0f ms\n", ms);
        // A picture is up and the preparation thread runs: it prepares the scene again for the new renderer first, while
        // this one keeps drawing (s_transitions-3); the swap happens when that item is taken.
        if (readopt_enabled_ && renderer_ && last_item_ && prepare_ && worker_.joinable() && !worker_failed_.load(std::memory_order_acquire)) {
            b->pending = std::shared_ptr<gdl::scene_render::SceneRenderer>(std::move(b->renderer));
            b->readopt_id = ++readopt_seq_;
            b->readopt_since = std::chrono::steady_clock::now();
            readopt_variant_.store(b->pending->texture_variant());
            { std::lock_guard lock(renderer_mutex_); pending_renderer_ = b->pending; }
            readopt_request_.store(b->readopt_id, std::memory_order_release);
            capture_published();      // wakes the preparation thread
            build_ = std::move(b);
            g_rebuilding.store(true);
            return;
        }
        install_renderer(b->plan, std::move(b->renderer), true);
    }
    void create(uint32_t w, uint32_t h, float aspect) {
        const RendererPlan plan = plan_renderer(w, h, aspect);
        sync_scene_environment();   // this thread constructs the renderer, which reads some options with getenv
        install_renderer(plan, std::make_unique<gdl::scene_render::SceneRenderer>(plan.ro, textures_.get(), device_binding()));
    }
    RendererPlan plan_renderer(uint32_t w, uint32_t h, float aspect) {
        gdl::gpu::GpuContext& context = gdl::gpu::shared_context();
        note_ray_tracing_support(context.device);
        RendererPlan plan; plan.w = w; plan.h = h; plan.aspect = aspect;
        if (!disk_) {
            std::lock_guard lock(renderer_mutex_);      // the preparation thread reads the texture sources
            const char* env = scene_getenv("GDL_SCENE_DISK");
            std::string path = env && *env ? env : "";
            if (path.empty()) { std::lock_guard disk_lock(g_disk_mutex); path = g_disk_path; }
            if (path.empty()) path = "roms/gauntdl.img";
            disk_path_ = path;
            // The index and the mapping of the image that start-up already made (2,888 inode headers read once, not again here).
            // Only an image that cannot be mapped gets its own reader, so the builder threads never share one stream.
            disk_ = gdl::FsysDisk::open_shared(std::filesystem::path(path));
            gdl::FsysDisk::RawRead positional;
#ifdef _WIN32
            if (!disk_->mapped() && env_number("GDL_SCENE_DISK_POSITIONAL", 1) != 0 && disk_file_.open(std::filesystem::path(path))) {
                const HANDLE file = disk_file_.handle;
                positional = [file](uint64_t offset, void* out, size_t length) {
                    auto* dst = static_cast<uint8_t*>(out);
                    while (length) {
                        OVERLAPPED where{};
                        where.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFu); where.OffsetHigh = static_cast<DWORD>(offset >> 32);
                        DWORD got = 0;
                        const DWORD ask = static_cast<DWORD>(std::min<size_t>(length, 1u << 24));
                        if (!ReadFile(file, dst, ask, &got, &where) || got == 0) throw gdl::FsysError("short disk read at " + std::to_string(offset));
                        dst += got; offset += got; length -= got;
                    }
                };
            }
#endif
            if (positional) disk_ = std::make_shared<const gdl::FsysDisk>(path, 0u, std::move(positional));
            files_ = std::make_unique<gdl::scene::FsysFileSource>(*disk_);
            locked_files_ = std::make_unique<LockedFiles>(*files_);
            textures_ = std::make_unique<gdl::scene::TextureSource>(locked_files_.get());
            w_tsrc_ = std::make_unique<gdl::scene::TextureSource>(locked_files_.get());
            w_prewarm_tsrc_ = std::make_unique<gdl::scene::TextureSource>(locked_files_.get());
        }
        update_rt_world();                    // the environment may have changed with the options that recreate the renderer
        gdl::scene_render::RenderOptions& ro = plan.ro;
        if (!renderer_) ro.shaders_remaining = &picture::shaders_remaining;
        ro.rt_world = rt_world_mode_; ro.rt_world_radius = rt_world_view_radius_;
        ro.bounce_quality = static_cast<int>(std::clamp(env_number("GDL_SCENE_BOUNCE_QUALITY", 3), 0.0, 4.0));   // 4 = conservative
        ro.bounce_depth = static_cast<int>(std::clamp(env_number("GDL_SCENE_BOUNCE_DEPTH", 2), 1.0, 4.0));
        ro.translucent_shadows = static_cast<int>(std::clamp(env_number("GDL_SCENE_TRANSLUCENT_SHADOWS", 0), 0.0, 2.0));
        ro.width = w; ro.height = h; ro.aspect = aspect; ro.msaa = jitter_ ? 1 : msaa_;   // MSAA and a temporal upscaler do not go together
        ro.aniso = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_ANISO", 1), 1.0, 16.0));
        ro.layer_gamma = env_number("GDL_SCENE_LAYER_GAMMA", 1) != 0;
        ro.depth_of_field = env_number("GDL_SCENE_DOF", 0) != 0;
        ro.particle_quality = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_PARTICLES", 0), 0.0, 2.0));
        // Simulated smoke / fire and projected decals (docs/NEXTGEN_OPTIONS_fx.md): only the native scene renderer has them, and
        // the exact arcade picture (GDL_SCENE_EXACT565) disables both.
        ro.gpu_fx = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_GPU_FX", 0), 0.0, 2.0));
        ro.decals = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_DECALS", 0), 0.0, 2.0));
        if (env_number("GDL_SCENE_EXACT565", 0) != 0) ro.gpu_fx = ro.decals = 0;
        // special attack effects: the renderer reads GDL_SCENE_SPECIAL_FX / _SPFX_FLASH / _SPFX_DISTORTION / _REDUCED_MOTION
        // itself (RenderOptions -1, decided at construction; exact565 turns it off there)
        ro.material_model = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_MATERIALS", 0), 0.0, 1.0));
        ro.pbr_texture_detail = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_PBR_TEXTURES", 0), 0.0, 2.0));
        ro.transparent_surfaces = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_TRANSPARENCY", 0), 0.0, 1.0));
        ro.environment_lighting = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_ENVIRONMENT", 0), 0.0, 2.0));
        ro.geometry_detail = static_cast<unsigned>(std::clamp(env_number("GDL_SCENE_GEOMETRY", 0), 0.0, 3.0));
        ro.adaptive_quality = 0;
        ro.enhancements = static_cast<unsigned>(env_number("GDL_SCENE_ENHANCEMENTS", 0)) & gdl::scene::kSceneEnhancementMask;
        ro.gore_level = static_cast<unsigned>(env_gore_level());
        ro.exact565 = env_number("GDL_SCENE_EXACT565", 0) != 0;
        // Mip chains for every enhanced scene (1x anisotropy then samples trilinear): without them distant
        // textures shimmer at 1440p/4K. The exact 5-6-5 diagnostic keeps the arcade's unfiltered sampling.
        ro.mips = !ro.exact565;
        ro.blend_bias = env_number("GDL_SCENE_BLEND_BIAS", 1) != 0;   // round 8: mean of the 5-6-5 blend on blended draws      // diagnostic: every draw through the integer 5-6-5 path   // round 7: the 2D layer through the DAC table
        ro.jitter = jitter_; ro.jitter_phases = jitter_phases_;
        ro.upscale_ratio = jitter_ && w ? float(region_w_ ? region_w_ : w) / float(w) : 1.0f;
        // 2D layer (HUD, text, blits) apart from the 3D picture: at output resolution, or on the arcade grid
        uint32_t& plan_layer_width = plan.layer_width; uint32_t& plan_layer_height = plan.layer_height; float& plan_layer_aspect = plan.layer_aspect;
        // widescreen with the HUD in its 4:3 layout: the layer is 4:3 and the presenter puts it where the 4:3 picture
        // would be, so HUD, text and 2D screens keep the size and place they have at 4:3
        const bool hud_4_3 = aspect > 4.0f / 3.0f + 0.01f;
        if (hud_style_ == HudStyle::highres) {   // output size, after the upscaler
            plan_layer_height = region_h_ ? region_h_ : h;
            plan_layer_width = hud_4_3 ? static_cast<uint32_t>(std::lround(plan_layer_height * 4.0 / 3.0)) : (region_w_ ? region_w_ : w);
            // same parity as the picture's width: the centred 4:3 HUD then has equal margins and maps 1:1 (presenter, hud_layout.h)
            if (hud_4_3 && region_w_ && ((plan_layer_width ^ region_w_) & 1u)) ++plan_layer_width;
        }
        else if (hud_style_ == HudStyle::original) { plan_layer_height = 384; plan_layer_width = hud_4_3 ? 512u : static_cast<uint32_t>(std::lround(384.0 * double(aspect))); }
        if (hud_4_3 && plan_layer_width) plan_layer_aspect = 4.0f / 3.0f;
        ro.layer_width = plan_layer_width; ro.layer_height = plan_layer_height;
        ro.layer_arcade_grid = hud_style_ == HudStyle::original;
        ro.fill_hud_band = hud_4_3 && env_number("GDL_SCENE_FILL_BAND", 1) != 0;
        std::error_code ec;
        std::filesystem::path data = scene_env_path("GDL_DATA_ROOT");
        if (data.empty()) data = scene_env_path("RECOMPLAUNCHER_DATA");
        const auto cache = !data.empty()
            ? data / "cache" / "scene"
            : std::filesystem::temp_directory_path(ec) / "gdl_scene_shaders";
        if (!ec) { std::filesystem::create_directories(cache, ec); if (!ec) { const auto u8 = cache.u8string(); ro.shader_cache_dir.assign(reinterpret_cast<const char*>(u8.data()), u8.size()); } }   // UTF-8: shader_disk_cache.h opens it wide
        return plan;
    }
    // Swaps a built renderer in (presenter thread, between frames): the old one and its targets go, the new targets are made.
    // readopted: the preparation thread has already prepared the scene for this renderer (finish_readopt); otherwise it is told
    // to forget what it sent and prepare everything again with the next capture.
    void install_renderer(const RendererPlan& plan, std::shared_ptr<gdl::scene_render::SceneRenderer> next, bool keep_current_on_failure = false,
                          bool readopted = false) {
        gdl::gpu::GpuContext& context = gdl::gpu::shared_context();
        const uint32_t w = plan.w, h = plan.h; const float aspect = plan.aspect;
        const gdl::scene_render::RenderOptions& ro = plan.ro;
        // The render targets are created first, into locals: when one cannot be created (out of video memory) the renderer that is
        // drawing stays installed and untouched (it is not waited for, reset or released), instead of leaving the source with a
        // new renderer and null targets (background swap only; creation and resize propagate the error as before).
        ID3D12Device* device = context.device;
        struct NewTargets {
            ID3D12Resource* r[5] = {};          // colour, motion, depth, 2D layer, particle mask (the members' order)
            ID3D12DescriptorHeap* rtv = nullptr; ID3D12DescriptorHeap* dsv = nullptr;
            ~NewTargets() { for (ID3D12Resource* x : r) if (x) x->Release(); if (rtv) rtv->Release(); if (dsv) dsv->Release(); }
        } nt;
        try {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 4;
            ok(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&nt.rtv)), "rtv heap");
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; hd.NumDescriptors = 1;
            ok(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&nt.dsv)), "dsv heap");
            // depth typeless (D32_FLOAT view) so that upscaler SDKs can read it (docs/upscalers.md 16.3)
            const DXGI_FORMAT formats[3] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_TYPELESS};
            for (int k = 0; k < 3; ++k) {
                D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC d{};
                d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
                d.Format = formats[k]; d.SampleDesc.Count = 1;
                d.Flags = k == 2 ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                D3D12_CLEAR_VALUE cv{}; cv.Format = k == 2 ? DXGI_FORMAT_D32_FLOAT : formats[k];
                ok(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, k == 2 ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                   &cv, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&nt.r[k])), "target");
            }
            if (plan.layer_width) {
                D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC d{};
                d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = plan.layer_width; d.Height = plan.layer_height; d.DepthOrArraySize = 1; d.MipLevels = 1;
                d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                D3D12_CLEAR_VALUE cv{}; cv.Format = d.Format;
                ok(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, __uuidof(ID3D12Resource),
                                                   reinterpret_cast<void**>(&nt.r[3])), "2D layer");
            }
            if (jitter_) {
                // particle coverage for the reactive mask of a temporal upscaler (R8, render size)
                D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC d{};
                d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
                d.Format = DXGI_FORMAT_R8_UNORM; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                D3D12_CLEAR_VALUE cv{}; cv.Format = d.Format;
                ok(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, __uuidof(ID3D12Resource),
                                                   reinterpret_cast<void**>(&nt.r[4])), "particle mask");
            }
        } catch (const std::exception& e) {
            if (!renderer_ || !keep_current_on_failure) throw;     // a background swap keeps the picture; a resize / first creation has no renderer to fall back on
            std::fprintf(stderr, "SCENE SOURCE: the render targets of the new renderer could not be created (%s); keeping the current one\n", e.what());
            { std::lock_guard lock(renderer_mutex_); pending_renderer_.reset(); }
            discard_renderer(std::move(next));
            if (readopted) forget_.store(true);       // what was prepared for the new renderer goes to this one again
            return;
        }
        if (renderer_) renderer_->wait_for_gpu();
        gdl::gpu::wait_for_queue_idle(context);
        if (renderer_) gdl::rt::clear(renderer_.get());
        std::shared_ptr<gdl::scene_render::SceneRenderer> installed(std::move(next));
        installed->set_retire_sink([this](std::shared_ptr<void> p) { { std::lock_guard sink_lock(queue_mutex_); garbage_.push_back(std::move(p)); } retire_cv_.notify_one(); });
        std::shared_ptr<gdl::scene_render::SceneRenderer> old_renderer;
        std::optional<gdl::scene_render::SceneDriver::Cameras> saved_cameras;
        {
            std::lock_guard lock(renderer_mutex_);      // brief swap only; workers hold their own shared_ptr snapshot
            if (driver_) saved_cameras = driver_->cameras();
            driver_.reset();
            old_renderer = std::move(renderer_);
            release_targets();
            layer_width_ = plan.layer_width; layer_height_ = plan.layer_height; layer_aspect_ = plan.layer_aspect;
            renderer_ = std::move(installed);
            pending_renderer_.reset();
        }
        discard_renderer(std::move(old_renderer));
        if (msaa_ > 1 || renderer_->sample_count() > 1)
            std::fprintf(stderr, "SCENE SOURCE: MSAA %ux active (%ux requested)\n", renderer_->sample_count(), msaa_);
        dac_version_ = 0;                     // the new renderer has no DAC table yet
        gdl::scene_render::DriverOptions dopt;
        dopt.interpolate = interpolate_;
        dopt.use_present_time = true;
        dopt.latency_fields = latency_fields_;
        dopt.aspect = aspect;                 // the wide cull itself runs on the preparation thread
        driver_ = std::make_unique<gdl::scene_render::SceneDriver>(renderer_.get(), dopt);
        if (saved_cameras) driver_->set_cameras(*saved_cameras);
        driver_->set_before_render(&LiveSceneSource::aliases_for_display, this);
        driver_->set_panes(&LiveSceneSource::split_pane_frame, &LiveSceneSource::split_pane_rendered, this);
        colour_ = nt.r[0]; motion_ = nt.r[1]; depth_ = nt.r[2]; layer_ = nt.r[3]; mask_ = nt.r[4];
        rtv_ = nt.rtv; dsv_ = nt.dsv;
        for (ID3D12Resource*& x : nt.r) x = nullptr;
        nt.rtv = nullptr; nt.dsv = nullptr;
        rtv_size_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        if (layer_) device->CreateRenderTargetView(layer_, nullptr, rtv(2));
        device->CreateRenderTargetView(colour_, nullptr, rtv(0));
        device->CreateRenderTargetView(motion_, nullptr, rtv(1));
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{}; dv.Format = DXGI_FORMAT_D32_FLOAT; dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth_, &dv, dsv_->GetCPUDescriptorHandleForHeapStart());
        if (mask_) device->CreateRenderTargetView(mask_, nullptr, rtv(3));
        width_ = w; height_ = h; render_aspect_ = aspect;
        current_aspect_.store(aspect);
        created_aspect_.store(true, std::memory_order_relaxed);
        // Include the bottom rows beside the centered HUD in the wide cull.
        current_fill_band_.store(ro.fill_hud_band);
        content_variant_.store(renderer_->texture_variant());
        if (!readopted) forget_.store(true);  // the new renderer has empty caches: prepare everything again
        pending_submit_ = last_item_ != nullptr;
        ++creations_;
        g_creations.fetch_add(1, std::memory_order_relaxed);
        picture::scene_startup.store(picture::SceneStartup::Installed);
    }
    void report() const {
        const double span = last_ > first_ ? last_ - first_ : 0;
        std::fprintf(stderr, "SCENE PREWARM: longest step %.1f ms, steps over 20 ms %llu, below-normal priority %d; retired GPU objects %llu, longest release %.1f ms\n",
                     prewarm_step_max_ms_, (unsigned long long)prewarm_slow_steps_, int(prewarm_low_), (unsigned long long)retire_objects_.load(), retire_max_ms_.load());
        std::fprintf(stderr, "SCENE RENDERER SWAPS: %llu creations, %llu installed after re-preparation (%llu timed out); %s\n",
                     (unsigned long long)creations_, (unsigned long long)readopts_, (unsigned long long)readopt_timeouts_,
                     readopt_enabled_ ? "re-preparation on" : "GDL_SCENE_READOPT=0");
        std::fprintf(stderr, "SCENE PREWARM BUILDERS: %zu threads, textures built %llu (%.0f ms of thread time), taken back by captures %llu, dropped after a content clear %llu\n",
                     tb_threads_.size(), (unsigned long long)tb_built_.load(), double(tb_build_ns_.load()) * 1e-6, (unsigned long long)tb_withdrawn_.load(), (unsigned long long)tb_dropped_.load());
        std::fprintf(stderr, "SCENE RAM SNAPSHOTS: %llu snapshots, %llu pages copied (%.1f%% of full copies), verify mismatching bytes %llu\n",
                     (unsigned long long)live_.snapshots(), (unsigned long long)live_.pages_copied(),
                     live_.snapshots() ? 100.0 * double(live_.pages_copied()) / (double(live_.snapshots()) * 2048.0) : 0.0, (unsigned long long)live_.snapshot_mismatches());
        std::fprintf(stderr, "SCENE RAM PREPARATION COPIES: %llu copies, %llu pages copied (%.1f%% of full copies), verify mismatching bytes %llu; preparation thread CPU %.0f ms (with GDL_SCENE_TRACE)\n",
                     (unsigned long long)pool_copies_.load(), (unsigned long long)pool_pages_copied_.load(),
                     pool_copies_.load() ? 100.0 * double(pool_pages_copied_.load()) / (double(pool_copies_.load()) * 2048.0) : 0.0, (unsigned long long)pool_mismatches_.load(), prep_cpu_ms_.load());
        std::fprintf(stderr, "SCENE LATENCY BUDGET: applied %.2f ms (target %.2f ms, override %.1f ms, %s); servo %d extra %.2f fields; clock rate %.3f fields/s (%.1f%% of real time), %llu runs\n",
                     budget_ms_, budget_target_ms_, budget_override_ms_, budget_env_set_ ? "set" : "unset (servo)", int(servo_on_), servo_.extra,
                     clock_.rate(), 100.0 * clock_.rate() / field_hz, (unsigned long long)clock_.runs());
        if (renderer_) {
            std::fprintf(stderr, "SCENE RT: direct level %d, GI level %d, available %d, status \"%s\"; latest instances %u, BLAS %u, offscreen casters %u, trace %.3f ms\n",
                         renderer_->rt_level(), renderer_->rt_gi_level(), int(renderer_->rt_available()),
                         renderer_->rt_status().c_str(), renderer_->stats().rt_instances, renderer_->stats().rt_blas,
                         renderer_->stats().rt_offscreen, renderer_->stats().rt_trace_ms);
        }
        if (scene_getenv("GDL_SCENE_PREP_SPLIT"))
            std::fprintf(stderr, "SCENE LIGHTMAPS: thread-ms reading %.1f, preparing %.1f for %llu built\n", lm_read_ns_.load() * 1e-6, lm_prepare_ns_.load() * 1e-6, (unsigned long long)lm_built_.load());
        std::fprintf(stderr, "SCENE SOURCE: %llu refreshes showed the arcade scanout while a level change was prepared (GDL_SCENE_FLUSH_FALLBACK_MS=%.0f)\n", (unsigned long long)flush_fallbacks_, flush_fallback_ms_);
        std::fprintf(stderr, "SCENE SOURCE: %llu refreshes held the last scene picture instead of the arcade scanout\n", (unsigned long long)scanout_holds_);
        std::fprintf(stderr, "SCENE SOURCE: texture content cache: budget %.0f MB (adapter budget %.0f MB), now %.1f MB, peak %.1f MB; evicted %llu entries (%.1f MB) in %llu passes; state changes kept without a flush (intro <-> play of one level)=%llu, flushed=%llu\n",
                     double(content_budget_) / 1048576.0, double(content_adapter_budget_) / 1048576.0, double(content_bytes_.load()) / 1048576.0, double(content_peak_bytes_) / 1048576.0,
                     (unsigned long long)content_evicted_.load(), content_evicted_bytes_.load() / 1048576.0, (unsigned long long)content_evict_passes_.load(),
                     (unsigned long long)level_keeps_.load(), (unsigned long long)level_state_flushes_.load());
        std::fprintf(stderr,
            "SCENE SOURCE: load-loop captures=%llu, presents without a capture=%llu; %ux%u aspect %.3f MSAA %u interpolate=%d latency=%.1f prepare=%d disk=%s; captures=%llu (replaced before they were taken: %llu), level flushes=%llu, renderer creations=%llu; "
            "preparation ms per capture mean %.3f max %.3f; capture age when the presenter took it ms mean %.3f max %.3f%c"
            "SCENE SOURCE window %.1f..%.1f s: frames from source B=%llu (%.2f per s), distinct pictures=%llu (%.2f per s), interpolated=%llu, cut frames=%llu, "
            "refreshes shown as source A instead=%llu, held through a stretch without swaps=%llu; GPU ms per frame mean %.3f max %.3f; render-thread CPU ms mean %.3f max %.3f; cache entries built on the presenter thread=%llu; pre-warmed records (whole run)=%llu; texture contents created=%llu, reused=%llu; pre-warmed meshes checked against the capture RAM=%llu, different=%llu; light maps created=%llu, reused=%llu%c",
            (unsigned long long)load_captures_.load(), (unsigned long long)uncaptured_presents_.load(), width_, height_, double(render_aspect_), msaa_, int(interpolate_), double(latency_fields_), int(prepare_), disk_path_.c_str(), (unsigned long long)captures_,
            (unsigned long long)captures_dropped_, (unsigned long long)flushes_, (unsigned long long)creations_,
            captures_ ? prep_sum_ / captures_ : 0.0, prep_max_, captures_ ? age_sum_ / captures_ : 0.0, age_max_, 10,
            first_ < 0 ? 0.0 : first_, last_, (unsigned long long)frames_, span > 0 ? frames_ / span : 0.0,
            (unsigned long long)distinct_, span > 0 ? distinct_ / span : 0.0, (unsigned long long)interpolated_, (unsigned long long)cuts_,
            (unsigned long long)fallback_, (unsigned long long)held_, frames_ ? gpu_sum_ / frames_ : 0.0, gpu_max_, frames_ ? cpu_sum_ / frames_ : 0.0, cpu_max_, (unsigned long long)built_on_presenter_, (unsigned long long)prewarmed_.load(), (unsigned long long)content_built_.load(), (unsigned long long)content_hits_.load(), (unsigned long long)mesh_checks_.load(), (unsigned long long)mesh_mismatches_.load(), (unsigned long long)lm_built_.load(), (unsigned long long)lm_hits_.load(), 10);
    }

    // Measurement (GDL_SCENE_TRACE=file): one row per image_for call. result: 5 a level change is being prepared (source A), 0 source B, 1 no capture yet,
    // 2 system-text swap, 3 scanouts without a capture, 4 the driver had nothing.
    struct TraceRow {
        uint64_t frame = 0, seq_b = 0, starved = 0; double t0 = 0, ms = 0, content = 0, display = 0, gpu_ms = 0, render_cpu_ms = 0, capture_age_ms = 0;
        double tex_load_ms = 0, mesh_decode_ms = 0, prep_ms = 0, capture_cost_ms = 0;
        float t = 0; uint32_t vbl = 0, textures = 0, meshes = 0, waits = 0, built_textures = 0, built_meshes = 0, adopted = 0, queue = 0;
        uint8_t result = 9, new_capture = 0, flush = 0, kind = 0, repeat = 0, cut = 0, gap = 0, hold = 0;
        uint64_t a_published = 0, a_since_capture = 0, system_swaps = 0, captures_live = 0, swaps = 0, swaps_at_capture = 0; uint32_t cap_vbl = 0, game_state = 0, objects = 0, reused = 0, panes = 0, late_pso = 0;
    };
    TraceRow row_;
    std::vector<TraceRow> trace_;
    const char* const trace_path_ = scene_getenv("GDL_SCENE_TRACE");
    SceneLive live_;
    // preparation thread
    std::thread worker_;
    // GPU objects the renderer has finished with are released on a thread of their own (round 8): after a level flush
    // the renderer retires thousands of textures and light maps at once, and releasing them on the preparation
    // thread (as before) kept it from taking captures for 0.1-0.2 s: the game swapped frames source B never saw, so
    // source A was shown for 9-20 refreshes right after the hub was entered. Nothing waits for this thread.
    std::thread retirer_;
    std::condition_variable retire_cv_;
    std::atomic<double> retire_max_ms_{0.0}; std::atomic<uint64_t> retire_objects_{0};     // retirer thread writes, report() reads
    void retire() {
        gdl::perf::name_thread("scene_release");
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        while (!stop_.load()) {
            std::vector<std::shared_ptr<void>> drop;
            {
                std::unique_lock lock(queue_mutex_);
                retire_cv_.wait_for(lock, std::chrono::milliseconds(50), [this] { return stop_.load() || !garbage_.empty(); });
                drop.swap(garbage_);
            }
            if (drop.empty()) continue;
            const auto t0 = Clock::now();
            retire_objects_.fetch_add(drop.size(), std::memory_order_relaxed);
            drop.clear();
            { const double d = std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); if (d > retire_max_ms_.load(std::memory_order_relaxed)) retire_max_ms_.store(d, std::memory_order_relaxed); }     // single writer
        }
    }
    std::atomic<bool> stop_{false}, forget_{false};
    // Steady-clock time (ns) at which the preparation thread started a flush capture that is not queued yet; 0 = none.
    std::atomic<int64_t> flush_prepare_since_ns_{0};
    std::atomic<uint64_t> flush_a_generation_{0};   // source A frames (presenter_picture.h) when the flush capture was picked up
    static int64_t steady_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    // SceneRenderer::texture_variant() of the current renderer; the content cache keeps prepared textures across renderers, so
    // it is emptied when a new renderer attaches different extras to them (material maps, de-lit copies)
    std::atomic<uint32_t> content_variant_{0};
    uint32_t w_content_variant_ = 0;
    std::atomic<bool> enabled_{true};
    std::atomic<bool> returning_{false};     // switched off since the last picture shown (F10, menu Apply)
    std::atomic<float> current_aspect_{4.0f / 3.0f};
    std::atomic<bool> created_aspect_{false};
    std::atomic<bool> current_fill_band_{false};
    std::mutex queue_mutex_, renderer_mutex_;
    std::deque<std::unique_ptr<Item>> queue_;
    std::vector<std::vector<uint8_t>> ram_pool_;
    std::vector<std::unique_ptr<Item>> drain_scratch_;
    std::vector<int> ram_free_;
    std::vector<gdl::scene::SceneFrame> spare_frames_;      // under queue_mutex_: frames to reuse for the next captures
    std::unordered_map<uint32_t, MeshRefs> w_meshes_;
    std::unordered_set<uint32_t> w_textures_;
    std::unordered_set<uint64_t> w_lightmaps_;
    // w_tsrc_ resolves for captures (its alias index is built when a capture first needs it, as the renderer
    // did); the pre-warming has its own, built from the snapshot it reads
    std::unique_ptr<gdl::scene::TextureSource> w_tsrc_, w_prewarm_tsrc_;
    bool prewarm_check_ = false;
    const double prepare_log_ms_ = double(env_number("GDL_SCENE_PREPARE_LOG_MS", 50));     // captures slower than this are logged with GDL_SCENE_TRACE
    std::atomic<uint64_t> mesh_checks_{0}, mesh_mismatches_{0};
    struct Prewarm { bool active = false; uint32_t stage = 0, model = 0, index = 0, lod = 0; std::vector<uint32_t> tids; std::vector<gdl::scene::LightMapDesc> lightmaps;
                     uint64_t key = 0, armed_signature = 0; std::vector<uint64_t> done[2]; };     // done[stage][model]: model_key of the models finished (kept across a re-arm, reset with the struct)
    static constexpr size_t prewarm_limit = 12000;     // the renderer has 16,384 texture descriptors
    Prewarm prewarm_;
    bool prewarm_enabled_ = true, configured_ = false, prewarm_low_ = true;
    double prewarm_step_max_ms_ = 0; uint64_t prewarm_slow_steps_ = 0;     // preparation thread; read in report()
    bool w_started_ = false;
    // GDL_SCENE_TRACE: processor time of the calling thread so far; a step whose wall time is far above it was not running
    // (descheduled or blocked), not working
    static double thread_cpu_ms() {
        FILETIME c, e, k, u;
        if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return 0.0;
        return double((uint64_t(k.dwHighDateTime) << 32 | k.dwLowDateTime) + (uint64_t(u.dwHighDateTime) << 32 | u.dwLowDateTime)) * 1e-4;
    }
    double w_idle_step_ms_ = 0, w_idle_steps_ms_ = 0; uint64_t w_idle_steps_ = 0; bool w_idle_step_low_ = false;     // preparation thread: pre-warm work between two captures
    struct KeyHash {
        size_t operator()(const gdl::scene::TextureKey& k) const {
            size_t h = std::hash<std::string>()(k.path) ^ (size_t(k.file_offset) * 0x9E3779B97F4A7C15ull) ^ (size_t(k.width) << 20) ^ (size_t(k.height) << 8) ^ k.format;
            h = h * 31 + std::hash<std::string>{}(k.character_model);
            for (uint32_t w : k.ncc) h = h * 31 + w;
            return h;
        }
    };
    struct PendingTex { PreparedTex out; gdl::scene::TextureKey key; };
    std::vector<PendingTex> w_tex_pending_;
    // ---- content cache (textures and light maps by where their texels are): bounded by video memory, not by entry count.
    // Each entry counts what its texture really holds (prepared_texture_bytes: the device's allocation size of all mips, the
    // de-lit copy, the material maps). When the sum passes the budget, the entries asked for longest ago go first, but never
    // one asked for since the last cache flush (w_epoch_): those are what the renderer draws now (or what a queued capture
    // carries), so dropping them would free nothing and they would be built a second time. A dropped texture that is still
    // referenced (renderer cache, a capture in the queue, GPU work in flight) lives on through its reference count and the
    // renderer's deferred release; one asked for again later is read and built again: the picture is the same either way.
    // Budget: GDL_SCENE_TEX_CACHE_MB when set (> 0), otherwise half the adapter's local budget
    // (IDXGIAdapter3::QueryVideoMemoryInfo, asked again every 2 s), not below min(512 MB, a quarter of that budget) and not
    // above 12 GB, less whatever the process uses above 90 % of the adapter budget; 2 GB when the adapter cannot be asked.
    struct Cached { std::shared_ptr<gdl::scene_render::PreparedTexture> tex; uint64_t bytes = 0, used = 0; uint32_t epoch = 0; };
    std::atomic<uint64_t> content_bytes_{0}, content_tick_{0};
    std::atomic<uint32_t> w_epoch_{1};
    uint64_t content_budget_ = 0, content_adapter_budget_ = 0, content_peak_bytes_ = 0;      // preparation thread
    int64_t content_budget_ns_ = 0;
    uint32_t content_stuck_epoch_ = 0;        // the epoch in which nothing more could be evicted (everything left is in use)
    bool content_budget_logged_ = false;
    const double content_budget_env_mb_ = env_number("GDL_SCENE_TEX_CACHE_MB", 0);
    std::atomic<uint64_t> content_evicted_{0}, content_evicted_bytes_{0}, content_evict_passes_{0}, level_keeps_{0}, level_state_flushes_{0};
    const std::shared_ptr<gdl::scene_render::PreparedTexture>& content_touch(Cached& c) {
        c.used = content_tick_.fetch_add(1, std::memory_order_relaxed) + 1; c.epoch = w_epoch_.load(std::memory_order_relaxed);
        return c.tex;
    }
    template <class Map, class Key> void content_insert(Map& map, Key&& key, const std::shared_ptr<gdl::scene_render::PreparedTexture>& tex) {
        const auto [it, fresh] = map.try_emplace(std::forward<Key>(key));
        if (!fresh) { content_touch(it->second); return; }       // two threads built the same light map: the first one stays
        it->second.tex = tex; it->second.bytes = tex ? gdl::scene_render::prepared_texture_bytes(*tex) : 0;
        content_touch(it->second);
        content_bytes_.fetch_add(it->second.bytes, std::memory_order_relaxed);
    }
    void content_clear() {
        ++w_content_generation_;          // builder results made for the cleared contents are dropped (tb_merge)
        for (auto& [key, job] : w_tb_inflight_) { int queued = 0; job->state.compare_exchange_strong(queued, 2); }
        w_tb_inflight_.clear();
        uint64_t bytes = 0;
        for (const auto& e : w_content_) bytes += e.second.bytes;
        content_bytes_.fetch_sub(bytes, std::memory_order_relaxed);
        w_content_.clear();
    }
    void content_budget_refresh() {
        const int64_t now = steady_ns();
        if (content_budget_ && now - content_budget_ns_ < 2'000'000'000ll) return;
        content_budget_ns_ = now;
        constexpr uint64_t MB = 1ull << 20;
        uint64_t budget = 2048 * MB, adapter_budget = 0, usage = 0;
        const char* how = "adapter not available: default";
        if (content_budget_env_mb_ > 0) { budget = static_cast<uint64_t>(content_budget_env_mb_ * double(MB)); how = "GDL_SCENE_TEX_CACHE_MB"; }
        else {
            if (!content_adapter_queried_) {
                content_adapter_queried_ = true;
                gdl::gpu::GpuContext& context = gdl::gpu::shared_context();
                if (context.adapter)
                    context.adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&content_adapter_));
            }
            if (content_adapter_) {
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                if (SUCCEEDED(content_adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) && info.Budget) { adapter_budget = info.Budget; usage = info.CurrentUsage; }
            }
            if (adapter_budget) {
                const uint64_t floor = std::min<uint64_t>(512 * MB, adapter_budget / 4);
                budget = std::clamp<uint64_t>(adapter_budget / 2, floor, 12288 * MB);
                const uint64_t high = adapter_budget / 10 * 9;       // the process is close to what the system lets it have: give back
                if (usage > high) budget = budget > floor + (usage - high) ? budget - (usage - high) : floor;
                how = "half the adapter budget";
            }
        }
        content_budget_ = std::max<uint64_t>(budget, 1);
        content_adapter_budget_ = adapter_budget;
        if (!content_budget_logged_) {
            content_budget_logged_ = true;
            std::fprintf(stderr, "SCENE SOURCE: texture content cache budget %.0f MB (%s; adapter budget %.0f MB, process usage %.0f MB)\n",
                         double(content_budget_) / double(MB), how, double(adapter_budget) / double(MB), double(usage) / double(MB));
        }
    }
    // Preparation thread, no pool threads running: drops the least recently asked-for entries of earlier epochs until the
    // cache is back under 7/8 of its budget (and under the entry-count sanity cap).
    void content_enforce() {
        content_budget_refresh();
        const uint64_t bytes = content_bytes_.load(std::memory_order_relaxed);
        if (bytes > content_peak_bytes_) content_peak_bytes_ = bytes;
        const uint32_t epoch = w_epoch_.load(std::memory_order_relaxed);
        if (content_stuck_epoch_ == epoch) return;
        std::vector<std::shared_ptr<gdl::scene_render::PreparedTexture>> dropped;
        uint64_t freed = 0, left = bytes; size_t count = 0;
        {
            std::lock_guard lock(lm_cache_mutex_);
            count = w_content_.size() + w_lm_content_.size();
            if (bytes <= content_budget_ && count < content_limit) return;
            const uint64_t target = content_budget_ / 8 * 7; const size_t target_count = content_limit / 8 * 7;
            w_evict_cands_.clear();
            for (const auto& e : w_content_) if (e.second.epoch != epoch) w_evict_cands_.push_back({e.second.used, &e.first, nullptr});
            for (const auto& e : w_lm_content_) if (e.second.epoch != epoch) w_evict_cands_.push_back({e.second.used, nullptr, &e.first});
            std::sort(w_evict_cands_.begin(), w_evict_cands_.end(), [](const EvictCand& a, const EvictCand& b) { return a.used < b.used; });
            const bool by_count = count >= content_limit;
            for (const EvictCand& c : w_evict_cands_) {
                if (left <= target && (!by_count || count <= target_count)) break;
                Cached* e = nullptr;
                if (c.texture) { const auto it = w_content_.find(*c.texture); e = &it->second; freed += e->bytes; left -= e->bytes; dropped.push_back(std::move(e->tex)); w_content_.erase(it); }
                else { const auto it = w_lm_content_.find(*c.lightmap); e = &it->second; freed += e->bytes; left -= e->bytes; dropped.push_back(std::move(e->tex)); w_lm_content_.erase(it); }
                --count;
            }
            if (left > content_budget_ || count >= content_limit) content_stuck_epoch_ = epoch;      // the rest is in use: look again after the next flush
        }
        if (dropped.empty()) return;
        content_bytes_.fetch_sub(freed, std::memory_order_relaxed);
        content_evicted_ += dropped.size(); content_evicted_bytes_ += freed; ++content_evict_passes_;
        if (trace_path_)
            std::fprintf(stderr, "SCENE CONTENT evict: %zu entries, %.1f MB; cache now %.1f MB in %zu entries, budget %.1f MB\n", dropped.size(), double(freed) / 1048576.0,
                         double(left) / 1048576.0, count, double(content_budget_) / 1048576.0);
        // released on the retire thread (a few hundred releases cost this thread tens of milliseconds); a texture the renderer or
        // a queued capture still refers to stays alive until that reference goes
        auto bag = std::make_shared<std::vector<std::shared_ptr<gdl::scene_render::PreparedTexture>>>(std::move(dropped));
        { std::lock_guard sink_lock(queue_mutex_); garbage_.push_back(std::shared_ptr<void>(std::move(bag))); }
        retire_cv_.notify_one();
    }
    struct EvictCand { uint64_t used; const gdl::scene::TextureKey* texture; const LmCacheKey* lightmap; };
    std::vector<EvictCand> w_evict_cands_;
    IDXGIAdapter3* content_adapter_ = nullptr;
    bool content_adapter_queried_ = false;
    std::unique_ptr<Item> w_prewarm_item_;
    // ---- pre-warm texture builder threads (2026-12-17). The preparation thread queues the textures pre-warming wants
    // (prewarm_texture) and merges what was built into the content cache between its own pieces of work (tb_merge), so it
    // stays the only writer of w_content_. Below-normal priority; one builder in interactive screens (the CPU the serial
    // pre-warming used before, now off the capture path), all of them while a level loads or the map shows
    // (prewarm_full_builders); none while the simulation is late (g_pacing_pressure) outside those screens. A capture that
    // needs a texture still queued takes it back and builds it in its own batch (tb_withdraw); one a builder is making
    // already is built by both (rare; the first result stays). Results for contents cleared meanwhile are dropped.
    struct TexJob {
        gdl::scene::TextureKey key;
        uint64_t generation = 0;
        std::atomic<int> state{0};          // 0 queued, 1 taken by a builder, 2 withdrawn
        std::shared_ptr<gdl::scene_render::PreparedTexture> tex;
        double read_ms = 0, create_ms = 0;
    };
    static bool prewarm_full_builders(uint32_t state) { state &= 0xFFFFu; return state == 0x400Du || state == 0x400Eu; }
    static constexpr unsigned kPlayBuilders = 1;
    const unsigned tb_count_ = std::clamp(std::thread::hardware_concurrency() / 4, 2u, 6u);
    std::mutex tb_mutex_;
    std::condition_variable tb_cv_;
    std::deque<std::shared_ptr<TexJob>> tb_queue_;        // under tb_mutex_
    std::vector<std::shared_ptr<TexJob>> tb_done_;        // under tb_mutex_
    unsigned tb_active_ = 0;                               // under tb_mutex_
    bool tb_stop_ = false, tb_failed_ = false;             // under tb_mutex_ / preparation thread
    std::vector<std::thread> tb_threads_;                  // started by the preparation thread, joined by the destructor
    std::atomic<bool> tb_loading_{false};
    std::unordered_map<gdl::scene::TextureKey, std::shared_ptr<TexJob>, KeyHash> w_tb_inflight_;   // preparation thread
    uint64_t w_content_generation_ = 0;                    // preparation thread: content_clear() count
    std::atomic<uint64_t> tb_built_{0}, tb_withdrawn_{0}, tb_dropped_{0};
    std::atomic<int64_t> tb_build_ns_{0};
    void texture_builder() {
        gdl::perf::name_thread("texture_builders");
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        std::unique_lock lock(tb_mutex_);
        const auto runnable = [&] {
            if (tb_stop_) return true;
            if (tb_queue_.empty()) return false;
            const bool full = tb_loading_.load(std::memory_order_relaxed);
            if (!full && g_pacing_pressure.load(std::memory_order_relaxed)) return false;     // the simulation is late: wait
            return tb_active_ < (full ? tb_count_ : kPlayBuilders);
        };
        for (;;) {
            tb_cv_.wait_for(lock, std::chrono::milliseconds(50), runnable);     // the pressure flag clears without a notify
            if (tb_stop_) return;
            if (!runnable()) continue;
            std::shared_ptr<TexJob> job = std::move(tb_queue_.front()); tb_queue_.pop_front();
            int queued = 0;
            if (!job->state.compare_exchange_strong(queued, 1)) continue;      // withdrawn: a capture builds it
            ++tb_active_;
            lock.unlock();
            try {
                const std::shared_ptr<gdl::scene_render::SceneRenderer> renderer = worker_renderer();
                gdl::scene::Image img;
                const auto r0 = Clock::now();
                if (renderer && w_tsrc_->read(job->key, img)) {      // TextureSource::read is stateless (disk reads only)
                    const auto r1 = Clock::now();
                    job->tex = renderer->prepare_texture(img.rgba.data(), img.width, img.height, 0, true, job->key.character_model);
                    job->read_ms = std::chrono::duration<double, std::milli>(r1 - r0).count();
                    job->create_ms = std::chrono::duration<double, std::milli>(Clock::now() - r1).count();
                    tb_build_ns_.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - r0).count(), std::memory_order_relaxed);
                }
            } catch (const std::exception&) {}
            lock.lock();
            --tb_active_;
            tb_done_.push_back(std::move(job));
            tb_cv_.notify_one();       // a builder held back by the active limit may go on
        }
    }
    // Preparation thread: starts the builder threads once; false when they cannot run (the texture is then built inline).
    bool tb_start() {
        if (!tb_threads_.empty()) return true;
        if (tb_failed_) return false;
        try { for (unsigned k = 0; k < tb_count_; ++k) tb_threads_.emplace_back([this] { texture_builder(); }); }
        catch (const std::exception&) { tb_failed_ = tb_threads_.empty(); }
        return !tb_threads_.empty();
    }
    // Pre-warming of one texture: a content-cache hit, already queued, or queued now.
    void prewarm_texture(const gdl::scene::TextureKey& key) {
        if (const auto it = w_content_.find(key); it != w_content_.end()) { ++content_hits_; content_touch(it->second); return; }
        if (w_tb_inflight_.count(key)) return;
        if (!tb_start()) { content(key); return; }
        auto job = std::make_shared<TexJob>();
        job->key = key; job->generation = w_content_generation_;
        w_tb_inflight_.emplace(key, job);
        { std::lock_guard lock(tb_mutex_); tb_queue_.push_back(std::move(job)); }
        tb_cv_.notify_one();
    }
    // A capture needs this texture now: a job still queued is withdrawn (the capture's batch builds it).
    void tb_withdraw(const gdl::scene::TextureKey& key) {
        const auto it = w_tb_inflight_.find(key);
        if (it == w_tb_inflight_.end()) return;
        int queued = 0;
        if (it->second->state.compare_exchange_strong(queued, 2)) { w_tb_inflight_.erase(it); ++tb_withdrawn_; }
    }
    // Preparation thread: the finished builds into the content cache.
    void tb_merge() {
        std::vector<std::shared_ptr<TexJob>> done;
        { std::lock_guard lock(tb_mutex_); if (tb_done_.empty()) return; done.swap(tb_done_); }
        for (std::shared_ptr<TexJob>& j : done) {
            const auto it = w_tb_inflight_.find(j->key);
            if (it != w_tb_inflight_.end() && it->second == j) w_tb_inflight_.erase(it);
            if (!j->tex) continue;
            ++tb_built_; ++content_built_;
            if (j->generation != w_content_generation_) { ++tb_dropped_; continue; }
            content_insert(w_content_, j->key, j->tex);      // one a capture built meanwhile stays (content_insert)
        }
    }
    std::unordered_map<gdl::scene::TextureKey, Cached, KeyHash> w_content_;
    uint64_t w_texture_revision_=0;
    std::mutex lm_cache_mutex_;
    std::unordered_map<LmCacheKey, Cached, LmCacheKeyHash> w_lm_content_;     // light maps by content
    std::vector<gdl::scene::LightMapDesc> w_lm_pending_;
    std::atomic<uint64_t> lm_hits_{0}, lm_built_{0}, lm_read_ns_{0}, lm_prepare_ns_{0};   // thread time of light-map reads / texture preparation
    static void init_load_worker() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
    gdl::SceneLoadWorkers load_workers_;
    unsigned lm_threads_ = std::max(1u, std::min(16u, std::thread::hardware_concurrency() / 2));
    bool lm_cache_ = true;      // GDL_SCENE_LIGHTMAP_CACHE=0: no content cache, one thread (as before round 6; for comparison)
    static constexpr size_t content_limit = 30000;     // entry-count sanity cap only (map size); the real bound is content_budget_ bytes
    std::atomic<uint64_t> content_hits_{0}, content_built_{0};
    std::atomic<uint64_t> prewarmed_{0};
    std::vector<std::shared_ptr<void>> garbage_;      // under queue_mutex_
    double w_read_ms_ = 0, w_create_ms_ = 0, w_mesh_ms_ = 0, w_lightmap_ms_ = 0;     // preparation thread: time spent, for the slow-capture log
    uint64_t w_built_ = 0, w_meshes_built_ = 0, w_lightmaps_built_ = 0;
    uint32_t w_last_state_ = 0, w_last_models_ = 0, w_last_level_ = 0, w_last_realm_ = 0;
    uint64_t w_camera_round_ = 0, camera_round_ = 0; // preparation thread and presenter respectively
    uint64_t w_last_model_sig_ = 0;
    // The model every slot held when it was last seen loaded since the last flush (name hash, base; 0, 0: never).
    struct ModelId { uint64_t name = 0; uint32_t base = 0; bool hero = false; bool operator==(const ModelId& o) const { return name == o.name && base == o.base; } };
    std::array<ModelId, 256> w_model_ids_{};
    uint32_t w_forgotten_textures_ = 0, w_forgotten_meshes_ = 0;   // dropped slot by slot since the last flush (their descriptors and vertices stay until it)
    const bool model_flush_always_ = env_number("GDL_SCENE_MODEL_FLUSH", 0) != 0;    // 1: the earlier behaviour (A/B)
    const bool model_log_ = scene_getenv("GDL_SCENE_MODEL_LOG") != nullptr;
    static ModelId model_id(const GuestRam& s, uint32_t m, std::string* text = nullptr) {
        ModelId id;
        const uint32_t name = 0x80244F40u + m * 0x30u;      // G_MODEL_NAMES (scene_geometry.cpp)
        if (s.ok(0x80247F30u + 4 * m)) id.base = s.u32(0x80247F30u + 4 * m);   // G_MODEL_BASE
        if (!id.base || !s.ok(name, 0x30)) return ModelId{};
        static const char players[] = "players/";
        uint64_t h = 1469598103934665603ull;
        id.hero = true;
        for (uint32_t i = 0; i < 0x30; ++i) {
            const uint8_t c = s.u8(name + i);
            if (i < 8 && c != uint8_t(players[i])) id.hero = false;
            if (!c) break;
            h = (h ^ c) * 1099511628211ull; if (text) text->push_back(char(c));
        }
        id.name = h;
        return id;
    }
    void remember_models(const GuestRam& s, uint32_t count, bool restart) {
        for (uint32_t m = 0; m < w_model_ids_.size(); ++m) {
            const ModelId id = m < count ? model_id(s, m) : ModelId{};
            if (restart || id.base) w_model_ids_[m] = id;
        }
        if (restart) w_forgotten_textures_ = w_forgotten_meshes_ = 0;
    }
    // The slots that have been seen since the last flush and hold another model now: their cached pieces are stale. An
    // emptied slot keeps what was remembered (nothing draws it, and the same model coming back finds its pieces).
    // Returns true when everything must be flushed instead: a slot other than a hero's ("players/...": the hero, its
    // effects and the hero-select figure, loaded in place over each other whenever a player is defeated, continues or
    // joins) changed outside a level load, or too much has been dropped slot by slot already (the renderer frees
    // descriptors and static vertices only in a flush). 8027baa21 had dropped the non-hero rule, so the attract fly-overs
    // (worlds loaded in the 0x8xxx states, never 0x400D) and the hub after character select replaced whole worlds slot by
    // slot: the renderer's texture-id state (water, lava, world sound kinds) stayed with the next world's ids and the
    // replaced textures' descriptors were never reclaimed (2026-12-17, c_source-1 / s_transitions-9). In a level load the
    // load's own flush came first, so its slots are forgotten, not flushed again (the hitch at the first frame of play the
    // commit removed stays removed).
    bool models_changed(const GuestRam& s, uint32_t count, std::vector<uint32_t>& slots, bool loading) {
        bool all = model_flush_always_;
        for (uint32_t m = 0; m < w_model_ids_.size(); ++m) {
            std::string text;
            const ModelId id = m < count ? model_id(s, m, model_log_ ? &text : nullptr) : ModelId{};
            const ModelId& was = w_model_ids_[m];
            if (id == was) continue;
            const bool stale = id.base && was.base;
            if (model_log_)
                std::fprintf(stderr, "SCENE MODELS: slot %u %s: now '%s' base %08X, was base %08X (name %s)\n", m,
                             !id.base ? "emptied" : !was.base ? "new" : "replaced", text.c_str(), id.base, was.base, id.name == was.name ? "same" : "other");
            if (!stale) continue;
            if (!loading && (!id.hero || !was.hero)) all = true;
            slots.push_back(m);
        }
        if (w_forgotten_textures_ > 4000 || w_forgotten_meshes_ > 3000) all = all || !slots.empty();
        if (model_log_ && (all || !slots.empty())) std::fprintf(stderr, "SCENE MODELS: %s\n", all ? "flush" : "those slots dropped, caches kept");
        if (!all) remember_models(s, count, false);
        return all;
    }
    // Preparation thread: what was prepared for these model slots is prepared again (the renderer replaces its pieces
    // as they are adopted: SceneRenderer::adopt_texture / adopt_mesh).
    void forget_slots(const std::vector<uint32_t>& slots) {
        const auto in = [&](uint32_t m) { return std::find(slots.begin(), slots.end(), m) != slots.end(); };
        for (auto it = w_meshes_.begin(); it != w_meshes_.end();) if (in(it->second.model)) { it = w_meshes_.erase(it); ++w_forgotten_meshes_; } else ++it;
        for (auto it = w_textures_.begin(); it != w_textures_.end();) if (in(*it >> 16)) { it = w_textures_.erase(it); ++w_forgotten_textures_; } else ++it;
        // light maps hold descriptors too (a level has 1,800-3,700): counted with the textures for the flush guard
        for (auto it = w_lightmaps_.begin(); it != w_lightmaps_.end();) if (in(static_cast<uint32_t>(*it >> 32))) { it = w_lightmaps_.erase(it); ++w_forgotten_textures_; } else ++it;
        w_tex_pending_.erase(std::remove_if(w_tex_pending_.begin(), w_tex_pending_.end(), [&](const PendingTex& t) { return in(t.out.lightmap ? t.out.model : t.out.tid >> 16); }), w_tex_pending_.end());
        w_lm_pending_.erase(std::remove_if(w_lm_pending_.begin(), w_lm_pending_.end(), [&](const gdl::scene::LightMapDesc& d) { return in(d.model); }), w_lm_pending_.end());
        if (w_tsrc_) { w_tsrc_->reset(); w_prewarm_tsrc_->reset(); }
        // Only clear prewarm_.done for the forgotten slots so already-warmed models are not rescanned.
        for (uint32_t m : slots) {
            if (m < prewarm_.done[0].size()) prewarm_.done[0][m] = 0;
            if (m < prewarm_.done[1].size()) prewarm_.done[1][m] = 0;
        }
        prewarm_.tids.erase(std::remove_if(prewarm_.tids.begin(), prewarm_.tids.end(), [&](uint32_t tid) { return in(tid >> 16); }), prewarm_.tids.end());
        prewarm_.lightmaps.erase(std::remove_if(prewarm_.lightmaps.begin(), prewarm_.lightmaps.end(), [&](const gdl::scene::LightMapDesc& d) { return in(d.model); }), prewarm_.lightmaps.end());
        prewarm_.stage = prewarm_.model = prewarm_.index = prewarm_.lod = 0;
        prewarm_.key = 0;
        prewarm_.active = prewarm_enabled_ && prepare_;
    }
    bool w_have_last_ = false;
    // presenter thread
    std::unique_ptr<Item> last_item_;
    const uint8_t* ram_ = nullptr;
    std::string disk_path_;
#ifdef _WIN32
    DiskHandle disk_file_;        // declared before disk_: closed after it (disk_ reads through this handle)
#endif
    std::shared_ptr<const gdl::FsysDisk> disk_;
    std::unique_ptr<gdl::scene::FsysFileSource> files_;
    std::unique_ptr<LockedFiles> locked_files_;
    std::unique_ptr<gdl::scene::TextureSource> textures_;
    std::shared_ptr<gdl::scene_render::SceneRenderer> renderer_;
    std::unique_ptr<gdl::scene_render::SceneDriver> driver_;
    bool split_culled_ = false;   // split screen on (gdl_splitscreen, switched at run time): culled objects are captured too
    int split_count_ = 0; bool split_last_ = false, shared_hud_ = false, split_layout_changed_ = false; uint64_t split_layout_sig_ = 0;
    gdl::scene_render::split::Pane split_panes_[4];
    ID3D12Resource* colour_ = nullptr; ID3D12Resource* motion_ = nullptr; ID3D12Resource* depth_ = nullptr; ID3D12Resource* layer_ = nullptr; ID3D12Resource* mask_ = nullptr;
    bool jitter_ = false; uint32_t region_w_ = 0, region_h_ = 0, jitter_phases_ = 0;
    enum class HudStyle { highres, original, in_picture };
    HudStyle hud_style_ = HudStyle::highres;
    bool hud_integer_ = false, hud_nearest_ = false;
    float layer_aspect_ = 0.0f;
    uint32_t layer_width_ = 0, layer_height_ = 0;
    ID3D12DescriptorHeap* rtv_ = nullptr; ID3D12DescriptorHeap* dsv_ = nullptr;
    UINT rtv_size_ = 0;
    uint32_t width_ = 0, height_ = 0;
    unsigned msaa_ = 4;
    float aspect_ = 4.0f / 3.0f, render_aspect_ = 4.0f / 3.0f, latency_fields_ = 0;
    std::atomic<float> cull_margin_{1.15f};
    std::atomic<bool> wide_{false};
    // Ray-traced world geometry (docs/raytracing.md section 11): while ray tracing is on and GDL_SCENE_RT_WORLD is not off, the
    // capture also records the culled objects (include_culled) and the preparation thread collects those within this radius
    // (0 = off) into the frame's rt_world; their meshes and textures are prepared like the drawn ones.
    std::atomic<float> rt_world_radius_{0.0f};
    std::atomic<bool> retain_hidden_world_{false};
    std::atomic<uint32_t> rt_world_max_{1536};
    int rt_world_mode_ = 1;
    float rt_world_view_radius_ = 140.0f;
    void update_rt_world() {
        const auto on = [](const char* v) {
            if (!v || !*v) return false;
            std::string s(v);
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return !(s == "off" || s == "0" || s == "false" || s == "none");
        };
        // path tracing alone also builds a ray-traced scene (the renderer creates it for any of the three), and needs
        // the world geometry as much as the other two
        const bool rt = on(scene_getenv("GDL_SCENE_RT")) || on(scene_getenv("GDL_SCENE_RT_GI")) || on(scene_getenv("GDL_SCENE_PT"));
        const bool weather_cover = env_number("GDL_SCENE_EXACT565", 0) == 0 &&
            gdl::scene_render::weather::parse_level(-1, scene_getenv("GDL_SCENE_WEATHER")) > 0;
        const char* heroes = scene_getenv("GDL_HD_HEROES");      // an enhanced hero needs its whole rig at the screen edge too
        retain_hidden_world_.store(weather_cover || on(scene_getenv("GDL_SCENE_WATER_QUALITY")) ||
                                   (env_number("GDL_SCENE_EXACT565", 0) == 0 && (!heroes || !*heroes || (std::strcmp(heroes, "arcade") != 0 && on(heroes)))));
        rt_world_mode_ = gdl::scene_render::rt_world_parse(scene_getenv("GDL_SCENE_RT_WORLD"));
        if (rt_world_mode_ < 0) rt_world_mode_ = 1;
        rt_world_view_radius_ = 140.0f;
        if (const char* r = scene_getenv("GDL_SCENE_RT_WORLD_RADIUS")) { const float v = std::strtof(r, nullptr); if (v >= 20.0f && v <= 5000.0f) rt_world_view_radius_ = v; }
        rt_world_max_.store(rt_world_mode_ == 2 ? 4096u : 1536u);
        rt_world_radius_.store(rt && rt_world_mode_ > 0 ? (rt_world_mode_ == 2 ? 1e9f : gdl::scene_render::rt_world_collect_radius(rt_world_view_radius_)) : 0.0f);
        // draw distance (scene_draw_distance.h): extended / max cull the captured node tree on this side at any aspect
        draw_distance_.store(gdl::scene_render::draw_distance_parse(scene_getenv("GDL_SCENE_DRAW_DISTANCE")) > 0 ?
                             gdl::scene_render::draw_distance_parse(scene_getenv("GDL_SCENE_DRAW_DISTANCE")) : 0);
        update_include_culled();
    }
    std::atomic<int> draw_distance_{0};
    bool prepare_ = true, flushed_since_shown_ = false;
    double flush_fallback_ms_ = env_number("GDL_SCENE_FLUSH_FALLBACK_MS", 24.0);   // 0 = off (the old behaviour: hold the old scene)
    uint64_t flush_fallbacks_ = 0;
    std::optional<gdl::scene_render::DisplayedFrame> reused_frame_;
    bool interpolate_ = true, failed_ = false, sampled_ = false, pending_submit_ = false;
    gdl::gpu::FieldClock clock_{field_hz};        // guest fields against host time (take(), frame())
    uint32_t last_clock_vbl_ = 0;
    double capture_interval_ = 2.0;               // fields between the last two captures (the driver's latency)
    gdl::gpu::LatencyServo servo_;                // extra latency against held frames (frame())
    bool servo_on_ = true, budget_env_set_ = false, rate_clock_ = true, have_ema_clock_ = false;
    double ema_offset_ = 0;                       // GDL_SCENE_RATE_CLOCK=0 only
    double budget_ms_ = 0, budget_target_ms_ = 0, budget_override_ms_ = -1;   // latency budget (see take())
    uint64_t a_published_at_capture_ = 0, system_swaps_at_capture_ = 0, swaps_at_capture_ = 0;
    Clock::time_point created_ = Clock::now();
    double stats_from_ = 0, stats_to_ = 1e30, first_ = -1, last_ = 0;
    uint64_t captures_ = 0, captures_dropped_ = 0, flushes_ = 0, creations_ = 0, built_on_presenter_ = 0;
    uint64_t frames_ = 0, distinct_ = 0, interpolated_ = 0, cuts_ = 0, fallback_ = 0, held_ = 0;
    double gpu_sum_ = 0, gpu_max_ = 0, cpu_sum_ = 0, cpu_max_ = 0, prep_sum_ = 0, prep_max_ = 0, age_sum_ = 0, age_max_ = 0;
};

std::atomic<LiveSceneSource*> g_live_source{nullptr};     // written by the thread that starts the source, read by the guest / UI / menu threads
}
// For runtime/widescreen_gameplay.cpp (ws_widescreen, weak reference there): the aspect of the 3D view the scene
// source draws, GDL_SCENE_ASPECT=window resolved; 0 while there is no scene source or before its first frame.
extern "C" float gdl_scene_view_aspect(void) {
    const LiveSceneSource* s = g_live_source.load(std::memory_order_acquire);
    return s ? s->view_aspect() : 0.0f;
}
// For runtime/widescreen_gameplay.cpp: a setting's latest applied value (menu Apply), else the startup environment.
extern "C" const char* gdl_scene_setting(const char* name) { return scene_getenv(name); }
namespace {
struct Register {
    std::unique_ptr<LiveSceneSource> source;
    Register() {
        const char* v = scene_getenv("GDL_SCENE_SOURCE");
        if (v && *v && std::string(v) != "0") source = std::make_unique<LiveSceneSource>();
    }
};
}

namespace {
// Diagnostic, headless (docs/gpu_live.md "Round 6"): GDL_SCENE_OFFSCREEN=WxH creates an offscreen presenter
// (no window, no swap chain, back buffers are textures) so that a headless run exercises source B and the
// source A fallback exactly as a window would; GDL_SCENE_SHOTS=DIR@from:to:step writes the presented back
// buffer to DIR/shot_<seconds>.ppm at those host seconds after the start. Nothing here runs without the variable.
struct OffscreenDiagnostic;
std::atomic<OffscreenDiagnostic*> g_offscreen_diagnostic{nullptr};
struct OffscreenDiagnostic {
    std::thread thread;
    std::atomic<bool> stop{false};
    std::unique_ptr<gdl::gpu::Presenter> presenter;
    bool finished = false;
    ~OffscreenDiagnostic() { finish(); }
    // Stops the presenter thread and removes the stages. Also run from std::atexit (registered once the
    // shared GPU context exists, so before that context's static destructor): the presenter must stop
    // before Streamline and the device go away, or the last frames evaluate against a shut-down Streamline.
    void finish() {
        if (finished) return;
        finished = true;
        stop.store(true);
        if (thread.joinable()) thread.join();
        if (presenter && scene_getenv("GDL_PRESENT_LOG")) {
            const auto s = presenter->statistics();
            std::fprintf(stderr, "OFFSCREEN PRESENTER: presents=%llu new_images=%llu %s\n", (unsigned long long)s.presents, (unsigned long long)s.new_images, s.swap_chain.c_str());
        }
        presenter.reset();
        if (stages && gdl::gpu::remove_presenter_stages) gdl::gpu::remove_presenter_stages();
#ifdef _WIN32
        if (hidden_window) DestroyWindow(static_cast<HWND>(hidden_window));
#endif
    }
    bool stages = false;
    void* hidden_window = nullptr;
    // GDL_PREVIEW_JOB=TASKS (runtime/ui/option_previews.h starts this run): the option preview director takes over the
    // presenter thread; when it is finished the process ends at once (exit 0 done, 3 cancelled, 4 level not reached, 5
    // bad task file) without static destruction (lesson: offscreen runs can crash in it), its results are on disk.
    void run_preview_job(const char* path) {
        namespace pc = gdl::gpu::preview_capture;
        std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        pc::Tasks tasks; std::string error;
        if (!pc::parse_tasks(text, tasks, &error)) { std::fprintf(stderr, "preview job %s: %s\n", path, error.c_str()); std::fflush(nullptr); std::_Exit(5); }
        pc::Hooks h;
        h.capture = [this](const std::string& ppm) { return presenter->capture_back_buffer(ppm, 2000); };
        h.creations = [] { return g_creations.load(); };
        h.rebuilding = [] { return g_rebuilding.load(); };
        h.last_result = [] { return g_last_result.load(); };
        h.capture_state = [](uint32_t& state, uint32_t& vbl, uint64_t& captures) {
            captures = g_take_count.load(std::memory_order_acquire);
            state = g_take_state.load(std::memory_order_relaxed); vbl = g_take_vbl.load(std::memory_order_relaxed);
        };
        h.apply = [](const pc::Variables& v) { gdl::gpu::scene_source_apply(v); };
        h.pause = [](bool on) { g_preview_pause.store(on); };
        h.stopping = [this] { return stop.load(); };
        h.ray_tracing = [](std::string* reason) { return gdl::gpu::scene_source_ray_tracing(reason); };
        h.sleep = [](double s) { std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(s * 1e6))); };
        const auto t0 = Clock::now();
        h.now = [t0] { return std::chrono::duration<double>(Clock::now() - t0).count(); };
        const pc::Result r = pc::run(tasks, h);
        std::fprintf(stderr, "preview job %s: result %d\n", tasks.scene.c_str(), static_cast<int>(r));
        if (r == pc::Result::stopped) return;
        std::fflush(nullptr);
        std::_Exit(r == pc::Result::done ? 0 : r == pc::Result::cancelled ? 3 : 4);
    }
    void start(const char* size) {
        thread = std::thread([this, size = std::string(size)] {
            unsigned w = 1280, h = 960;
            std::sscanf(size.c_str(), "%ux%u", &w, &h);
            const gdl::gpu::PresenterApi* api = nullptr;
            const auto t0 = Clock::now();
            while (!stop.load() && !(api = gdl::gpu::presenter_api.load())) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (!api) return;
            gdl::gpu::PresenterCreate c; c.offscreen = true; c.width = w; c.height = h;
            c.options.sync = gdl::gpu::SyncMode::immediate; c.options.frame_cap = static_cast<unsigned>(env_number("GDL_SCENE_OFFSCREEN_HZ", 120));
            // Widescreen round: GDL_SCENE_OFFSCREEN_INTEGER=1 (the presenter's integer scaling, as the settings
            // integer_scaling=1 gives a window) and GDL_SCENE_OFFSCREEN_STAGES=1 (register the upscaler / CRT stages
            // from GDL_CRT etc., as platform.cpp does for a window) so the headless picture matches a window's.
            c.options.integer_scaling = env_number("GDL_SCENE_OFFSCREEN_INTEGER", 0) != 0;
            if (env_number("GDL_SCENE_OFFSCREEN_STAGES", 0) != 0 && gdl::gpu::install_presenter_stages) {
                gdl::gpu::install_presenter_stages();
                stages = true;
            }
#ifdef _WIN32
            // GDL_SCENE_OFFSCREEN_HIDDEN_WINDOW=1 (R8, docs/pc_front_end.md "Upscalers"): a real flip-model swap chain
            // on a window that is never shown (WS_POPUP without WS_VISIBLE, no activation, off screen), so that
            // NVIDIA Streamline sees real Present calls (its DLSS bookkeeping runs in presentCommon). Nothing
            // appears on the screen; the run asserts that the window stays invisible.
            if (env_number("GDL_SCENE_OFFSCREEN_HIDDEN_WINDOW", 0) != 0) {
                HWND w0 = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"GDL hidden presenter", WS_POPUP,
                                          -32000, -32000, static_cast<int>(w), static_cast<int>(h), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                if (w0) { hidden_window = w0; c.offscreen = false; c.hwnd = w0; }
                else std::fprintf(stderr, "hidden presenter window unavailable (error %lu); offscreen textures used\n", GetLastError());
            }
#endif
            std::string error;
            presenter = api->create(c, &error);
            if (!presenter) { std::fprintf(stderr, "offscreen presenter unavailable (%s)\n", error.c_str()); return; }
            g_offscreen_diagnostic.store(this);
            std::atexit([] { if (OffscreenDiagnostic* d = g_offscreen_diagnostic.exchange(nullptr)) d->finish(); });
#ifdef _WIN32
            if (hidden_window && scene_getenv("GDL_PRESENT_LOG"))
                std::fprintf(stderr, "OFFSCREEN PRESENTER: hidden window swap chain (visible=%d, foreground=%d)\n",
                             IsWindowVisible(static_cast<HWND>(hidden_window)) ? 1 : 0, GetForegroundWindow() == static_cast<HWND>(hidden_window) ? 1 : 0);
#endif
            if (const char* job = scene_getenv("GDL_PREVIEW_JOB"); job && *job) { run_preview_job(job); return; }
            std::string dir; double from = 0, to = -1, step = 1;
            if (const char* s = scene_getenv("GDL_SCENE_SHOTS")) {
                const std::string v(s); const auto at = v.rfind('@');
                if (at != std::string::npos) { dir = v.substr(0, at); std::sscanf(v.c_str() + at + 1, "%lf:%lf:%lf", &from, &to, &step); }
            }
            // GDL_SCENE_PAIRS=DIR@from:to:step[:burst] (colour parity, docs/gpu_live.md "Round 7"): at those host
            // seconds, `burst` times: one frame forced to source A, then one frame of source B, each saved as
            // DIR/pair_<seconds>_<k>_<A|B>_r<code>_v<field counter of the capture shown by B last>.ppm.
            std::string pdir; double pfrom = 0, pto = -1, pstep = 1, pburst = 3;
            if (const char* s = scene_getenv("GDL_SCENE_PAIRS")) {
                const std::string v(s); const auto at = v.rfind('@');
                if (at != std::string::npos) { pdir = v.substr(0, at); std::sscanf(v.c_str() + at + 1, "%lf:%lf:%lf:%lf", &pfrom, &pto, &pstep, &pburst); }
            }
            double pnext = pfrom;
            // GDL_SCENE_APPLY_SCRIPT="SECONDS:KEY=VALUE;KEY=VALUE|SECONDS:..." (headless check of the menu's Apply path): at
            // those seconds the variables go through scene_source_apply as the menu's Apply sends them, and the log
            // line says whether the renderer was recreated (the creation count before and after, waited for up to 3 s).
            struct ApplyStep { double at; std::string text; std::vector<std::pair<std::string, std::string>> variables; };
            std::vector<ApplyStep> apply_script;
            if (const char* s = scene_getenv("GDL_SCENE_APPLY_SCRIPT")) {
                const std::string all(s);
                for (size_t pos = 0; pos < all.size();) {
                    const size_t end = std::min(all.find('|', pos), all.size()), colon = all.find(':', pos);
                    if (colon < end) {
                        ApplyStep entry{std::strtod(all.substr(pos, colon - pos).c_str(), nullptr), all.substr(colon + 1, end - colon - 1), {}};
                        for (size_t q = 0; q < entry.text.size();) {
                            const size_t stop_at = std::min(entry.text.find(';', q), entry.text.size()), eq = entry.text.find('=', q);
                            if (eq < stop_at) entry.variables.emplace_back(entry.text.substr(q, eq - q), entry.text.substr(eq + 1, stop_at - eq - 1));
                            q = stop_at + 1;
                        }
                        apply_script.push_back(std::move(entry));
                    }
                    pos = end + 1;
                }
            }
            size_t apply_next = 0;
            // GDL_SCENE_SHOTS_SWITCH=N (round 8, with GDL_SCENE_SHOTS=DIR@...): also N consecutive presented frames
            // from each change between source B (codes 0, 5) and source A, named like the shots plus _sN_k.
            const int switch_frames = static_cast<int>(env_number("GDL_SCENE_SHOTS_SWITCH", 0));
            int last_class = -1, switch_count = 0;
            for (double next = from; !stop.load();) {
                const double now = std::chrono::duration<double>(Clock::now() - t0).count();
                if (switch_frames > 0 && !dir.empty()) {
                    const unsigned r = g_last_result.load();
                    const int cls = (r == 0 || r == 5) ? 1 : (r >= 1 && r <= 4) ? 0 : -1;
                    if (cls >= 0 && last_class >= 0 && cls != last_class) {
                        ++switch_count;
                        for (int k = 0; k < switch_frames && !stop.load(); ++k) {
                            const std::string tmp = dir + "/switch_tmp.ppm";
                            if (presenter->capture_back_buffer(tmp, 2000)) {
                                char name[112]; std::snprintf(name, sizeof name, "/shot_%011.3f_r%u_s%d_%02d.ppm", seconds_of(Clock::now()), g_last_result.load(), switch_count, k);
                                std::error_code ec; std::filesystem::rename(tmp, dir + name, ec);
                            }
                        }
                    }
                    if (cls >= 0) last_class = cls;
                }
                if (apply_next < apply_script.size() && now >= apply_script[apply_next].at) {
                    const ApplyStep& entry = apply_script[apply_next++];
                    const uint64_t before = g_creations.load();
                    gdl::gpu::scene_source_apply(entry.variables);
                    for (int k = 0; k < 300 && !stop.load() && g_creations.load() == before; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    std::fprintf(stderr, "APPLY SCRIPT at %.1f s: %s -> renderer creations %llu -> %llu\n", now, entry.text.c_str(),
                                 (unsigned long long)before, (unsigned long long)g_creations.load());
                    continue;
                }
                if (!pdir.empty() && pstep > 0 && pnext <= pto && now >= pnext) {
                    const double stamp = now;
                    for (int k = 0; k < int(pburst) && !stop.load(); ++k) {
                        for (int which = 0; which < 2; ++which) {
                            g_force_a.store(which == 0);
                            if (which == 0) gdl::gpu::picture::b_suppresses_a.store(false, std::memory_order_release);
                            const std::string tmp = pdir + "/pair_tmp.ppm";
                            if (presenter->capture_back_buffer(tmp, 2000)) {
                                char name[128]; std::snprintf(name, sizeof name, "/pair_%08.3f_%d_%c_r%u_v%u.ppm", stamp, k, which ? 'B' : 'A', g_last_result.load(), g_last_cap_vbl.load());
                                std::error_code ec; std::filesystem::rename(tmp, pdir + name, ec);
                            }
                        }
                    }
                    g_force_a.store(false);
                    while (pnext <= now) pnext += pstep;
                    continue;
                }
                if (!dir.empty() && step > 0 && next <= to && now >= next) {
                    // named by host steady-clock seconds (the clock of the t0 column of GDL_SCENE_TRACE) and the
                    // source of the frame drawn just before (0 source B, 5 source B held, 1-4 source A, trace codes)
                    const std::string tmp = dir + "/shot_tmp.ppm";
                    if (presenter->capture_back_buffer(tmp, 2000)) {
                        char name[96]; std::snprintf(name, sizeof name, "/shot_%011.3f_r%u.ppm", seconds_of(Clock::now()), g_last_result.load());
                        std::error_code ec; std::filesystem::rename(tmp, dir + name, ec);
                    }
                    while (next <= now) next += step;
                    continue;
                }
#ifdef _WIN32
                if (hidden_window) { MSG m; while (PeekMessageW(&m, static_cast<HWND>(hidden_window), 0, 0, PM_REMOVE)) DispatchMessageW(&m); }
#endif
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
#ifdef _WIN32
            if (hidden_window && scene_getenv("GDL_PRESENT_LOG"))
                std::fprintf(stderr, "OFFSCREEN PRESENTER: hidden window still invisible at the end: %d\n", IsWindowVisible(static_cast<HWND>(hidden_window)) ? 0 : 1);
#endif
        });
    }
};
}

namespace gdl::gpu {
// Called by main.cpp after the settings have been turned into GDL_SCENE_* / GDL_HUD_* variables
// (a static object would read them before main() runs). Does nothing unless GDL_SCENE_SOURCE is set.
void install_device_provider_early() __attribute__((weak));
void start_scene_source() {
    // the upscaler's device provider (Streamline) must be installed before the first shared_context()
    if (install_device_provider_early) install_device_provider_early();
    static Register registration;
    (void)registration;
    g_live_source.store(registration.source.get(), std::memory_order_release);
    // after the source, so that it is destroyed first (its thread calls the source)
    static std::unique_ptr<OffscreenDiagnostic> offscreen = [] {
        std::unique_ptr<OffscreenDiagnostic> d;
        const char* v = scene_getenv("GDL_SCENE_OFFSCREEN");
        if (v && *v) { d = std::make_unique<OffscreenDiagnostic>(); d->start(v); }   // also with the scene source off: the stock picture (source A) on the same presenter a window uses
        return d;
    }();
}
void stop_offscreen_presenter() {
    if (OffscreenDiagnostic* d = g_offscreen_diagnostic.exchange(nullptr)) d->finish();
}
void set_scene_pacing_pressure(bool late) { g_pacing_pressure.store(late, std::memory_order_relaxed); }

bool scene_preview_pause_requested() { return g_preview_pause.load(std::memory_order_relaxed); }

int scene_source_ray_tracing(std::string* reason) {
    const int state = g_rt_support.load(std::memory_order_acquire);
    if (state == 0 && reason) { std::lock_guard lock(g_rt_mutex); *reason = g_rt_reason; }
    return state;
}

bool scene_source_rebuilding() { return g_rebuilding.load(std::memory_order_relaxed); }
bool scene_source_frame_stats(double* gpu_ms, uint64_t* vram_used, uint64_t* vram_budget) {
    const double ms = g_recent_gpu_ms.load(std::memory_order_relaxed);
    if (gpu_ms) *gpu_ms = ms;
    if (vram_used) *vram_used = 0;
    if (vram_budget) *vram_budget = 0;
    if (ms <= 0 || g_creations.load(std::memory_order_relaxed) == 0) return false;   // no renderer has drawn yet
    if (vram_used || vram_budget) {
        gdl::gpu::GpuContext& context = gdl::gpu::shared_context();
        IDXGIAdapter3* adapter = nullptr;
        if (context.adapter && SUCCEEDED(context.adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&adapter)))) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                if (vram_used) *vram_used = info.CurrentUsage;
                if (vram_budget) *vram_budget = info.Budget;
            }
            adapter->Release();
        }
    }
    return true;
}

void scene_source_board_reset() { g_first_capture.store(g_next_capture.load(std::memory_order_relaxed), std::memory_order_release); }
void scene_source_set_title_camera(bool shown) { g_title_camera_shown.store(shown, std::memory_order_relaxed); }   // [title camera]

void scene_source_apply(const std::vector<std::pair<std::string, std::string>>& variables) {
    for (const auto& v : variables)       // [title camera] live: read by the presenter thread at the next frame
        if (v.first == "GDL_SCENE_TITLE_CAMERA") g_title_camera_setting.store(title_camera_value(v.second.c_str()), std::memory_order_relaxed);
    bool recreate = false;
    for (const auto& v : variables) {
        if (v.first != "GDL_SCENE_ANISO") continue;
        const char* old = scene_getenv("GDL_SCENE_ANISO");
        const char* cur = (old && *old) ? old : "1";
        if (v.second != cur) {
            scene_putenv("GDL_SCENE_ANISO", v.second.c_str());
            recreate = true;
        }
        break;
    }
    for (const auto& v : variables)       // cloth & hair physics: read live by the renderer at every hero animation
        if (v.first == "GDL_SCENE_HERO_PHYSICS") {
            scene_putenv("GDL_SCENE_HERO_PHYSICS", v.second);
            gdl::scene_render::herophys::g_on.store(gdl::scene_render::herophys::on_of(v.second.c_str()), std::memory_order_relaxed);
        }
    for (const auto& v : variables)       // widescreen gameplay: read live by runtime/widescreen_gameplay.cpp
        if (v.first == "GDL_WIDE_ACTIVATION") scene_putenv("GDL_WIDE_ACTIVATION", v.second);
    for (const auto& v : variables) {
        if (v.first != "GDL_SCENE_SOURCE") continue;
        scene_putenv("GDL_SCENE_SOURCE", v.second.c_str());
        if (v.second != "0") start_scene_source();
        if (LiveSceneSource* s = g_live_source.load(std::memory_order_acquire)) s->request_enabled(v.second != "0");
        break;
    }
    std::string style, scale, filter;
    std::string internal, aspect, msaa, interpolate, latency, margin;
    for (const auto& v : variables) {
        if (v.first == "GDL_HUD_STYLE") style = v.second;
        else if (v.first == "GDL_HUD_SCALE") scale = v.second;
        else if (v.first == "GDL_HUD_FILTER") filter = v.second;
        else if (v.first == "GDL_RENDER_SCALE" || v.first == "GDL_SCENE_INTERNAL") internal = v.second;
        else if (v.first == "GDL_SCENE_ASPECT") aspect = v.second;
        else if (v.first == "GDL_SCENE_MSAA") msaa = v.second;
        else if (v.first == "GDL_SCENE_INTERPOLATE") interpolate = v.second;
        else if (v.first == "GDL_SCENE_LATENCY") latency = v.second;
        else if (v.first == "GDL_SCENE_CULL_MARGIN") margin = v.second;
    }
    if (LiveSceneSource* s = g_live_source.load(std::memory_order_acquire)) {
        if (!internal.empty() || !aspect.empty() || !msaa.empty() ||
            !interpolate.empty() || !latency.empty() || !margin.empty()) {
            for (const auto& v : variables) {
                if (v.first == "GDL_RENDER_SCALE" || v.first == "GDL_SCENE_INTERNAL" ||
                    v.first == "GDL_SCENE_ASPECT" || v.first == "GDL_SCENE_MSAA" ||
                    v.first == "GDL_SCENE_INTERPOLATE" || v.first == "GDL_SCENE_LATENCY" ||
                    v.first == "GDL_SCENE_CULL_MARGIN")
                    scene_putenv(v.first.c_str(), v.second.c_str());
            }
            s->request_scene(internal, aspect, msaa, interpolate, latency, margin);
        }
    }
    if (LiveSceneSource* s = g_live_source.load(std::memory_order_acquire)) s->request_hud(style, scale, filter);
    const char* current_rt = scene_getenv("GDL_SCENE_RT");
    std::string rt_level = current_rt ? current_rt : "off";
    std::string rt_gi, rt_volumetrics, rt_dof, rt_particles;
    std::string materials, pbr_textures, transparency, environment, geometry, adaptive, gore, enhancements;
    std::vector<std::pair<std::string, std::string>> recreate_options;
    bool scene_options_supplied = false;
    for (const auto& v : variables) {
        if (is_recreate_option(v.first)) { recreate_options.emplace_back(v.first, v.second); scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_RT") { rt_level = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_RT_GI") { rt_gi = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_VOLUMETRICS") { rt_volumetrics = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_DOF") { rt_dof = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_PARTICLES") { rt_particles = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_MATERIALS") { materials = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_PBR_TEXTURES") { pbr_textures = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_TRANSPARENCY") { transparency = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_ENVIRONMENT") { environment = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_GEOMETRY") { geometry = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_ADAPTIVE") { adaptive = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_ENHANCEMENTS") { enhancements = v.second; scene_options_supplied = true; }
        else if (v.first == "GDL_SCENE_GORE") { gore = v.second; scene_options_supplied = true; }
    }
    if (scene_options_supplied) if (LiveSceneSource* s = g_live_source.load(std::memory_order_acquire))
        s->request_rt(rt_level, rt_gi, rt_volumetrics, rt_dof, rt_particles,
                      materials, pbr_textures, transparency, environment, geometry, adaptive, gore, enhancements, recreate_options);
    if (recreate) if (LiveSceneSource* s = g_live_source.load(std::memory_order_acquire)) s->request_recreate();
}
}
namespace {
// Scripted runs set GDL_SCENE_SOURCE in the environment and nothing in the settings; main.cpp only
// calls start_scene_source() when the settings ask for the scene source. start_scene_source() is idempotent.
struct EarlyStart {
    EarlyStart() {
        const char* v = scene_getenv("GDL_SCENE_SOURCE");
        if (v && *v && std::string(v) != "0") gdl::gpu::start_scene_source();
    }
} g_early_start;
}
namespace gdl::gpu {
void set_scene_disk_path(const char* path) {
    std::lock_guard lock(g_disk_mutex);
    g_disk_path = path ? path : "";
}
}
