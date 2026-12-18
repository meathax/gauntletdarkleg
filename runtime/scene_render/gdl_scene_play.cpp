// gdl_scene_play: replays a recorded scene stream (GDL_SCENE_RECORD) through SceneDriver at a
// display rate, off-screen, and measures the display-rate path.
//
//   gdl_scene_play STREAM [--rate HZ] [--field-hz HZ] [--no-interp] [--snap] [--latency FIELDS] [--gap-fields N]
//        [--render FROM:TO --disk IMG] [--size WxH] [--aspect W:H] [--msaa N] [--aniso N] [--wide-cull] [--fill-band] [--margin F]
//        [--compare] [--threshold LEVELS] [--min-pixels N] [--frames PREFIX] [--frames-max N] [--log FILE]
//        [--export PREFIX] [--jitter] [--upscale-ratio F] [--smooth-smoke]
//        [--present-time] [--steps FROM:TO] [--hash-log FILE] [--rt off|low|medium|high|ultra]
//        [--rt-gi off|low|medium|high] [--rt-debug N] [--rt-world off|nearby|full] [--rt-world-radius UNITS] [--rt-world-stream]
// --rt: ray-traced direct lighting level (docs/raytracing.md); --rt-gi independently selects indirect GI.
// --rt-debug 1..4 shows shadow / occlusion / bounce / factor.
// --rt-world: ray-traced world geometry (docs/raytracing.md section 11); the node tree of every RAM key frame of the stream
// supplies the objects the recorded captures (drawn objects only) do not carry, around the camera of each frame.
// --rt-world-stream: the stream was recorded with GDL_SCENE_RECORD_CULLED=1, so every capture carries the culled objects of the
// tree (what the live game does with ray tracing on): SceneDriver collects them per capture, no key-frame snapshot is used.
// --upscale dlss|dlss_rr [--quality dlaa|quality|balanced|performance] [--out-size WxH]: the frames go through DLSS
// (Streamline, runtime_dlls beside the tool) at the render size of that quality; dlss_rr lets DLSS Ray Reconstruction
// denoise the ray-traced lighting instead of the renderer's own denoiser. --frames / --compare then use the output.
// --steps FROM:TO: distribution of the content-time step per displayed frame in that window (evenness).
// --hash-log FILE: one line per rendered frame with a hash of the picture (to compare two runs).
//
// Captures are fed to the driver as they would arrive live: a capture becomes available when the
// display clock reaches its vblank count. The display clock starts at the first capture and steps
// by field-hz / rate fields (field-hz: fields per second of game time, 250,000,000 / 4,140,000).
// Without --render nothing is drawn (statistics of the whole stream). --render FROM:TO draws the
// displayed frames whose display time is inside that window (seconds since the first capture);
// --compare reads every picture back and counts distinct consecutive pictures (a picture is
// distinct when more than --min-pixels pixels differ from the previous one by more than
// --threshold levels in a channel); --frames PREFIX writes PREFIX_NNNNN.png (at most --frames-max).
// --export PREFIX writes, per rendered frame (at most --frames-max), the set an upscaler harness reads:
// PREFIX_fNNN.json (matrices, jitter, reset flag), .png (2D over 3D, gamma applied), _3d.png (3D, no gamma),
// _2d.png (RGBA premultiplied), _depth.f32, _motion.f32, _mask.png (particle coverage).
#include <d3d12.h>
#include <dxgi1_4.h>

#include "scene_capture.h"
#include "scene_driver.h"
#include "scene_draw_distance.h"
#include "scene_fsys_adapter.h"
#include "scene_geometry.h"
#include "scene_offscreen.h"
#include "scene_renderer.h"
#include "scene_weather.h"
#include "scene_stream.h"
#include "upscale_offline.h"
#include "gpu/rt/rt_lighting.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace gdl::scene;
using namespace gdl::scene_render;

namespace {
const char* const kCutNames[10] = {"camera index", "camera mode", "game state", "field of view", "window", "camera jump", "camera turn",
                                   "time step", "view inactive", "not consecutive"};
const char* const kKindNames[6] = {"matched", "swap-matched", "only in A", "only in B", "held A (excluded pair)", "held B (excluded pair)"};
const char* const kReasonNames[5] = {"", "teleport", "rotation flip", "scale", "mirror"};

struct Series {
    std::vector<double> v;
    void add(double x) { v.push_back(x); }
    double mean() const { double s = 0; for (double x : v) s += x; return v.empty() ? 0 : s / v.size(); }
    double pct(double p) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[std::min(v.size() - 1, static_cast<size_t>(v.size() * p))]; }
};
} // namespace

