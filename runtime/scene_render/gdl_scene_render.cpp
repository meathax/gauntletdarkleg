// gdl_scene_render: renders frame-boundary snapshots of the port with Direct3D 12, off-screen.
//
//   gdl_scene_render [--history SNAP0] SNAP [SNAP2] --disk roms/gauntdl.img --out PREFIX
//        [--size WxH] [--aspect 4:3|16:9|21:9|W:H] [--msaa N] [--aniso N] [--mips]
//        [--exact] [--snap] [--no-hud] [--no-particles] [--no-fog] [--fog-signed] [--no-gamma] [--no-3d]
//        [--no-lightmaps] [--no-smoke-replay] [--wide-cull] [--margin F] [--check-cull] [--no-mirror-world]
//        [--t LIST] [--switch-half] [--jitter] [--split-2d] [--raw] [--mv] [--mv-step F] [--mv-scale F]
//        [--mv-check] [--bench N] [--shader-cache DIR] [--warp] [--only-type N]
//        [--smoke float|replay|ratio] [--smoke-up nearest|bilinear|grain] [--no-depth-bias] [--no-uv-anim]
//        [--foreign-device] [--async] [--flush-test OTHER_SNAP] [--pair-check]
//
// --pair-check (with --t): prints how the motion-vector pairing of the driver (scene_driver.h) compares with
// the pairing this tool used before the driver existed. --raw also writes PREFIX_mask.png (particle coverage).
//
// --foreign-device: the tool creates the D3D12 device and queue itself and hands them to the
// renderer (the presenter's situation). --async with --bench: frames are submitted without
// waiting for the GPU (reports how often render() had to wait). --flush-test OTHER: renders SNAP,
// flush_caches(), OTHER (written to PREFIX_other.png), flush_caches(), SNAP again, and reports
// whether the two pictures of SNAP are identical.
//
// One snapshot: PREFIX.png. Two snapshots and --t: PREFIX_tNNNN.png per t (NNNN = t * 1000),
// interpolated with runtime/scene. --raw adds PREFIX[_tNNNN]_depth.f32, _motion.f32 and .json
// (format in docs/scene_render.md section 6); --mv adds the motion-vector debug image;
// --split-2d renders the 2D layer into its own target and writes PREFIX[_tNNNN]_2d.png (RGBA,
// premultiplied) next to the composited picture. Snapshots must be frame-boundary stops.
// PNGs are written uncompressed.
//
// The tool is a caller of SceneRenderer like the presenter will be: it owns the output targets
// (class Offscreen) and does the read-back itself.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include "scene_capture.h"
#include "scene_fsys_adapter.h"
#include "scene_geometry.h"
#include "scene_interp.h"
#include "scene_driver.h"
#include "scene_offscreen.h"
#include "scene_renderer.h"
#include "scene_weather.h"
#include "scene_draw_distance.h"
#include "player_camera.h"
#include "first_person_camera.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <map>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace gdl::scene;
using namespace gdl::scene_render;

namespace {

std::vector<uint8_t> load_snapshot(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); std::exit(1); }
    f.seekg(0, std::ios::end);
    if (static_cast<size_t>(f.tellg()) < 824 + kGuestRamSize) { std::fprintf(stderr, "%s: too small for a gdl_port snapshot\n", path.c_str()); std::exit(1); }
    std::vector<uint8_t> ram(kGuestRamSize);
    f.seekg(824);
    f.read(reinterpret_cast<char*>(ram.data()), kGuestRamSize);
    if (!f) { std::fprintf(stderr, "%s: short read\n", path.c_str()); std::exit(1); }
    return ram;
}

void print_stats(const char* label, const RenderStats& s) {
    std::printf("%s: objects %u (not drawn %u), draws %u, triangles %u, particles %u, polys %u, blits %u, textures %u, light maps %u, missing %u, "
                "copies %u, smoke passes %u, pipeline states %u, gpu %.3f ms, cpu %.2f ms\n",
                label, s.objects, s.objects_not_drawn, s.draws, s.triangles, s.particles, s.polys, s.blits, s.textures, s.lightmaps,
                s.textures_missing, s.copies, s.smoke_passes, s.pipeline_states, s.gpu_ms, s.cpu_ms);
    if (s.material_pack_entries)
        std::printf("%s: material maps: pack %u entries, %u textures resident (%.1f MB video memory), %u draws shaded with maps\n",
                    label, s.material_pack_entries, s.material_textures, s.material_vram_bytes / 1048576.0, s.material_draws);
    if (s.delit_draws) std::printf("%s: de-lit albedo: %u draws\n", label, s.delit_draws);
    if (s.lava_batches || s.ice_batches || s.ocean_batches)
        std::printf("%s: fluids drawn: %u lava batches, %u ice batches, %u ocean batches\n", label, s.lava_batches, s.ice_batches, s.ocean_batches);
    if (s.fluid_profile[16] || s.fluid_profile[18] || s.fluid_profile[9] || s.fluid_profile[8] || s.fluid_profile[19] || s.fluid_profile[17])
        std::printf("%s: fluids (pack batches): water %u, lava %u, ice %u, snow %u, fire %u, glass %u\n", label, s.fluid_profile[16], s.fluid_profile[18], s.fluid_profile[9], s.fluid_profile[8], s.fluid_profile[19], s.fluid_profile[17]);
    if (s.water_runs) std::printf("%s: water mirrors: %u offscreen models submitted\n", label, s.water_hidden_models);
    if (s.relief_draws || s.displaced_draws || s.water_batches)
        std::printf("%s: surfaces: %u batches with relief, %u displaced, %u water batches in %u runs (%u ray traced)\n",
                    label, s.relief_draws, s.displaced_draws, s.water_batches, s.water_runs, s.water_rt_runs);
}