int main(int argc, char** argv) {
    std::string stream, disk_path, frames_prefix, log_path, export_prefix, hash_path;
    double steps_from = 0, steps_to = -1;
    bool want_steps = false;
    double rate = 120.0, field_hz = 250000000.0 / 4140000.0, from = 0, to = -1;
    bool render = false, compare = false, wide_cull = false, realtime = false;
    double realtime_from = -1;
    std::chrono::steady_clock::time_point realtime_start;
    int world_mode = -1;                  // --rt-world: -1 environment / default, 0..2
    float world_radius = 0.0f;
    bool world_stream = false;
    std::string trace_path;
    int threshold = 6, min_pixels = 16, frames_max = 64;
    double frames_from = 0;               // --frames-from SECONDS: only displayed frames from this time on are written
    RenderOptions ro;
    ro.pt_adaptive = false;               // offline renders are deterministic; --pt-adapt turns the GPU-time budget on
    ro.sync = true;
    std::string upscale_mode;
    gdl::upscale::Quality up_quality = gdl::upscale::Quality::Quality;
    uint32_t up_w = 3840, up_h = 2160;
    ro.width = 1920; ro.height = 1080;
    if (const char* features = std::getenv("GDL_SCENE_ENHANCEMENTS")) ro.enhancements = static_cast<unsigned>(std::atoi(features)) & kSceneEnhancementMask;
    if (const char* g = std::getenv("GDL_SCENE_GORE")) {
        const std::string level = g;
        ro.gore_level = level == "low" ? 1u : level == "medium" ? 2u : level == "high" ? 3u : level == "extreme" ? 4u : level == "carnage" ? 5u
                      : static_cast<unsigned>(std::clamp(std::atoi(g), 0, 5));
    }
    DriverOptions dopt;
    double title_on = -1, title_off = -1;       // [title camera]
    std::string title_log_path;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(1); } return argv[++i]; };
        if (a == "--rate") rate = std::atof(next().c_str());
        else if (a == "--field-hz") field_hz = std::atof(next().c_str());
        else if (a == "--no-interp") dopt.interpolate = false;
        else if (a == "--snap") dopt.snap_to_captures = true;
        else if (a == "--latency") dopt.latency_fields = std::strtof(next().c_str(), nullptr);
        else if (a == "--gap-fields") dopt.gap_fields = static_cast<uint32_t>(std::atoi(next().c_str()));
        else if (a == "--render") { const std::string v = next(); if (std::sscanf(v.c_str(), "%lf:%lf", &from, &to) != 2) { std::fprintf(stderr, "bad --render\n"); return 1; } render = true; }
        else if (a == "--disk") disk_path = next();
        else if (a == "--size") { const std::string v = next(); if (std::sscanf(v.c_str(), "%ux%u", &ro.width, &ro.height) != 2) { std::fprintf(stderr, "bad --size\n"); return 1; } }
        else if (a == "--aspect") { const std::string v = next(); float x = 4, y = 3; if (std::sscanf(v.c_str(), "%f:%f", &x, &y) != 2 || y <= 0) { std::fprintf(stderr, "bad --aspect\n"); return 1; } ro.aspect = x / y; }
        else if (a == "--msaa") ro.msaa = static_cast<unsigned>(std::atoi(next().c_str()));
        else if (a == "--aniso") ro.aniso = static_cast<unsigned>(std::atoi(next().c_str()));
        else if (a == "--shader-cache") ro.shader_cache_dir = next();   // [art-light] as gdl_scene_render: compiled scene shaders kept here
        else if (a == "--wide-cull") wide_cull = true;
        else if (a == "--fill-band") { ro.fill_hud_band = true; dopt.fill_hud_band = true; }   // scene beside the 4:3 HUD band (live default)
        else if (a == "--margin") dopt.cull_margin = std::strtof(next().c_str(), nullptr);
        else if (a == "--compare") compare = true;
        else if (a == "--threshold") threshold = std::atoi(next().c_str());
        else if (a == "--min-pixels") min_pixels = std::atoi(next().c_str());
        else if (a == "--frames") frames_prefix = next();
        else if (a == "--export") export_prefix = next();
        else if (a == "--present-time") dopt.use_present_time = true;
        else if (a == "--hash-log") hash_path = next();
        else if (a == "--steps") { const std::string v = next(); if (std::sscanf(v.c_str(), "%lf:%lf", &steps_from, &steps_to) != 2) { std::fprintf(stderr, "bad --steps\n"); return 1; } want_steps = true; }
        else if (a == "--jitter") ro.jitter = true;
        else if (a == "--no-lightmaps") ro.lightmaps = false;     // measurement: the base texels without the baked light
        else if (a == "--rt") ro.rt_level = gdl::rt::parse_level(next().c_str());
        else if (a == "--rt-gi") ro.rt_gi_level = gdl::rt::parse_level(next().c_str());
        else if (a == "--pt") ro.path_tracing = gdl::rt::parse_pt_level(next().c_str());
        else if (a == "--pt-adapt") ro.pt_adaptive = true;
        else if (a == "--rt-debug") ro.rt_debug = std::atoi(next().c_str());
        else if (a == "--shadow-lights") ro.rt_shadow_lights = std::atoi(next().c_str());
        else if (a == "--rt-vol") { const std::string t = next(); ro.rt_volumetrics = t == "low" || t == "1" ? 1 : t == "medium" || t == "2" ? 2 : t == "high" || t == "3" ? 3 : 0; }
        else if (a == "--contact") { const std::string t = next(); ro.contact_shadows = t == "low" || t == "1" ? 1 : t == "high" || t == "2" ? 2 : 0; }
        else if (a == "--living-fog") { const std::string t = next(); ro.living_fog = t == "standard" || t == "1" ? 1 : t == "high" || t == "2" ? 2 : 0; }
        else if (a == "--rt-world") { world_mode = rt_world_parse(next().c_str()); if (world_mode < 0) { std::fprintf(stderr, "bad --rt-world\n"); return 1; } }
        else if (a == "--rt-world-stream") world_stream = true;
        else if (a == "--rt-trace") trace_path = next();      // CSV per displayed frame: time, instances, world instances, built, churn, cost
        else if (a == "--draw-distance") { ro.draw_distance = draw_distance_parse(next().c_str()); if (ro.draw_distance < 0) { std::fprintf(stderr, "bad --draw-distance\n"); return 1; } }
        else if (a == "--rt-world-radius") world_radius = std::strtof(next().c_str(), nullptr);
        else if (a == "--upscale") upscale_mode = next();
        else if (a == "--quality") { const std::string v = next(); up_quality = v == "dlaa" ? gdl::upscale::Quality::NativeAA : v == "balanced" ? gdl::upscale::Quality::Balanced
                                                                     : v == "performance" ? gdl::upscale::Quality::Performance : gdl::upscale::Quality::Quality; }
        else if (a == "--out-size") { const std::string v = next(); if (std::sscanf(v.c_str(), "%ux%u", &up_w, &up_h) != 2) { std::fprintf(stderr, "bad --out-size\n"); return 1; } }
        else if (a == "--upscale-ratio") ro.upscale_ratio = std::strtof(next().c_str(), nullptr);
        else if (a == "--smooth-smoke") ro.smoke_upsample = SmokeUpsample::kSmooth;
        else if (a == "--frames-max") frames_max = std::atoi(next().c_str());
        else if (a == "--frames-from") frames_from = std::atof(next().c_str());
        else if (a == "--gpu-fx") ro.gpu_fx = static_cast<unsigned>(std::clamp(std::atoi(next().c_str()), 0, 2));
        else if (a == "--decals") ro.decals = static_cast<unsigned>(std::clamp(std::atoi(next().c_str()), 0, 2));
        else if (a == "--log") log_path = next();
        else if (a == "--realtime") realtime = true;     // pace the window at --rate: what background work has time for, as in the game
        // [title camera] --title-camera ON:OFF: the title is shown from ON to OFF seconds (title_camera.h); --title-log FILE
        else if (a == "--title-camera") { const std::string v = next(); if (std::sscanf(v.c_str(), "%lf:%lf", &title_on, &title_off) != 2) { std::fprintf(stderr, "bad --title-camera\n"); return 1; } }
        else if (a == "--title-log") title_log_path = next();
        else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
        else stream = a;
    }
    if (const char* value = std::getenv("GDL_SCENE_DOF")) ro.depth_of_field = std::atoi(value) != 0;
    if (const char* value = std::getenv("GDL_SCENE_PARTICLES")) ro.particle_quality = static_cast<unsigned>(std::clamp(std::atoi(value), 0, 2));
    if (const char* value = std::getenv("GDL_SCENE_MATERIALS")) ro.material_model = std::clamp(std::atoi(value), 0, 1);
    if (const char* value = std::getenv("GDL_SCENE_PBR_TEXTURES")) ro.pbr_texture_detail = std::clamp(std::atoi(value), 0, 2);
    if (const char* value = std::getenv("GDL_SCENE_TRANSPARENCY")) ro.transparent_surfaces = std::clamp(std::atoi(value), 0, 1);
    if (const char* value = std::getenv("GDL_SCENE_ENVIRONMENT")) ro.environment_lighting = std::clamp(std::atoi(value), 0, 2);
    if (const char* value = std::getenv("GDL_SCENE_GEOMETRY")) ro.geometry_detail = std::clamp(std::atoi(value), 0, 3);   // 3 = ultra, as the game and gdl_scene_render
    if (const char* value = std::getenv("GDL_SCENE_ADAPTIVE")) ro.adaptive_quality = std::clamp(std::atoi(value), 0, 2);
    if (const char* value = std::getenv("GDL_SCENE_GPU_FX")) { if (!ro.gpu_fx) ro.gpu_fx = static_cast<unsigned>(std::clamp(std::atoi(value), 0, 2)); }
    if (const char* value = std::getenv("GDL_SCENE_DECALS")) { if (!ro.decals) ro.decals = static_cast<unsigned>(std::clamp(std::atoi(value), 0, 2)); }
    if (stream.empty() || rate <= 0 || (render && disk_path.empty())) {
        std::fprintf(stderr, "usage: gdl_scene_play STREAM [--rate HZ] [--render FROM:TO --disk IMG] [options]\n");
        return 1;
    }
    if (ro.aniso > 1) ro.mips = true;
    if (ro.rt_level < 0) ro.rt_level = 0;      // the tool does not read GDL_SCENE_RT
    if (ro.path_tracing < 0) ro.path_tracing = 0;   // nor GDL_SCENE_PT; --pt selects the tier
    ro.rt_world = world_mode; ro.rt_world_radius = world_radius;
    const int world_eff = world_mode >= 0 ? world_mode : [] { const int m = rt_world_parse(std::getenv("GDL_SCENE_RT_WORLD")); return m < 0 ? 1 : m; }();
    const bool world_on = render && world_eff > 0 && !world_stream && (ro.rt_level > 0 || ro.rt_gi_level > 0 || ro.path_tracing > 0);
    const bool weather_cover = render && !ro.exact565 && weather::parse_level(ro.dynamic_weather, std::getenv("GDL_SCENE_WEATHER")) > 0;
    const float world_collect = world_eff == 2 ? 1e9f : rt_world_collect_radius(world_radius > 0.0f ? world_radius : rt_world_default_radius());
    const bool exporting = !export_prefix.empty();
    if (exporting) ro.gamma = false;      // 3D and 2D are delivered apart; the gamma table is applied after the composite
    dopt.wide_cull = wide_cull;
    if (ro.draw_distance < 0) ro.draw_distance = draw_distance_from_env();
    dopt.draw_distance = ro.draw_distance;
    if (render && world_stream && world_eff > 0 && (ro.rt_level > 0 || ro.rt_gi_level > 0 || ro.path_tracing > 0)) {
        dopt.rt_world_radius = world_collect; dopt.rt_world_max = world_eff == 2 ? 4096u : 1536u;
    }
    dopt.aspect = ro.aspect;
    try {
        SceneStreamReader reader;
        if (!reader.open(stream)) { std::fprintf(stderr, "%s\n", reader.error().c_str()); return 1; }

        std::unique_ptr<gdl::FsysDisk> disk;
        std::unique_ptr<FsysFileSource> files;
        std::unique_ptr<TextureSource> textures;
        std::unique_ptr<SceneRenderer> renderer;
        std::unique_ptr<Offscreen> off;
        std::unique_ptr<UpscaleOffline> ups;
        std::vector<uint8_t> up_rgba;
        Series up_ms;
        if (render && !upscale_mode.empty()) {
            ups = std::make_unique<UpscaleOffline>(upscale_mode == "dlss_rr", up_quality, up_w, up_h);
            ro.width = ups->render_width(); ro.height = ups->render_height();
            ro.jitter = true; ro.msaa = 1; ro.upscale_ratio = float(up_w) / float(ro.width);
        }
        if (render) {
            if (std::getenv("GDL_SCENE_D3D_DEBUG")) {
                // D3D12 debug layer (validation of the renderer's command lists); needs the Graphics Tools feature
                ID3D12Debug* dbg = nullptr;
                if (SUCCEEDED(D3D12GetDebugInterface(__uuidof(ID3D12Debug), reinterpret_cast<void**>(&dbg)))) { dbg->EnableDebugLayer(); dbg->Release(); }
                else std::fprintf(stderr, "D3D12 debug layer not available\n");
            }
            disk = std::make_unique<gdl::FsysDisk>(disk_path);
            files = std::make_unique<FsysFileSource>(*disk);
            textures = std::make_unique<TextureSource>(files.get());
            renderer = std::make_unique<SceneRenderer>(ro, textures.get(), ups ? ups->binding() : DeviceBinding());
            off = std::make_unique<Offscreen>(renderer->device(), renderer->queue(), ro.width, ro.height);
        }
        SceneDriver driver(renderer.get(), dopt);
        Series surf_relief, surf_water, fl_lava, fl_ice, key_morphs, key_mismatch;
        std::FILE* log = log_path.empty() ? nullptr : std::fopen(log_path.c_str(), "wb");
        if (log) std::fprintf(log, "n,seconds,kind,t,seq_a,seq_b,cut,gap,reset,repeat,objects,with_history,distinct,gpu_ms\n");

        // read-ahead of one capture
        StreamFrameMeta pending_meta;
        SceneFrame pending;
        pending.reserve_default();
        std::vector<uint8_t> ram, ram_next;
        SceneCapture world_capture;
        SceneFrame world_snapshot, world_tmp;     // node tree of the newest RAM key frame (RT and weather)
        bool have_world = false;
        bool have_pending = false, eof = false, have_ram = false, have_ram_next = false;
        StreamEnd end;
        bool have_end = false;
        uint64_t stream_frames = 0, stream_dropped = 0, ram_keys = 0;
        Series cost;
        std::vector<uint32_t> interval_hist(16, 0);
        auto read_next = [&]() {
            have_pending = false;
            StreamRecordHeader h;
            while (!eof) {
                if (!reader.next(h)) { eof = true; break; }
                if (h.tag == kTagFrame) {
                    if (!reader.read_frame(pending_meta, pending)) { std::fprintf(stderr, "truncated frame record after %llu frames\n", static_cast<unsigned long long>(stream_frames)); eof = true; break; }
                    have_pending = true;
                    ++stream_frames;
                    stream_dropped += pending_meta.dropped_before;
                    cost.add(pending_meta.capture_cost_ns / 1000.0);
                    break;
                } else if (h.tag == kTagRam) {
                    uint64_t seq = 0;
                    if (render || wide_cull) { if (!reader.read_ram(seq, ram_next)) { eof = true; break; } have_ram_next = true; }
                    else if (!reader.skip()) { eof = true; break; }
                    ++ram_keys;
                } else if (h.tag == kTagEnd) {
                    have_end = reader.read_end(end);
                } else if (!reader.skip()) { eof = true; break; }
            }
        };
        read_next();
        if (!have_pending) { std::fprintf(stderr, "no frames in %s\n", stream.c_str()); return 1; }
        const uint32_t vbl0 = pending_meta.vbl_count;
        const double step = field_hz / rate;

        uint32_t last_vbl = vbl0, last_state = 0, last_models = 0; uint64_t last_model_sig = 0;
        bool have_last = false;
        std::FILE* hash_log = hash_path.empty() ? nullptr : std::fopen(hash_path.c_str(), "wb");
        std::FILE* trace_log = trace_path.empty() ? nullptr : std::fopen(trace_path.c_str(), "wb");
        if (trace_log) std::fprintf(trace_log, "seconds,instances,world,built,churn,hyst,capdrop,deferred,resident,as_ms,gpu_ms,cpu_ms\n");
        Series steps, vol_ms, con_ms, app_ms;
        double last_content = -1;
        uint64_t with_present = 0, zero_steps = 0, refreshed = 0;
        uint64_t dd_n = 0, dd_cand = 0, dd_kept = 0, dd_beyond = 0, dd_rej = 0, dd_lod = 0, dd_wd = 0, dd_ml = 0;   // draw distance statistics
        std::map<std::string, uint64_t> dd_fog;
        uint64_t n = 0, exported = 0, distinct = 0, compared = 0, saved = 0, flushes = 0, moving_pairs = 0;
        Series rt_pt, rt_ptb, rt_ptl;
        Series gpu, cpu, rt_as, rt_trace, rt_den, rt_comp, rt_inst, rt_ghost, rt_wi, rt_wb, rt_ch, fx_p, fx_d;
        std::vector<uint8_t> colour, prev_colour, layer;
        std::vector<float> motion, depth;
        uint64_t window_frames = 0, window_interp = 0, window_repeat = 0, window_resets = 0;
        for (;; ++n) {
            const double T = vbl0 + static_cast<double>(n) * step;
            while (have_pending && static_cast<double>(pending_meta.vbl_count) <= T) {
                if (have_ram_next) {
                    ram.swap(ram_next); have_ram = true; have_ram_next = false;
                    if (world_on || (weather_cover && !world_stream)) {
                        world_capture.reset();
                        world_capture.capture(ram.data(), world_snapshot, true);
                        if (weather_cover) {
                            // A roof visible at the key frame can leave the view before the next key.
                            // Keep the entire tree as candidates, sharing the poses across that interval.
                            for (auto& o : world_snapshot.objects) o.vis &= ~0x10u;
                            world_snapshot.retain_water_world(false);
                        }
                        have_world = true;
                    }
                    if (renderer) refreshed += renderer->refresh_texture_state(GuestRam(ram.data()));
                }
                if (have_last) {
                    const uint32_t d = pending_meta.vbl_count - last_vbl;
                    ++interval_hist[std::min<uint32_t>(d, 15)];
                    if (renderer && (pending.state.game_state != last_state || pending.state.model_count != last_models ||
                                     (have_ram && gdl::scene::model_set_signature(GuestRam(ram.data())) != last_model_sig))) {
                        renderer->flush_caches(); textures->reset(); ++flushes;      // another set of models and textures
                    }
                }
                const GuestRam gr(have_ram ? ram.data() : nullptr);
                const bool matching_world = have_world && have_ram && world_snapshot.state.game_state == pending.state.game_state &&
                    world_snapshot.state.model_count == pending.state.model_count;
                if (weather_cover) {
                    pending.water_world.reset();
                    if (world_stream) pending.retain_water_world(false);
                    else if (matching_world) pending.water_world = world_snapshot.water_world;
                }
                if (world_on && matching_world) {
                    // every object of the key frame's tree, placed by its world matrix under this capture's camera; the
                    // objects this capture drew are skipped by the renderer, the rest are the world around the camera
                    world_tmp.clear();
                    world_tmp.view = pending.view;
                    for (const SceneObject& o : world_snapshot.objects) {
                        SceneObject c = o;
                        c.vis = static_cast<uint8_t>(c.vis & ~0x10);
                        c.model_view = mat_concat(pending.view.view_matrix, c.world);
                        world_tmp.objects.push_back(c);
                    }
                    collect_rt_world(&gr, world_tmp, world_collect, world_eff == 2 ? 4096u : 1536u, false, ro.aspect);
                    pending.rt_world = world_tmp.rt_world;
                }
                driver.submit(pending, pending_meta.sequence, pending_meta.vbl_count, pending_meta.gaps_before, have_ram ? &gr : nullptr,
                              pending_meta.prev_present_vbl);
                if (dopt.draw_distance > 0 && have_ram) {
                    const DrawDistanceStats& ds = draw_distance_stats();
                    dd_n += 1; dd_cand += ds.candidates; dd_kept += ds.kept; dd_beyond += ds.kept_beyond_distance;
                    dd_rej += ds.rejected_distance; dd_lod += ds.lod_upgraded; dd_wd += ds.with_distance; dd_ml += ds.multi_lod;
                    // fog tables in use: (on, near value, far value, first entry at half height) -> captures
                    int lo = 255, hi = 0, half = -1;
                    for (int k = 0; k < 64; ++k) { lo = std::min<int>(lo, pending.state.fog_table[k]); hi = std::max<int>(hi, pending.state.fog_table[k]); }
                    for (int k = 0; k < 64 && half < 0; ++k) if (pending.state.fog_table[k] * 2 >= lo + hi && hi - lo >= 6) half = k;
                    ++dd_fog[std::to_string(pending.state.fog_on) + " near " + std::to_string(pending.state.fog_table[0]) + " far " + std::to_string(hi) +
                             " half@" + std::to_string(half) + " colour " + std::to_string(pending.state.fog_colour)];
                }
                if (pending_meta.prev_present_vbl) ++with_present;
                last_vbl = pending_meta.vbl_count; last_state = pending.state.game_state; last_models = pending.state.model_count; have_last = true;
                if (have_ram) last_model_sig = gdl::scene::model_set_signature(GuestRam(ram.data()));
                read_next();
            }
            if (!have_pending && T > static_cast<double>(last_vbl) + 4.0) break;
            const double seconds = (T - vbl0) / field_hz;
            const bool in_window = render && seconds >= from && (to < 0 || seconds < to);
            DisplayedFrame shown;
            bool is_distinct = false;
            double gpu_ms = 0;
            driver.title_camera().set_target(seconds >= title_on && seconds < title_off);   // [title camera]
            if (in_window) {
                if (!have_ram) { std::fprintf(stderr, "the stream has no RAM key frame before %.2f s: cannot render\n", seconds); return 1; }
                if (realtime) {
                    if (realtime_from < 0) { realtime_from = seconds; realtime_start = std::chrono::steady_clock::now(); }
                    std::this_thread::sleep_until(realtime_start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds - realtime_from)));
                }
                if (driver.present(T, GuestRam(ram.data()), off->targets(exporting, exporting), shown)) {
                    if (!title_log_path.empty()) {     // [title camera] one line per drawn frame
                        static FILE* tl = std::fopen(title_log_path.c_str(), "w");
                        const TitleCamera& tc = driver.title_camera(); const TitlePose& tp = tc.last_pose();
                        if (tl) std::fprintf(tl, "%.4f w %.4f cut %d cuts %u zoom %.5f eye %.4f %.4f %.4f yaw %.5f pitch %.5f roll %.5f step %.3f turn %.3f depth %.2f gpu %.3f\n", seconds, tc.weight(),
                                             int(tc.last_was_cut()), tc.cuts(), tp.zoom, tp.eye[0], tp.eye[1], tp.eye[2], tp.yaw * 57.29578f, tp.pitch * 57.29578f, tp.roll * 57.29578f,
                                             tc.last_step(), tc.last_turn(), tc.depth(), renderer->stats().gpu_ms);
                    }
                    gpu_ms = renderer->stats().gpu_ms;
                    gpu.add(gpu_ms); cpu.add(renderer->stats().cpu_ms);
                    surf_relief.add(renderer->stats().relief_draws); surf_water.add(renderer->stats().water_batches);
                    key_morphs.add(renderer->stats().morphs); key_mismatch.add(renderer->stats().morph_mismatch);
                    fl_lava.add(renderer->stats().lava_batches); fl_ice.add(renderer->stats().ice_batches);
                    fx_p.add(renderer->stats().fx_ms); fx_d.add(renderer->stats().fx_decal_ms);
                    vol_ms.add(renderer->stats().rt_volume_ms); con_ms.add(renderer->stats().rt_contact_ms); app_ms.add(renderer->stats().rt_volume_apply_ms);
                    if (ups) {
                        ups->evaluate(off->resource(0), off->resource(1), off->resource(3), shown.info, shown.reset_history, up_rgba);
                        up_ms.add(ups->last_gpu_ms());
                    }
                    if (renderer->stats().rt_level > 0) {
                        const RenderStats& rs = renderer->stats();
                        rt_pt.add(rs.rt_pt_ms); rt_ptb.add(rs.pt_budget); rt_ptl.add(rs.pt_lights);
                        rt_as.add(rs.rt_as_ms); rt_trace.add(rs.rt_trace_ms); rt_den.add(rs.rt_denoise_ms); rt_comp.add(rs.rt_composite_ms);
                        rt_inst.add(rs.rt_instances); rt_ghost.add(rs.rt_offscreen); rt_wi.add(rs.rt_world_instances); rt_wb.add(rs.rt_world_built); rt_ch.add(rs.rt_churn);
                    }
                    ++window_frames;
                    if (shown.kind == DisplayedFrame::kInterpolated) ++window_interp;
                    if (shown.repeat) ++window_repeat;
                    if (shown.reset_history) ++window_resets;
                    if (trace_log) {
                        const RenderStats& rs = renderer->stats();
                        std::fprintf(trace_log, "%.5f,%u,%u,%u,%u,%u,%u,%u,%u,%.4f,%.4f,%.4f\n", seconds, rs.rt_instances, rs.rt_world_instances, rs.rt_world_built, rs.rt_churn,
                                     rs.rt_world_hyst, rs.rt_world_capdrop, rs.rt_world_deferred, rs.rt_world_resident, rs.rt_as_ms, gpu_ms, rs.cpu_ms);
                    }
                    if (hash_log) {
                        off->read(colour, motion, depth, layer, 1);
                        uint64_t hsh = 0xCBF29CE484222325ull;
                        for (uint8_t byte : colour) hsh = (hsh ^ byte) * 0x100000001B3ull;
                        std::fprintf(hash_log, "%.5f %llu %llu %.4f %016llx\n", seconds, static_cast<unsigned long long>(shown.sequence_a),
                                     static_cast<unsigned long long>(shown.sequence_b), shown.t, static_cast<unsigned long long>(hsh));
                    }
                    if (exporting && exported < static_cast<uint64_t>(frames_max) && seconds >= frames_from) {
                        std::vector<uint8_t> pmask;
                        off->read(colour, motion, depth, layer, 31, &pmask);
                        char name[32];
                        std::snprintf(name, sizeof name, "_f%03llu", static_cast<unsigned long long>(exported++));
                        const std::string prefix = export_prefix + name;
                        write_png(prefix + "_2d.png", layer, ro.width, ro.height, true);
                        write_png(prefix + "_3d.png", colour, ro.width, ro.height);
                        write_png_grey(prefix + "_mask.png", pmask, ro.width, ro.height);
                        write_raw(prefix + "_depth.f32", depth.data(), depth.size() * 4);
                        write_raw(prefix + "_motion.f32", motion.data(), motion.size() * 4);
                        for (size_t i = 0; i < colour.size(); i += 4) {
                            const unsigned ia = 255 - layer[i + 3];
                            for (int ch = 0; ch < 3; ++ch) colour[i + ch] = static_cast<uint8_t>(std::min(255u, layer[i + ch] + (colour[i + ch] * ia + 127) / 255));
                        }
                        apply_gamma(colour, shown.info.gamma);
                        write_png(prefix + ".png", colour, ro.width, ro.height);
                        char label[160];
                        std::snprintf(label, sizeof label, "display %.5f s, pair %llu-%llu, t=%.4f, kind %u, cut 0x%X", seconds,
                                      static_cast<unsigned long long>(shown.sequence_a), static_cast<unsigned long long>(shown.sequence_b), shown.t, shown.kind, shown.cut_reasons);
                        write_frame_json(prefix, ro.width, ro.height, shown.info, true, label, shown.reset_history);
                    } else if (compare || (!frames_prefix.empty() && saved < static_cast<uint64_t>(frames_max) && seconds >= frames_from)) {
                        if (ups) colour = up_rgba;
                        else off->read(colour, motion, depth, layer, 1);
                        if (compare) {
                            if (prev_colour.size() == colour.size()) {
                                size_t differing = 0;
                                for (size_t i = 0; i < colour.size(); i += 4)
                                    if (std::abs(colour[i] - prev_colour[i]) > threshold || std::abs(colour[i + 1] - prev_colour[i + 1]) > threshold ||
                                        std::abs(colour[i + 2] - prev_colour[i + 2]) > threshold) ++differing;
                                is_distinct = differing > static_cast<size_t>(min_pixels);
                                ++compared;
                                if (is_distinct) ++distinct;
                            }
                            prev_colour = colour;
                        }
                        if (!frames_prefix.empty() && saved < static_cast<uint64_t>(frames_max) && seconds >= frames_from) {
                            char name[32];
                            std::snprintf(name, sizeof name, "_%05llu.png", static_cast<unsigned long long>(saved++));
                            write_png(frames_prefix + name, colour, ups ? up_w : ro.width, ups ? up_h : ro.height);
                        }
                    }
                }
            } else {
                driver.advance(T, shown);
            }
            if (shown.kind != DisplayedFrame::kNothing && !shown.repeat) ++moving_pairs;
            if (want_steps && shown.kind != DisplayedFrame::kNothing && seconds >= steps_from && seconds < steps_to) {
                if (last_content >= 0) { const double d = shown.content_fields - last_content; steps.add(d); if (d == 0.0) ++zero_steps; }
                last_content = shown.content_fields;
            } else if (want_steps) last_content = -1;
            if (log) std::fprintf(log, "%llu,%.5f,%u,%.4f,%llu,%llu,%u,%d,%d,%d,%u,%u,%d,%.3f\n", static_cast<unsigned long long>(n), seconds, shown.kind, shown.t,
                                  static_cast<unsigned long long>(shown.sequence_a), static_cast<unsigned long long>(shown.sequence_b), shown.cut_reasons,
                                  shown.gap, shown.reset_history, shown.repeat, shown.objects, shown.objects_with_history, is_distinct, gpu_ms);
        }
        if (log) std::fclose(log);
        if (hash_log) std::fclose(hash_log);
        if (trace_log) std::fclose(trace_log);
        if (want_steps && !steps.v.empty()) {
            const double mean = steps.mean();
            double var = 0, lo = 1e30, hi = -1e30;
            size_t n_near = 0, slow = 0, fast = 0;
            for (double d : steps.v) {
                var += (d - mean) * (d - mean); lo = std::min(lo, d); hi = std::max(hi, d);
                if (std::fabs(d - step) <= 0.1 * step) ++n_near; else if (d < step) ++slow; else ++fast;
            }
            std::printf("content step per displayed frame, %.2f..%.2f s (%zu steps, nominal %.4f fields): mean %.4f, standard deviation %.4f, min %.4f, max %.4f; "
                        "within 10%% of nominal %.2f%%, slower %zu (of which no step at all %llu), faster %zu; captures with a present time %llu\n",
                        steps_from, steps_to, steps.v.size(), step, mean, std::sqrt(var / steps.v.size()), lo, hi, 100.0 * n_near / steps.v.size(), slow,
                        static_cast<unsigned long long>(zero_steps), fast, static_cast<unsigned long long>(with_present));
        }

        if (dd_n)
            std::printf("draw distance %d: %llu captures; per capture mean: culled candidates %.1f, kept %.1f (beyond the arcade draw distance %.1f), "
                        "still beyond the distance %.1f, finer LOD %.1f; records with a draw distance %.1f, with several LODs %.1f\n", dopt.draw_distance,
                        static_cast<unsigned long long>(dd_n), double(dd_cand) / dd_n, double(dd_kept) / dd_n, double(dd_beyond) / dd_n,
                        double(dd_rej) / dd_n, double(dd_lod) / dd_n, double(dd_wd) / dd_n, double(dd_ml) / dd_n);
        for (const auto& kv : dd_fog)
            if (kv.second >= 30) std::printf("draw distance fog table: on %s: %llu captures\n", kv.first.c_str(), static_cast<unsigned long long>(kv.second));
        const DriverStats& s = driver.stats();
        const double game_seconds = (static_cast<double>(last_vbl) - vbl0) / field_hz;
        std::printf("stream: %llu frames, %llu dropped by the recorder, %llu RAM key frames%s; vblank %u..%u = %.2f s of game time; capture cost mean %.1f us, 99th %.1f us, worst %.1f us\n",
                    static_cast<unsigned long long>(stream_frames), static_cast<unsigned long long>(stream_dropped), static_cast<unsigned long long>(ram_keys),
                    have_end ? "" : " (no end record: the recorder did not shut down in order)", vbl0, last_vbl, game_seconds, cost.mean(), cost.pct(0.99), cost.pct(1.0));
        std::printf("capture intervals in fields:");
        for (size_t k = 0; k < interval_hist.size(); ++k) if (interval_hist[k]) std::printf(" %zu%s:%u", k, k == 15 ? "+" : "", interval_hist[k]);
        std::printf("\ndisplay %.3f Hz (%s%s): %llu display frames, %.2f per second of game time; %llu without a capture yet, %llu interpolated, %llu single capture "
                    "(%llu at t = 0, %llu at t = 1 or alone), %llu repeats of the previous frame, %llu with new content (%.2f per second), %llu held because the display ran past the newest capture\n",
                    rate, dopt.interpolate ? "interpolated" : "low latency", dopt.snap_to_captures ? ", snapped to captures" : "",
                    static_cast<unsigned long long>(s.presented), s.presented / game_seconds, static_cast<unsigned long long>(s.nothing),
                    static_cast<unsigned long long>(s.interpolated), static_cast<unsigned long long>(s.single), static_cast<unsigned long long>(s.t_zero),
                    static_cast<unsigned long long>(s.t_one), static_cast<unsigned long long>(s.repeats), static_cast<unsigned long long>(moving_pairs),
                    moving_pairs / game_seconds, static_cast<unsigned long long>(s.starved));
        std::printf("pairs of consecutive captures: %llu, not interpolated (cut): %llu; gaps: %llu; history resets: %llu\n  cut reasons:",
                    static_cast<unsigned long long>(s.pairs), static_cast<unsigned long long>(s.pairs_cut), static_cast<unsigned long long>(s.gaps),
                    static_cast<unsigned long long>(s.resets));
        for (int k = 0; k < 10; ++k) std::printf(" %s %llu;", kCutNames[k], static_cast<unsigned long long>(s.cut_reason[k]));
        std::printf("\n  objects over all interpolated pairs:");
        for (int k = 0; k < 6; ++k) std::printf(" %s %llu;", kKindNames[k], static_cast<unsigned long long>(s.object_kind[k]));
        std::printf(" one-sided objects touching the displayed view %llu;", static_cast<unsigned long long>(s.one_sided_in_view));
        std::printf("\n  per-object exclusions:");
        for (int k = 1; k < 5; ++k) std::printf(" %s %llu;", kReasonNames[k], static_cast<unsigned long long>(s.exclude_reason[k]));
        std::printf("\n  t of interpolated frames, tenths:");
        for (int k = 0; k < 10; ++k) std::printf(" %llu", static_cast<unsigned long long>(s.t_histogram[k]));
        std::printf("\n");
        if (render) {
            const double window_seconds = window_frames / rate;
            std::printf("rendered window %.2f..%.2f s at %ux%u msaa %u aniso %u aspect %.3f: %llu frames (%llu interpolated, %llu repeats, %llu history resets), cache flushes %llu\n"
                        "  gpu per frame mean %.3f ms, 99th %.3f ms, worst %.3f ms; cpu (record + submit + wait) mean %.2f ms\n",
                        from, to, ro.width, ro.height, ro.msaa, ro.aniso, ro.aspect, static_cast<unsigned long long>(window_frames),
                        static_cast<unsigned long long>(window_interp), static_cast<unsigned long long>(window_repeat), static_cast<unsigned long long>(window_resets),
                        static_cast<unsigned long long>(flushes), gpu.mean(), gpu.pct(0.99), gpu.pct(1.0), cpu.mean());
                if (key_morphs.mean() > 0 || key_mismatch.mean() > 0)
                    std::printf("  keyframe morph: blended draws mean %.2f, stepped (topology differs) mean %.2f per frame\n", key_morphs.mean(), key_mismatch.mean());
                if (fl_lava.mean() > 0 || fl_ice.mean() > 0)
                    std::printf("  fluids: lava batches mean %.1f, ice batches mean %.1f per frame\n", fl_lava.mean(), fl_ice.mean());
                if (surf_relief.mean() > 0 || surf_water.mean() > 0)
                    std::printf("  surfaces: batches with relief mean %.1f, water batches mean %.2f per frame\n", surf_relief.mean(), surf_water.mean());
            std::printf("  texture scroll state changed by a new RAM record: %llu times\n", static_cast<unsigned long long>(refreshed));
            if (ro.gpu_fx || ro.decals)
                std::printf("  gpu effects (gpu_fx %u, decals %u): particle pass GPU ms mean %.3f / 99th %.3f, decal pass mean %.3f / 99th %.3f; last frame: %u spawn groups, %u new particles, %u decals\n",
                            ro.gpu_fx, ro.decals, fx_p.mean(), fx_p.pct(0.99), fx_d.mean(), fx_d.pct(0.99), renderer->stats().fx_groups, renderer->stats().fx_spawned, renderer->stats().fx_decals);
            if (ro.rt_volumetrics > 0 || ro.contact_shadows > 0 || ro.living_fog > 0)
                std::printf("  volumetric fog %d / contact shadows %d / living fog %d: GPU ms mean / 99th: froxel volume %.3f / %.3f, contact rays + filter %.3f / %.3f, apply pass %.3f / %.3f\n"
                            "    medians (a shared GPU inflates the means): froxel volume %.3f, contact %.3f, apply pass %.3f\n",
                            ro.rt_volumetrics, ro.contact_shadows, ro.living_fog, vol_ms.mean(), vol_ms.pct(0.99), con_ms.mean(), con_ms.pct(0.99), app_ms.mean(), app_ms.pct(0.99),
                            vol_ms.pct(0.5), con_ms.pct(0.5), app_ms.pct(0.5));
            if (ro.living_fog > 0)      // the fastest tenth: closest to the cost of the passes when another process shares the GPU
                std::printf("    fastest 10 percent: froxel volume %.3f, apply pass %.3f\n", vol_ms.pct(0.1), app_ms.pct(0.1));
            if (ups)
                std::printf("  upscaler %s %ux%u -> %ux%u: GPU ms mean %.3f, 99th %.3f; Ray Reconstruction on %llu frames\n", ups->description().c_str(),
                            ro.width, ro.height, up_w, up_h, up_ms.mean(), up_ms.pct(0.99), static_cast<unsigned long long>(ups->rr_frames()));
            if (renderer) {
                if (!rt_trace.v.empty())
                    std::printf("  ray-traced lighting direct %s / GI %s: GPU ms mean / 99th: acceleration structures %.3f / %.3f, trace %.3f / %.3f, denoise %.3f / %.3f, "
                                "composite %.3f / %.3f; instances mean %.0f (off-screen casters %.0f); bottom-level structures %u\n",
                                gdl::rt::level_name(renderer->rt_level()), gdl::rt::level_name(renderer->rt_gi_level()),
                                rt_as.mean(), rt_as.pct(0.99), rt_trace.mean(), rt_trace.pct(0.99), rt_den.mean(),
                                rt_den.pct(0.99), rt_comp.mean(), rt_comp.pct(0.99), rt_inst.mean(), rt_ghost.mean(), renderer->stats().rt_blas);
                if (!rt_trace.v.empty() && renderer->pt_level() > 0)
                    std::printf("  path tracing %s: light grid + radiance cache update GPU ms mean %.3f / 99th %.3f (trace, denoise and composite above); "
                                "lights per frame mean %.1f, sample budget mean %.2f\n", gdl::rt::level_name(renderer->pt_level()), rt_pt.mean(), rt_pt.pct(0.99),
                                rt_ptl.mean(), rt_ptb.mean());
                if (!rt_trace.v.empty() && std::getenv("GDL_SCENE_RT_CHURN"))
                    std::printf("  objects entering or leaving the acceleration structure per displayed frame: mean %.3f, 99th %.1f, max %.0f; frames with a change %.1f%%\n",
                                rt_ch.mean(), rt_ch.pct(0.99), rt_ch.pct(1.0), 100.0 * std::count_if(rt_ch.v.begin(), rt_ch.v.end(), [](double x) { return x > 0; }) / std::max<size_t>(1, rt_ch.v.size()));
                if (!rt_trace.v.empty()) {
                    const RenderStats& rs = renderer->stats();
                    std::printf("  ray-traced world geometry %d (radius %.0f): world instances mean %.0f / 99th %.0f (records rebuilt per frame mean %.2f), resident %u, "
                                "records %.2f MB, bottom-level structures %u = %.1f MB, static vertex / index buffers %.1f / %.1f MB\n", renderer->rt_world_mode(), renderer->rt_world_radius(), rt_wi.mean(), rt_wi.pct(0.99),
                                rt_wb.mean(), rs.rt_world_resident, rs.rt_world_bytes / 1048576.0, rs.rt_blas, rs.rt_blas_bytes / 1048576.0, rs.static_vertex_bytes / 1048576.0, rs.static_index_bytes / 1048576.0);
                }
                {
                    // video memory this process holds (DXGI budget query of the renderer's adapter)
                    IDXGIFactory4* fac = nullptr; IDXGIAdapter3* ad = nullptr;
                    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&fac))) &&
                        SUCCEEDED(fac->EnumAdapterByLuid(renderer->device()->GetAdapterLuid(), __uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&ad)))) {
                        DXGI_QUERY_VIDEO_MEMORY_INFO mi{};
                        if (SUCCEEDED(ad->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi)))
                            std::printf("  video memory of this process: %.0f MB local (budget %.0f MB)\n", mi.CurrentUsage / 1048576.0, mi.Budget / 1048576.0);
                    }
                    if (ad) ad->Release();
                    if (fac) fac->Release();
                }
                if (rt_trace.v.empty() && (ro.rt_level > 0 || ro.rt_gi_level > 0 || ro.path_tracing > 0))
                    std::printf("  ray-traced lighting requested but not available: %s\n", renderer->rt_status().c_str());
            }
            if (compare && compared)
                std::printf("  distinct consecutive pictures: %llu of %llu comparisons = %.2f per second of game time (threshold %d levels, more than %d pixels)\n",
                            static_cast<unsigned long long>(distinct), static_cast<unsigned long long>(compared), distinct / window_seconds, threshold, min_pixels);
            if (exported) std::printf("  exported %llu frame sets %s_fNNN.*\n", static_cast<unsigned long long>(exported), export_prefix.c_str());
            if (saved) std::printf("  wrote %llu pictures %s_NNNNN.png\n", static_cast<unsigned long long>(saved), frames_prefix.c_str());
            ID3D12InfoQueue* iq = nullptr;
            if (std::getenv("GDL_SCENE_D3D_DEBUG") && renderer &&
                SUCCEEDED(renderer->device()->QueryInterface(__uuidof(ID3D12InfoQueue), reinterpret_cast<void**>(&iq)))) {
                const UINT64 nm = iq->GetNumStoredMessages();
                // every message is counted by severity; the first 40 and the first 10 later errors are listed
                UINT64 errors = 0, listed_late_errors = 0;
                std::vector<std::string> lines;
                for (UINT64 k = 0; k < nm; ++k) {
                    SIZE_T len = 0;
                    iq->GetMessage(k, nullptr, &len);
                    std::vector<char> buf(len);
                    auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
                    if (FAILED(iq->GetMessage(k, m, &len))) continue;
                    const bool is_error = m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR;
                    errors += is_error;
                    if (k < 40 || (is_error && listed_late_errors < 10)) {
                        listed_late_errors += is_error && k >= 40;
                        lines.push_back("    [" + std::to_string(static_cast<int>(m->Severity)) + "] " + m->pDescription);
                    }
                }
                std::printf("  D3D12 debug layer: %llu messages, %llu errors\n", static_cast<unsigned long long>(nm), static_cast<unsigned long long>(errors));
                for (const std::string& line : lines) std::printf("%s\n", line.c_str());
                iq->Release();
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