// --features: which renderer features the frame exercises (drawn objects only).
void report_features(const GuestRam& s, const SceneFrame& f, TextureSource& ts) {
    GeometryCache geo;
    std::map<int, int> types, bb_left, bb_applied, other, formats;
    std::map<int, int> bias_values;
    uint32_t drawn = 0, bias = 0, uvanim = 0, texov = 0, constcol = 0, chrome = 0, two_objs = 0, two_tris = 0, env = 0, scaled = 0, transp = 0,
             no_ztest = 0, no_zwrite = 0, additive = 0, multiply = 0, atest = 0, deferred = 0;
    std::unordered_map<uint32_t, int> texs;
    auto show = [&](const char* what, const SceneObject& o, uint32_t& counter) {
        if (++counter <= 4)
            std::printf("  %s: node %08X obj %08X type %d flags %08X lodflags %08X bias %d texov %08X sel %d uvslot %u uv (%.4f %.4f %.4f %.4f) transp %d z %.1f\n",
                        what, o.node, o.obj_id, o.mesh_type, o.flags, o.lod_flags, o.bias, o.tex_override, o.tex_sel, o.uv_anim_slot,
                        o.uv_anim[0], o.uv_anim[1], o.uv_anim[2], o.uv_anim[3], o.transparency, o.model_view[11]);
    };
    for (const SceneObject& o : f.objects) {
        if (!(o.vis & 0x10)) continue;
        ++drawn;
        ++types[o.path == kPathC ? -1 : o.mesh_type];
        if (o.billboard) ++bb_left[o.billboard];
        if (o.billboard_applied) ++bb_applied[o.billboard_applied];
        if (o.bias) { show("depth bias", o, bias); ++bias_values[o.bias]; }
        if (o.flags & 0x10000000) show("uv animation", o, uvanim);
        if (o.tex_override) show("texture override", o, texov);
        if (o.flags & 0x100) show("constant colour", o, constcol);
        if (o.lod_flags & 0x10) show("chrome (LOD flag 0x10)", o, chrome);
        if (o.mesh_type == 0xE || o.mesh_type == 0xF) show("environment-mapped type", o, env);
        if (o.has_scale) ++scaled;
        if (o.transparency) ++transp;
        if (o.flags & 0x40) ++no_ztest;
        if (o.flags & 0x80) ++no_zwrite;
        if (o.flags & 0x800000) ++additive;
        if (o.flags & 0x40000000) ++multiply;
        if (o.flags & 0x20000000) ++atest;
        if (o.deferred) ++deferred;
        const Mesh* g = geo.get(s, o);
        if (!g) continue;
        uint32_t two = 0;
        for (const MeshTri& t : g->tris) { if (t.tex != kNoTexture) ++texs[t.tex]; if (t.tex2 != kNoTexture) { ++two; ++texs[t.tex2]; } }
        if (two) { two_tris += two; show("two-texture item", o, two_objs); }
    }
    for (const auto& kv : texs) { TextureDesc d; if (ts.describe(s, kv.first, d)) ++formats[d.format]; }
    for (const OtherNode& n : f.other_nodes) ++other[n.type];
    std::printf("features: %u drawn objects; mesh types {", drawn);
    for (const auto& kv : types) std::printf(" %s%X:%d", kv.first < 0 ? "C" : "0x", kv.first < 0 ? 0 : kv.first, kv.second);
    std::printf(" }; billboard applied {");
    for (const auto& kv : bb_applied) std::printf(" %d:%d", kv.first, kv.second);
    std::printf(" } not applied {");
    for (const auto& kv : bb_left) std::printf(" %d:%d", kv.first, kv.second);
    std::printf(" }\n  depth bias %u {", bias);
    for (const auto& kv : bias_values) std::printf(" %d:%d", kv.first, kv.second);
    std::printf(" }, uv animation %u, texture override %u, constant colour %u, chrome %u, env types %u, two-texture objects %u (%u triangles)\n"
                "  scaled %u, transparent %u, no z-test %u, no z-write %u, additive %u, multiply %u, alpha test %u, deferred %u\n",
                uvanim, texov, constcol, chrome, env, two_objs, two_tris, scaled, transp, no_ztest, no_zwrite, additive, multiply, atest, deferred);
    std::printf("  other nodes {");
    for (const auto& kv : other) std::printf(" type %d:%d", kv.first, kv.second);
    std::printf(" }, world sprites %zu, polygons %zu, particle systems %zu (%zu particles), blits %zu\n  texture formats {",
                f.sprites.size(), f.polys.size(), f.psys.size(), f.particles.size(), f.blits.size());
    for (const auto& kv : formats) std::printf(" %s:%d", texture_format_name(static_cast<unsigned>(kv.first)), kv.second);
    int fmin = 255, fmax = 0;
    for (int k = 0; k < 64; ++k) { fmin = std::min<int>(fmin, f.state.fog_table[k]); fmax = std::max<int>(fmax, f.state.fog_table[k]); }
    std::printf(" }\n  fog %s, table min %d max %d, colour %08X, mode variable %u; clear colour %08X; game state %X\n", f.state.fog_on ? "on" : "off", fmin, fmax,
                f.state.fog_colour, f.state.fog_mode_var, f.state.clear_colour, f.state.game_state);
    std::printf("  light %.3f %.3f %.3f intensity %.3f shade %.1f %.1f %.1f %.1f\n", f.state.light_vec[0], f.state.light_vec[1], f.state.light_vec[2],
                f.state.light_intensity, f.state.shade[0], f.state.shade[1], f.state.shade[2], f.state.shade[3]);
    for (const SpriteNode& sp : f.sprites)
        std::printf("  sprite node %08X flags %08X tex %08X size %.1f x %.1f anchor %.1f %.1f view %.1f %.1f %.1f blit x %d y %d w %d h %d flags %04X alpha %u\n", sp.node, sp.flags,
                    sp.blit.tex, sp.size[0], sp.size[1], sp.anchor[0], sp.anchor[1], sp.view_pos[0], sp.view_pos[1], sp.view_pos[2], sp.blit.x, sp.blit.y, sp.blit.w, sp.blit.h,
                    sp.blit.flags, sp.blit.alpha);
    for (const ParticleSystem& p : f.psys)
        std::printf("  psys %08X node flags %08X flags %04X evaluator %u particles %u\n", p.psys, p.node_flags, p.flags, p.evaluator, p.particle_count);
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> snaps;
    std::string out, disk_path, history;
    RenderOptions opt;
    opt.sync = true;
    if (const char* sc = std::getenv("GDL_SHADER_CACHE")) if (*sc) opt.shader_cache_dir = sc;
    // ray-traced debug view for offline measurement (the composite's dbg views: 1 shadow, 2 AO, 3 bounce, 4 factor, 5 emitted)
    if (const char* view = std::getenv("GDL_SCENE_RT_VIEW")) opt.rt_debug = std::atoi(view);
    if (const char* features = std::getenv("GDL_SCENE_ENHANCEMENTS")) opt.enhancements = static_cast<unsigned>(std::atoi(features)) & kSceneEnhancementMask;
    opt.material_model = std::getenv("GDL_SCENE_MATERIALS") && std::atoi(std::getenv("GDL_SCENE_MATERIALS")) > 0;
    if (const char* detail = std::getenv("GDL_SCENE_PBR_TEXTURES")) opt.pbr_texture_detail = std::clamp(std::atoi(detail), 0, 2);
    opt.transparent_surfaces = std::getenv("GDL_SCENE_TRANSPARENCY") && std::atoi(std::getenv("GDL_SCENE_TRANSPARENCY")) > 0;
    if (std::getenv("GDL_SCENE_ENVIRONMENT"))
        opt.environment_lighting = static_cast<unsigned>(std::clamp(std::atoi(std::getenv("GDL_SCENE_ENVIRONMENT")), 0, 2));
    if (std::getenv("GDL_SCENE_GEOMETRY"))
        opt.geometry_detail = static_cast<unsigned>(std::clamp(std::atoi(std::getenv("GDL_SCENE_GEOMETRY")), 0, 3));
    if (std::getenv("GDL_SCENE_ADAPTIVE"))
        opt.adaptive_quality = static_cast<unsigned>(std::clamp(std::atoi(std::getenv("GDL_SCENE_ADAPTIVE")), 0, 2));
    if (std::getenv("GDL_SCENE_GPU_FX")) opt.gpu_fx = static_cast<unsigned>(std::clamp(std::atoi(std::getenv("GDL_SCENE_GPU_FX")), 0, 2));
    if (std::getenv("GDL_SCENE_DECALS")) opt.decals = static_cast<unsigned>(std::clamp(std::atoi(std::getenv("GDL_SCENE_DECALS")), 0, 2));
    // the same variables the live scene source reads (runtime/gpu/scene_source.cpp), so that offline captures match the game
    if (const char* p = std::getenv("GDL_SCENE_PARTICLES")) opt.particle_quality = static_cast<unsigned>(std::clamp(std::atoi(p), 0, 2));
    if (const char* d = std::getenv("GDL_SCENE_DOF")) opt.depth_of_field = std::atoi(d) != 0;
    if (const char* g = std::getenv("GDL_SCENE_GORE")) {
        const std::string level = g;
        opt.gore_level = level == "low" ? 1u : level == "medium" ? 2u : level == "high" ? 3u : level == "extreme" ? 4u : level == "carnage" ? 5u
                       : static_cast<unsigned>(std::clamp(std::atoi(g), 0, 5));
    }
    DeviceBinding binding;
    std::vector<float> ts;
    int draw_distance = 0;                 // --draw-distance arcade|extended|max (scene_draw_distance.h)
    bool mirror_world = true;              // A/B test the offscreen contribution without changing the displayed cull
    bool wide_cull = false, check_cull = false, want_mv = false, want_raw = false, split = false, mv_check = false, switch_half = false;
    bool foreign = false, async_bench = false, features = false, pair_check = false;
    std::string flush_other;
    bool free_cam = false;                 // --cam RIGHT,UP,FORWARD[,YAW,PITCH,ROLL,ZOOM]: free camera for edge/horizon review (title_camera.h pose)
    TitlePose cam_pose;
    int fp_slot = -1, pose_frames = 9;
    bool rig_on = false; float rig_zoom = 1.0f, rig_pan = 0.0f;   // --rig ZOOM,PAN: the player camera (player_camera.h) with the stick held there
    float mv_step = 0.25f, mv_scale = 1.0f / 32.0f, margin = 1.0f;
    int bench = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(1); } return argv[++i]; };
        if (a == "--out") out = next();
        else if (a == "--disk") disk_path = next();
        else if (a == "--history") history = next();
        else if (a == "--size") { const std::string v = next(); if (std::sscanf(v.c_str(), "%ux%u", &opt.width, &opt.height) != 2) { std::fprintf(stderr, "bad --size\n"); return 1; } }
        else if (a == "--aspect") { const std::string v = next(); float x = 4, y = 3; if (std::sscanf(v.c_str(), "%f:%f", &x, &y) != 2 || y <= 0) { std::fprintf(stderr, "bad --aspect\n"); return 1; } opt.aspect = x / y; }
        else if (a == "--msaa") opt.msaa = static_cast<unsigned>(std::atoi(next().c_str()));
        else if (a == "--aniso") opt.aniso = static_cast<unsigned>(std::atoi(next().c_str()));
        else if (a == "--mips") opt.mips = true;
        else if (a == "--exact") opt.exact565 = true;
        else if (a == "--snap") opt.snap = true;
        else if (a == "--no-hud") opt.hud = false;
        else if (a == "--no-particles") opt.particles = false;
        else if (a == "--no-fog") opt.fog = false;
        else if (a == "--fog-signed") opt.fog_signed = true;
        else if (a == "--no-gamma") opt.gamma = false;
        else if (a == "--no-3d") opt.three_d = false;
        else if (a == "--no-lightmaps") opt.lightmaps = false;
        else if (a == "--no-smoke-replay") opt.smoke = SmokeMode::kFloat;
        else if (a == "--smoke") {
            const std::string v = next();
            if (v == "float") opt.smoke = SmokeMode::kFloat; else if (v == "replay") opt.smoke = SmokeMode::kReplay;
            else if (v == "ratio") opt.smoke = SmokeMode::kArcadeRatio; else { std::fprintf(stderr, "bad --smoke\n"); return 1; }
        } else if (a == "--smoke-up") {
            const std::string v = next();
            if (v == "nearest") opt.smoke_upsample = SmokeUpsample::kNearest; else if (v == "bilinear") opt.smoke_upsample = SmokeUpsample::kBilinear;
            else if (v == "grain") opt.smoke_upsample = SmokeUpsample::kBilinearGrain; else if (v == "smooth") opt.smoke_upsample = SmokeUpsample::kSmooth;
            else { std::fprintf(stderr, "bad --smoke-up\n"); return 1; }
        }
        else if (a == "--no-depth-bias") opt.depth_bias = false;
        else if (a == "--no-uv-anim") opt.uv_anim = false;
        else if (a == "--upscale-ratio") opt.upscale_ratio = std::strtof(next().c_str(), nullptr);
        else if (a == "--jitter-phases") opt.jitter_phases = static_cast<uint32_t>(std::atoi(next().c_str()));
        else if (a == "--jitter-start") opt.jitter_start = static_cast<uint32_t>(std::atoi(next().c_str()));
        else if (a == "--foreign-device") foreign = true;
        else if (a == "--features") features = true;
        else if (a == "--pair-check") pair_check = true;
        else if (a == "--particles-write-depth") opt.debug_particles_write_depth = true;
        else if (a == "--async") async_bench = true;
        else if (a == "--flush-test") flush_other = next();
        else if (a == "--jitter") opt.jitter = true;
        else if (a == "--shader-cache") opt.shader_cache_dir = next();
        else if (a == "--only-type") opt.debug_only_type = std::atoi(next().c_str());
        else if (a == "--warp") binding.warp = true;
        else if (a == "--rig") { const std::string t = next(); if (std::sscanf(t.c_str(), "%f,%f", &rig_zoom, &rig_pan) < 1) { std::fprintf(stderr, "bad --rig\n"); return 1; } rig_on = true; }
        else if (a == "--first-person") {
            const std::string t=next();
            if(std::sscanf(t.c_str(),"%d,%d",&fp_slot,&pose_frames)<1 || fp_slot<0 || fp_slot>3 || pose_frames<0 || pose_frames>60){
                std::fprintf(stderr,"expected --first-person SLOT[,FRAMES] with slot 0-3 and 0-60 frames\n");
                return 1;
            }
        }
        else if (a == "--cam") {
            float v[7] = {0, 0, 0, 0, 0, 0, 1};
            const std::string t = next();
            if (std::sscanf(t.c_str(), "%f,%f,%f,%f,%f,%f,%f", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6) < 3) { std::fprintf(stderr, "bad --cam\n"); return 1; }
            free_cam = true; cam_pose.eye[0] = v[0]; cam_pose.eye[1] = v[1]; cam_pose.eye[2] = v[2];
            cam_pose.yaw = v[3] * 0.0174532925f; cam_pose.pitch = v[4] * 0.0174532925f; cam_pose.roll = v[5] * 0.0174532925f; cam_pose.zoom = v[6];
        }
        else if (a == "--wide-cull") wide_cull = true;
        else if (a == "--no-mirror-world") mirror_world = false;
        else if (a == "--draw-distance") { draw_distance = draw_distance_parse(next().c_str()); if (draw_distance < 0) return 1; opt.draw_distance = draw_distance; }
        else if (a == "--margin") margin = std::strtof(next().c_str(), nullptr);
        else if (a == "--check-cull") check_cull = true;
        else if (a == "--switch-half") switch_half = true;
        else if (a == "--split-2d") split = true;
        else if (a == "--raw") want_raw = true;
        else if (a == "--mv") want_mv = true;
        else if (a == "--mv-check") mv_check = true;
        else if (a == "--mv-step") mv_step = std::strtof(next().c_str(), nullptr);
        else if (a == "--mv-scale") mv_scale = std::strtof(next().c_str(), nullptr);
        else if (a == "--bench") bench = std::atoi(next().c_str());
        else if (a == "--t") {
            const std::string v = next();
            for (size_t p = 0; p < v.size();) { size_t e = v.find(',', p); if (e == std::string::npos) e = v.size(); ts.push_back(std::strtof(v.substr(p, e - p).c_str(), nullptr)); p = e + 1; }
        } else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
        else snaps.push_back(a);
    }
    if (snaps.empty() || snaps.size() > 2 || out.empty() || disk_path.empty()) {
        std::fprintf(stderr, "usage: gdl_scene_render [--history SNAP0] SNAP [SNAP2] --disk IMG --out PREFIX [--first-person SLOT[,FRAMES]] [options]\n");
        return 1;
    }
    if (opt.aniso > 1) opt.mips = true;
    if (opt.exact565) split = false;
    const bool user_gamma = opt.gamma;
    if (split) opt.gamma = false;       // 3D and 2D are composited before the gamma table (done here on the CPU)
    try {
        gdl::FsysDisk disk(disk_path);
        FsysFileSource files(disk);
        TextureSource textures(&files);
        const std::vector<uint8_t> ram_a = load_snapshot(snaps[0]);
        std::vector<uint8_t> ram_b;
        if (snaps.size() == 2) ram_b = load_snapshot(snaps[1]);

        SceneCapture cap;
        cap.set_enhancements(opt.enhancements);
        cap.set_gore_level(static_cast<GoreLevel>(opt.gore_level));   // GDL_SCENE_GORE: the capture spawns the remains it draws
        SceneFrame fh, fa, fb;
        bool have_history = false;
        const char* quality = std::getenv("GDL_SCENE_WATER_QUALITY");
        const bool water = quality && *quality && std::strcmp(quality, "off") && std::strcmp(quality, "0");
        const bool keep_hidden = !opt.exact565 && (water || weather::parse_level(opt.dynamic_weather, std::getenv("GDL_SCENE_WEATHER")) > 0);
        auto capture = [&](const std::vector<uint8_t>& ram, SceneFrame& f) {
            cap.capture(ram.data(), f, keep_hidden || wide_cull || check_cull || draw_distance > 0 || free_cam || rig_on || fp_slot>=0);
            if (free_cam) TitleCamera::transform(f, cam_pose);
            if (rig_on) {
                PlayerCameraRig rig;
                const float none[4] = {0, 0, 0, 0};
                rig.begin_frame(0.0, none, none, true);
                rig.force(0, rig_zoom, rig_pan);
                const float half = f.view.xscale > 0.0f ? 0.5f * 512.0f * std::max(opt.aspect, 4.0f / 3.0f) / (4.0f / 3.0f) / f.view.xscale : 0.0f;
                const RigPose& rp = rig.pose(0, f.view.cam_matrix, camera_focus_depth(f), half, true, false);
                std::printf("rig: gameplay %d (state %04X camera %u mode %u) depth %.1f half %.3f zoom %.3f shift %.3f need %.2f\n", camera_in_gameplay(f) ? 1 : 0,
                            f.state.game_state & 0xFFFFu, f.camera.index, f.camera.mode, camera_focus_depth(f), half, rp.zoom, rp.shift, rig.cull_need());
                if (!rp.identity) { TitleCamera::transform(f, rp.cn, rp.zoom); f.view.xcenter -= rp.shift * 0.5f * 512.0f * std::max(opt.aspect, 4.0f / 3.0f) / (4.0f / 3.0f); }
            }
            const GuestRam s(ram.data());
            if (keep_hidden) f.retain_water_world(!wide_cull && !check_cull && draw_distance == 0);
            if (!mirror_world) f.water_world.reset();
            if (check_cull) {
                // every candidate goes through the port-side test and LOD rule; compare with the game
                SceneFrame g = f;
                std::unordered_map<uint32_t, int> game_lod;
                for (SceneObject& o : g.objects) {
                    if (o.vis & 0x10) game_lod.emplace(o.node, o.lod);
                    o.vis = static_cast<uint8_t>(o.vis & ~0x17);
                }
                select_wide(s, g, 4.0f / 3.0f);
                uint32_t both = 0, port_only = 0, lod_diff = 0;
                for (const SceneObject& o : g.objects) {
                    const auto it = game_lod.find(o.node);
                    if (it == game_lod.end()) ++port_only;
                    else { ++both; if (it->second != o.lod) ++lod_diff; }
                }
                std::printf("cull check at 4:3: candidates %zu, game drew %zu, port-side test keeps %zu: %u in both, %u only port, %zu only game, %u with a different LOD\n",
                            f.objects.size(), game_lod.size(), g.objects.size(), both, port_only, game_lod.size() - both, lod_diff);
            }
            if (draw_distance > 0) {
                select_draw_distance(s, f, wide_cull ? opt.aspect : 4.0f / 3.0f, wide_cull ? margin : 1.0f, false, draw_distance);
                const DrawDistanceStats& ds = draw_distance_stats();
                std::printf("draw distance %d: candidates %u, kept %u (beyond the arcade distance %u), finer LOD %u\n", draw_distance, ds.candidates, ds.kept,
                            ds.kept_beyond_distance, ds.lod_upgraded);
            } else if (wide_cull || check_cull) {
                uint32_t removed = 0;
                const uint32_t kept = select_wide(s, f, wide_cull ? opt.aspect : 4.0f / 3.0f, &removed, wide_cull ? margin : 1.0f);
                if (wide_cull) std::printf("wide cull (aspect %.4f, margin %.2f): %u objects the game culled are kept, %u stay culled (%u of them by draw distance)\n",
                                           opt.aspect, margin, kept, removed, g_wide_distance_rejects);
            }
            if(fp_slot>=0){
                FirstPersonCamera camera;
                const SceneFrame original=f;
                // Settle the camera on a held snapshot at 60 Hz. The hero
                // always uses the animation frame captured by the game.
                for(int i=0;i<=pose_frames;++i){
                    if(i)f=original;
                    if(!camera.apply(s,f,fp_slot,i/60.,0,0,384.f*opt.aspect))throw std::runtime_error("missing first-person player");
                }
            }
        };
        if (!history.empty()) { const std::vector<uint8_t> h = load_snapshot(history); capture(h, fh); have_history = true; }
        capture(ram_a, fa);
        if (!ram_b.empty()) capture(ram_b, fb);
        if (features) report_features(GuestRam(ram_a.data()), fa, textures);

        // --foreign-device: device and queue created here, as a presenter would, and handed over
        struct Foreign {
            IDXGIFactory6* factory = nullptr; IDXGIAdapter1* adapter = nullptr; ID3D12Device* device = nullptr; ID3D12CommandQueue* queue = nullptr;
            ~Foreign() {
                if (queue) { const ULONG n = queue->Release(); if (n) std::printf("foreign queue: %lu references left\n", n); }
                if (device) { const ULONG n = device->Release(); std::printf("foreign device: %lu references left after the renderer and the tool released theirs\n", n); }
                if (adapter) adapter->Release();
                if (factory) factory->Release();
            }
        } fd;
        if (foreign) {
            hr(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(&fd.factory)), "factory");
            if (binding.warp) hr(fd.factory->EnumWarpAdapter(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&fd.adapter)), "warp adapter");
            else hr(fd.factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&fd.adapter)), "adapter");
            hr(D3D12CreateDevice(fd.adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&fd.device)), "device");
            D3D12_COMMAND_QUEUE_DESC qd{};
            hr(fd.device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&fd.queue)), "queue");
            binding.device = fd.device; binding.queue = fd.queue;
            std::printf("foreign device %p and queue %p created by the tool\n", static_cast<void*>(fd.device), static_cast<void*>(fd.queue));
        }
        if (std::getenv("GDL_SCENE_D3D_DEBUG")) {
            // D3D12 debug layer (needs the Graphics Tools feature): the messages are listed when the frame is done
            ID3D12Debug* dbg = nullptr;
            if (SUCCEEDED(D3D12GetDebugInterface(__uuidof(ID3D12Debug), reinterpret_cast<void**>(&dbg)))) { dbg->EnableDebugLayer(); dbg->Release(); }
            else std::fprintf(stderr, "D3D12 debug layer not available\n");
        }
        SceneRenderer renderer(opt, &textures, binding);
        struct DebugDump {
            SceneRenderer& r;
            ~DebugDump() {
                if (!std::getenv("GDL_SCENE_D3D_DEBUG")) return;
                ID3D12InfoQueue* iq = nullptr;
                if (FAILED(r.device()->QueryInterface(__uuidof(ID3D12InfoQueue), reinterpret_cast<void**>(&iq)))) return;
                const UINT64 n = iq->GetNumStoredMessages();
                UINT64 errors = 0;
                for (UINT64 k = 0; k < n; ++k) {
                    SIZE_T len = 0;
                    iq->GetMessage(k, nullptr, &len);
                    std::vector<char> buf(len);
                    auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
                    if (FAILED(iq->GetMessage(k, m, &len))) continue;
                    if (m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++errors;
                    if (k < 25 || m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) std::printf("  D3D12 [%d] %s\n", static_cast<int>(m->Severity), m->pDescription);
                }
                std::printf("D3D12 debug layer: %llu messages, %llu errors\n", static_cast<unsigned long long>(n), static_cast<unsigned long long>(errors));
                iq->Release();
            }
        } debug_dump{renderer};
        if (foreign && (renderer.device() != fd.device || renderer.queue() != fd.queue)) { std::fprintf(stderr, "renderer did not adopt the foreign device\n"); return 1; }
        Offscreen off(renderer.device(), renderer.queue(), opt.width, opt.height);
        const OutputTargets targets = off.targets(split, want_raw);
        std::vector<uint8_t> pmask;
        std::vector<uint8_t> colour, layer;
        std::vector<float> motion, depth;
        const uint32_t W = opt.width, H = opt.height;

        // writes the files of one rendered frame
        auto emit = [&](const std::string& prefix, const FrameInfo& info, const char* label) {
            off.read(colour, motion, depth, layer, want_raw ? 31 : 15, &pmask);
            if (want_raw) write_png_grey(prefix + "_mask.png", pmask, W, H);
            if (split) {
                write_png(prefix + "_2d.png", layer, W, H, true);
                write_png(prefix + "_3d.png", colour, W, H);     // 3D only, before the gamma table: the upscaler input
                // composite: 2D (premultiplied) over 3D, then the gamma table
                for (size_t i = 0; i < colour.size(); i += 4) {
                    const unsigned ia = 255 - layer[i + 3];
                    for (int c = 0; c < 3; ++c) colour[i + c] = static_cast<uint8_t>(std::min(255u, layer[i + c] + (colour[i + c] * ia + 127) / 255));
                }
                if (user_gamma) apply_gamma(colour, info.gamma);
            }
            write_png(prefix + ".png", colour, W, H);
            if (want_raw) {
                write_raw(prefix + "_depth.f32", depth.data(), depth.size() * 4);
                write_raw(prefix + "_motion.f32", motion.data(), motion.size() * 4);
                FILE* j = std::fopen((prefix + ".json").c_str(), "wb");
                if (!j) throw std::runtime_error("cannot write " + prefix + ".json");   // was a null FILE* handed to fprintf
                std::fprintf(j, "{\"width\":%u,\"height\":%u,\"colour\":\"%s.png (RGB8, DAC gamma %s)\",\n"
                                "\"depth\":\"_depth.f32: float32 little-endian, row-major from the top row; reverse-Z, depth = near / view z, 0 = nothing drawn\",\n"
                                "\"motion\":\"_motion.f32: 2 x float32 per pixel (x, y); previous minus current position in pixels, x right, y down\",\n"
                                "\"near\":%.9g,\"game_width\":%.9g,\"jitter_pixels\":[%.9g,%.9g],\"jitter_index\":%u,\n"
                                "\"jitter\":\"the picture is shifted by (+x, +y) pixels (x right, y down): ndc += (2x/width, -2y/height); motion vectors exclude jitter\",\n"
                                "\"label\":\"%s\",\n",
                             W, H, prefix.substr(prefix.find_last_of("/\\") + 1).c_str(), (opt.gamma || (split && user_gamma)) ? "applied" : "not applied",
                             info.near_z, info.game_width, info.jitter_x, info.jitter_y, info.jitter_index, label);
                auto arr = [&](const char* name, const float* p, int n) {
                    std::fprintf(j, "\"%s\":[", name);
                    for (int k = 0; k < n; ++k) std::fprintf(j, "%s%.9g", k ? "," : "", p[k]);
                    std::fprintf(j, "],\n");
                };
                std::fprintf(j, "\"jitter_phases\":%u,\"window_ltrb\":[%u,%u,%u,%u],\n", info.jitter_phases, info.window[0], info.window[1], info.window[2], info.window[3]);
                arr("view", info.view, 12); arr("prev_view", info.prev_view, 12);
                arr("projection", info.projection, 16); arr("prev_projection", info.prev_projection, 16);
                arr("camera_position", info.camera_position, 3); arr("prev_camera_position", info.prev_camera_position, 3);
                std::fprintf(j, "\"tan_half_fov\":[%.9g,%.9g],\n"
                                "\"matrices\":\"view: world to view, 3x4 row-major, view space x right, y up, z forward; projection: 4x4 row-major for column vectors, "
                                "unjittered, clip.w = view z, depth = near / view z; window_ltrb: the 3D window in pixels, outside it is the HUD strip\"}\n",
                             info.tan_half_fov_x, info.tan_half_fov_y);
                std::fclose(j);
            }
            if (want_mv) {
                std::vector<uint8_t> dbg(colour.size(), 255);
                for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i) {
                    dbg[i * 4] = static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, (0.5f + motion[i * 2] * mv_scale) * 255.0f)));
                    dbg[i * 4 + 1] = static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, (0.5f + motion[i * 2 + 1] * mv_scale) * 255.0f)));
                    dbg[i * 4 + 2] = 127;
                }
                write_png(prefix + "_mv.png", dbg, W, H);
            }
        };
        auto pair_by_node = [](const SceneFrame& cur, const SceneFrame& prev, std::vector<int>& idx) {
            std::unordered_map<uint64_t, int> m;
            for (size_t i = 0; i < prev.objects.size(); ++i) m.emplace((static_cast<uint64_t>(prev.objects[i].node) << 32) | prev.objects[i].generation, static_cast<int>(i));
            idx.assign(cur.objects.size(), -1);
            for (size_t i = 0; i < cur.objects.size(); ++i) {
                const auto it = m.find((static_cast<uint64_t>(cur.objects[i].node) << 32) | cur.objects[i].generation);
                if (it != m.end()) idx[i] = it->second;
            }
        };
        FrameInfo info;
        if (mv_check) {
            // Static geometry under camera motion: the previous frame is this frame seen from a camera
            // moved by a known rigid step. Every motion vector must equal the reprojection of the
            // pixel through its depth.
            const SceneFrame& cur = fa;
            const GuestRam s(ram_a.data());
            SceneFrame prev = cur;
            const float ang = 0.02f, cs = std::cos(ang), sn = std::sin(ang);
            const Mat34 step = {cs, 0, -sn, 0, 1, 0, sn, 0, cs, 0.6f, 0.25f, -0.4f};       // yaw + translation in camera space
            prev.view.cam_matrix = mat_concat(cur.view.cam_matrix, step);
            prev.view.view_matrix = mat_rigid_inverse(prev.view.cam_matrix);
            std::vector<int> idx(cur.objects.size());
            for (size_t i = 0; i < prev.objects.size(); ++i) { prev.objects[i].model_view = mat_concat(prev.view.view_matrix, cur.objects[i].world); idx[i] = static_cast<int>(i); }
            renderer.render(s, cur, &prev, &idx, targets, &info);
            off.read(colour, motion, depth, layer);
            const ViewState& v = cur.view;
            const float gw = renderer.game_width(), xc = v.xcenter + (gw - 512.0f) * 0.5f;
            double sum = 0, worst = 0, sum_mag = 0;
            size_t n = 0, over = 0;
            for (uint32_t y = 0; y < H; ++y)
                for (uint32_t x = 0; x < W; ++x) {
                    const size_t i = static_cast<size_t>(y) * W + x;
                    if (depth[i] <= 0.0f) continue;
                    const float z = info.near_z / depth[i];
                    const float sx = (x + 0.5f - info.jitter_x) * gw / W, sy = 384.0f - (y + 0.5f - info.jitter_y) * 384.0f / H;
                    const float pv[3] = {(sx - xc) / v.xscale * z, (sy - v.ycenter) / v.yscale * z, z};
                    float wp[3], pp[3];
                    mat_xform(v.cam_matrix, pv, wp);
                    mat_xform(prev.view.view_matrix, wp, pp);
                    if (pp[2] <= 1e-3f) continue;
                    const float psx = pp[0] / pp[2] * v.xscale + xc, psy = pp[1] / pp[2] * v.yscale + v.ycenter;
                    const float ex = (psx - sx) * W / gw, ey = -(psy - sy) * H / 384.0f;
                    const double e = std::hypot(motion[i * 2] - ex, motion[i * 2 + 1] - ey);
                    sum += e; worst = std::max(worst, e); sum_mag += std::hypot(ex, ey); ++n;
                    if (e > 0.05) ++over;
                }
            std::printf("motion-vector check (static scene, camera yaw %.2f deg + translation): %zu pixels with depth, mean |vector| %.3f px, "
                        "mean error %.5f px, worst %.4f px, %zu pixels (%.3f%%) above 0.05 px\n",
                        ang * 57.29578f, n, n ? sum_mag / n : 0.0, n ? sum / n : 0.0, worst, over, n ? 100.0 * over / n : 0.0);
            return 0;
        }
        if (ram_b.empty() || ts.empty()) {
            // single frame (the last snapshot given); previous = the snapshot before it, if any
            const bool two = !ram_b.empty();
            const SceneFrame& cur = two ? fb : fa;
            const SceneFrame* prev = two ? &fa : (have_history ? &fh : nullptr);
            const GuestRam s(two ? ram_b.data() : ram_a.data());
            std::vector<int> idx;
            if (prev) pair_by_node(cur, *prev, idx);
            // GDL_SCENE_WARM=N: N frames first, so effects with their own clock (GDL_SCENE_FX_TEST_DT) have advanced
            if (const char* warm = std::getenv("GDL_SCENE_WARM"))
                for (int w = std::atoi(warm); w > 0; --w) renderer.render(s, cur, prev, prev ? &idx : nullptr, targets, nullptr);
            renderer.render(s, cur, prev, prev ? &idx : nullptr, targets, &info);
            const RenderStats first = renderer.stats();
            emit(out, info, "frame");
            print_stats("frame", first);
            if (!flush_other.empty()) {
                // level change inside one run: flush, another level, flush, back
                const std::vector<uint8_t> first_picture = colour;
                const std::vector<uint8_t> ram_o = load_snapshot(flush_other);
                SceneCapture cap_o;
                SceneFrame fo;
                cap_o.capture(ram_o.data(), fo, keep_hidden);
                if (keep_hidden) fo.retain_water_world(true);
                if (!mirror_world) fo.water_world.reset();
                renderer.flush_caches();
                FrameInfo io;
                renderer.render(GuestRam(ram_o.data()), fo, nullptr, nullptr, targets, &io);
                const RenderStats so = renderer.stats();
                emit(out + "_other", io, "other level after flush_caches()");
                print_stats("other level after flush", so);
                renderer.flush_caches();
                renderer.render(s, cur, prev, prev ? &idx : nullptr, targets, &info);
                const RenderStats sa = renderer.stats();
                off.read(colour, motion, depth, layer);
                size_t diff = 0;
                for (size_t i = 0; i < colour.size(); ++i) if (colour[i] != first_picture[i]) ++diff;
                print_stats("first level again after flush", sa);
                std::printf("flush test: first level rendered again after two flushes differs in %zu of %zu bytes\n", diff, colour.size());
            }
            if (bench > 0 && async_bench) {
                // frames submitted back to back without waiting for the GPU (two frame contexts)
                const std::vector<uint8_t> sync_picture = colour;
                RenderOptions ao = opt;
                ao.sync = false;
                SceneRenderer ar(ao, &textures, binding);
                Offscreen aoff(ar.device(), ar.queue(), opt.width, opt.height);
                const OutputTargets at = aoff.targets(split);
                ar.render(s, cur, prev, prev ? &idx : nullptr, at, nullptr);      // first frame: uploads
                ar.wait_for_gpu();
                const uint32_t waits0 = ar.stats().waits;
                double cpu = 0, cmax = 0;
                LARGE_INTEGER q0, q1, qf;
                QueryPerformanceFrequency(&qf);
                QueryPerformanceCounter(&q0);
                for (int i = 0; i < bench; ++i) {
                    ar.render(s, cur, prev, prev ? &idx : nullptr, at, nullptr);
                    cpu += ar.stats().cpu_ms; cmax = std::max(cmax, ar.stats().cpu_ms);
                }
                QueryPerformanceCounter(&q1);
                const uint32_t waits = ar.stats().waits - waits0;
                ar.wait_for_gpu();
                std::vector<uint8_t> c2, l2; std::vector<float> m2, d2;
                aoff.read(c2, m2, d2, l2);
                size_t diff = 0;
                for (size_t i = 0; i < c2.size(); ++i) if (c2[i] != sync_picture[i]) ++diff;
                std::printf("async bench %d frames at %ux%u msaa %u: render() mean %.3f ms, worst %.3f ms, %.3f ms per frame wall; waited for the GPU %u times; "
                            "last gpu %.3f ms; picture differs from the synchronous one in %zu bytes\n",
                            bench, opt.width, opt.height, opt.msaa, cpu / bench, cmax, (q1.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart / bench, waits,
                            ar.stats().gpu_ms, diff);
            } else if (bench > 0) {
                double gpu = 0, cpu = 0, gmin = 1e30;
                for (int i = 0; i < bench; ++i) {
                    renderer.render(s, cur, prev, prev ? &idx : nullptr, targets, nullptr);
                    gpu += renderer.stats().gpu_ms; cpu += renderer.stats().cpu_ms; gmin = std::min(gmin, renderer.stats().gpu_ms);
                }
                std::printf("bench %d frames at %ux%u msaa %u aniso %u: gpu mean %.3f ms, best %.3f ms; cpu (record + submit + wait) mean %.2f ms\n",
                            bench, opt.width, opt.height, opt.msaa, opt.aniso, gpu / bench, gmin, cpu / bench);
            }
        } else {
            const GuestRam sb(ram_b.data());
            SceneInterpolator interp;
            interp.options.one_sided_hold = !switch_half;
            SceneFrame cur, prevf;
            for (float t : ts) {
                const InterpResult r = interp.interpolate(fa, fb, t, cur);
                // previous displayed frame: t - step inside the pair, or the last step of the pair (history, A);
                // the pairing of the objects is the one of the driver (scene_driver.h)
                std::vector<ObjectOrigin> origin_cur, origin_prev;
                object_origins(cur, &interp.object_info(), fa.serial, fb.serial, origin_cur);
                const float tp = t - mv_step;
                if (tp >= 0.0f || !have_history) {
                    interp.interpolate(fa, fb, std::max(tp, 0.0f), prevf);
                    object_origins(prevf, &interp.object_info(), fa.serial, fb.serial, origin_prev);
                } else {
                    SceneInterpolator hi;
                    hi.options.one_sided_hold = !switch_half;
                    hi.interpolate(fh, fa, std::min(1.0f, 1.0f + tp), prevf);
                    object_origins(prevf, &hi.object_info(), fh.serial, fa.serial, origin_prev);
                }
                std::vector<int> idx;
                pair_with_previous(origin_cur, origin_prev, idx);
                if (pair_check) {
                    // the pairing this tool used before the driver existed (interpolator indices only), for comparison
                    SceneInterpolator oi_interp, pi_interp;
                    oi_interp.options.one_sided_hold = pi_interp.options.one_sided_hold = !switch_half;
                    SceneFrame tmp_cur, tmp_prev;
                    oi_interp.interpolate(fa, fb, t, tmp_cur);
                    const std::vector<ObjectInterpInfo> oi = oi_interp.object_info();
                    std::vector<int> old_idx(tmp_cur.objects.size(), -1);
                    if (tp >= 0.0f || !have_history) {
                        pi_interp.interpolate(fa, fb, std::max(tp, 0.0f), tmp_prev);
                        const std::vector<ObjectInterpInfo>& pi = pi_interp.object_info();
                        std::unordered_map<uint32_t, int> ma, mb;
                        for (size_t i = 0; i < pi.size(); ++i) {
                            if (pi[i].index_a >= 0) ma.emplace(static_cast<uint32_t>(pi[i].index_a), static_cast<int>(i));
                            if (pi[i].index_b >= 0) mb.emplace(static_cast<uint32_t>(pi[i].index_b), static_cast<int>(i));
                        }
                        for (size_t i = 0; i < oi.size(); ++i) {
                            if (oi[i].index_b >= 0) { const auto it = mb.find(static_cast<uint32_t>(oi[i].index_b)); if (it != mb.end()) { old_idx[i] = it->second; continue; } }
                            if (oi[i].index_a >= 0) { const auto it = ma.find(static_cast<uint32_t>(oi[i].index_a)); if (it != ma.end()) old_idx[i] = it->second; }
                        }
                    } else {
                        pi_interp.interpolate(fh, fa, std::min(1.0f, 1.0f + tp), tmp_prev);
                        const std::vector<ObjectInterpInfo>& pi = pi_interp.object_info();
                        std::unordered_map<uint32_t, int> from_a;
                        for (size_t i = 0; i < pi.size(); ++i) if (pi[i].index_b >= 0) from_a.emplace(static_cast<uint32_t>(pi[i].index_b), static_cast<int>(i));
                        for (size_t i = 0; i < oi.size(); ++i)
                            if (oi[i].index_a >= 0) { const auto it = from_a.find(static_cast<uint32_t>(oi[i].index_a)); if (it != from_a.end()) old_idx[i] = it->second; }
                    }
                    size_t same = 0, both_differ = 0, only_new = 0, only_old = 0;
                    for (size_t i = 0; i < idx.size() && i < old_idx.size(); ++i) {
                        if (idx[i] == old_idx[i]) ++same;
                        else if (old_idx[i] < 0) ++only_new;
                        else if (idx[i] < 0) ++only_old;
                        else ++both_differ;
                    }
                    std::printf("pair check t=%.3f (previous %s): %zu objects, %zu identical, %zu paired only by the driver, %zu paired only by the old code, %zu paired differently\n",
                                t, (tp >= 0.0f || !have_history) ? "inside the pair" : "last step of the pair before", idx.size(), same, only_new, only_old, both_differ);
                }
                const SceneFrame* prev = &prevf;
                renderer.render(sb, cur, prev, &idx, targets, &info);
                char name[64];
                std::snprintf(name, sizeof name, "_t%04d", static_cast<int>(std::lround(t * 1000)));
                char label[112];
                std::snprintf(label, sizeof label, "t=%.3f (cut 0x%X, matched %u, only A %u, only B %u, excluded %u)", t, r.cut, r.matched, r.only_a, r.only_b, r.excluded);
                const RenderStats st = renderer.stats();
                emit(out + name, info, label);
                print_stats(label, st);
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
