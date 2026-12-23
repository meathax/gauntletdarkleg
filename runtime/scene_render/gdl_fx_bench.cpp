// gdl_fx_bench: the review bench of the gore and explosion effects. It runs the capture, the gore tracker and the scene
// renderer over real gameplay, frame by frame, off-screen, so the same kill can be looked at again after every change.
//
//   gdl_fx_bench --tape FILE --disk IMG --out PREFIX --at T1,T2,... [options]     a recorded fight (GDL_RAM_TAPE, ram_tape.h); T = game time
//   gdl_fx_bench --snap SNAP --disk IMG --out PREFIX --at T1,T2,... [options]     one held RAM image; T = seconds after the start
//   gdl_fx_bench --tape FILE --list --disk IMG                                    the deaths and explosion objects of a tape
//
//   --every S --from A --to B     a sequence of pictures instead of --at
//   --start T                     first tape time the tracker sees (default 12 s before the first picture)
//   --pre S                       seconds rendered before the first picture (default 1.2: GPU particles need their history)
//   --kill SLOT[+SLOT..]@T[:ELEMENT]   snapshot: these creatures die at T (all = every living one; element 0..4)
//   --hit SLOT[+SLOT..]@T[:SHARE]      snapshot: these creatures lose this share of their health at T (default 0.2)
//   --blow DX,DZ                  snapshot: the killing blow comes along this direction (player 1 is put on that side)
//   --look WHERE[:DIST[:YAW[:PITCH[:ZOOM]]]]   orbit camera; WHERE = creature slot (s3), player (p0) or X,Y,Z; degrees
//   --look-up H                   the orbit camera looks H higher at a creature or player
//   --near-to X,Y,Z,R             names the objects within R of a point at every picture (model folder, number, textures)
//   --cam R,U,F[,YAW,PITCH,ROLL,ZOOM]  camera relative to the game's own; --first-person SLOT
//   --fill-band  --size WxH --aspect W:H --msaa N --gore LEVEL --fx N --decals N --enhancements MASK --no-hud --rt LEVEL --shader-cache DIR
//   --raw                         also PREFIX_*_depth.f32 / _motion.f32; --time N: N extra renders per picture, mean GPU / CPU ms
//
// Everything else follows the GDL_SCENE_* variables like the game. Pictures: PREFIX_<ms>.png.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include "scene_capture.h"
#include "ram_tape.h"
#include "scene_fsys_adapter.h"
#include "scene_geometry.h"
#include "scene_driver.h"
#include "scene_offscreen.h"
#include "scene_renderer.h"
#include "scene_draw_distance.h"
#include "scene_weather.h"
#include "first_person_camera.h"
#include "title_camera.h"
#include "gpu/d3d_debug.h"
#include "gpu/rt/rt_lighting.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace gdl::scene;
using namespace gdl::scene_render;

namespace {

constexpr uint32_t kCreatures = 0x80220BB0u, kCreatureStride = 0x368u, kCreatureCount = 0x8021CD28u, kFlashElements = 0x8022FE90u,
                   kPlayers = 0x8021E3F0u, kPlayerStride = 0x964u, kGameTime = 0x8021CF58u, kDt = 0x8021CF5Cu, kVbl = 0x8021CC94u;

struct Kill { std::vector<int> slots; bool all = false, done = false; double at = 0.0; int element = -1; float share = 0.0f; };
struct Look { bool on = false; char what = 0; int index = 0; float at[3] = {}; float dist = 9.0f, yaw = 0.0f, pitch = 30.0f, zoom = 1.0f; bool held = false; };

uint32_t get32(const std::vector<uint8_t>& r, uint32_t a) { uint32_t v; std::memcpy(&v, r.data() + (a - 0x80000000u), 4); return v; }
float getf(const std::vector<uint8_t>& r, uint32_t a) { float v; std::memcpy(&v, r.data() + (a - 0x80000000u), 4); return v; }
void put32(std::vector<uint8_t>& r, uint32_t a, uint32_t v) { std::memcpy(r.data() + (a - 0x80000000u), &v, 4); }
void putf(std::vector<uint8_t>& r, uint32_t a, float v) { std::memcpy(r.data() + (a - 0x80000000u), &v, 4); }

std::vector<uint8_t> load_ram(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); std::exit(1); }
    f.seekg(0, std::ios::end);
    const size_t n = static_cast<size_t>(f.tellg());
    if (n < kGuestRamSize) { std::fprintf(stderr, "%s: not a RAM image\n", path.c_str()); std::exit(1); }
    std::vector<uint8_t> ram(kGuestRamSize);
    f.seekg(n >= kGuestRamSize + 824 ? 824 : 0);        // a gdl_port snapshot, or the plain image
    f.read(reinterpret_cast<char*>(ram.data()), kGuestRamSize);
    return ram;
}

std::vector<double> numbers(const std::string& v, char sep = ',') {
    std::vector<double> out;
    for (size_t p = 0; p < v.size();) { size_t e = v.find(sep, p); if (e == std::string::npos) e = v.size(); out.push_back(std::atof(v.substr(p, e - p).c_str())); p = e + 1; }
    return out;
}

// The camera on a sphere round a point: yaw 0 looks along world +z, a positive pitch looks down.
void orbit(SceneFrame& f, const float at[3], const Look& l) {
    const float yaw = l.yaw * 0.0174532925f, pitch = l.pitch * 0.0174532925f;
    const float fwd[3] = {std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    // the game's view matrices keep their handedness: right = up x forward or its mirror, as the captured camera has it
    const Mat34& old = f.view.cam_matrix;
    const float det = old[0] * (old[4] * old[8] - old[5] * old[7]) - old[3] * (old[1] * old[8] - old[2] * old[7]) + old[6] * (old[1] * old[5] - old[2] * old[4]);
    float right[3] = {fwd[2], 0.0f, -fwd[0]};
    const float rl = std::max(1e-5f, std::sqrt(right[0] * right[0] + right[2] * right[2]));
    for (float& c : right) c /= rl;
    float up[3] = {fwd[1] * right[2] - fwd[2] * right[1], fwd[2] * right[0] - fwd[0] * right[2], fwd[0] * right[1] - fwd[1] * right[0]};
    if (up[1] < 0.0f) for (float& c : up) c = -c;
    const float d2 = right[0] * (up[1] * fwd[2] - up[2] * fwd[1]) - up[0] * (right[1] * fwd[2] - right[2] * fwd[1]) + fwd[0] * (right[1] * up[2] - right[2] * up[1]);
    if (det * d2 < 0.0f) for (float& c : right) c = -c;
    Mat34 cam{};
    for (int k = 0; k < 3; ++k) { cam[k] = right[k]; cam[3 + k] = up[k]; cam[6 + k] = fwd[k]; cam[9 + k] = at[k] - fwd[k] * l.dist; }
    TitleCamera::transform(f, mat_concat(mat_rigid_inverse(old), cam), l.zoom);
}

void pair_by_node(const SceneFrame& cur, const SceneFrame& prev, std::vector<int>& idx) {
    std::unordered_map<uint64_t, int> m;
    for (size_t i = 0; i < prev.objects.size(); ++i) m.emplace((static_cast<uint64_t>(prev.objects[i].node) << 32) | prev.objects[i].generation, static_cast<int>(i));
    idx.assign(cur.objects.size(), -1);
    for (size_t i = 0; i < cur.objects.size(); ++i) {
        const auto it = m.find((static_cast<uint64_t>(cur.objects[i].node) << 32) | cur.objects[i].generation);
        if (it != m.end()) idx[i] = it->second;
    }
}

} // namespace

int run(int argc, char** argv) {
    std::string tape_path, snap_path, disk_path, out;
    std::vector<double> at;
    std::vector<Kill> kills;
    double every = 0, from = 0, to = -1, start = -1e9, pre = 1.2, step = 1.0 / 60.0;
    Look look;
    bool list = false, raw = false, free_cam = false, own_blow = false;
    float blow[2] = {}, look_up = 0.0f;
    std::vector<double> near_to;
    int fp_slot = -1, timing = 0, draw_distance = 2;
    TitlePose cam_pose;
    RenderOptions opt;
    opt.sync = true; opt.width = 1280; opt.height = 720; opt.aspect = 16.0f / 9.0f; opt.msaa = 4; opt.aniso = 8; opt.gpu_fx = 2; opt.decals = 2; opt.gore_level = 5;
    opt.enhancements = kSceneEnhancementMask; opt.material_model = 1; opt.pbr_texture_detail = 2; opt.particle_quality = 2; opt.environment_lighting = 2;
    opt.transparent_surfaces = 1; opt.pt_adaptive = false;
    if (const char* sc = std::getenv("GDL_SHADER_CACHE")) if (*sc) opt.shader_cache_dir = sc;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(1); } return argv[++i]; };
        if (a == "--tape") tape_path = next();
        else if (a == "--snap") snap_path = next();
        else if (a == "--disk") disk_path = next();
        else if (a == "--out") out = next();
        else if (a == "--at") at = numbers(next());
        else if (a == "--every") every = std::atof(next().c_str());
        else if (a == "--from") from = std::atof(next().c_str());
        else if (a == "--to") to = std::atof(next().c_str());
        else if (a == "--start") start = std::atof(next().c_str());
        else if (a == "--pre") pre = std::atof(next().c_str());
        else if (a == "--step") step = std::atof(next().c_str());
        else if (a == "--list") list = true;
        else if (a == "--raw") raw = true;
        else if (a == "--time") timing = std::atoi(next().c_str());
        else if (a == "--no-hud") opt.hud = false;
        else if (a == "--fill-band") opt.fill_hud_band = true;
        else if (a == "--msaa") opt.msaa = static_cast<unsigned>(std::atoi(next().c_str()));
        else if (a == "--gore") opt.gore_level = static_cast<unsigned>(std::clamp(std::atoi(next().c_str()), 0, 5));
        else if (a == "--fx") opt.gpu_fx = static_cast<unsigned>(std::clamp(std::atoi(next().c_str()), 0, 2));
        else if (a == "--decals") opt.decals = static_cast<unsigned>(std::clamp(std::atoi(next().c_str()), 0, 2));
        else if (a == "--enhancements") opt.enhancements = static_cast<unsigned>(std::strtoul(next().c_str(), nullptr, 0)) & kSceneEnhancementMask;
        else if (a == "--rt") opt.rt_level = gdl::rt::parse_level(next().c_str());
        else if (a == "--rt-debug") opt.rt_debug = std::atoi(next().c_str());
        else if (a == "--shader-cache") opt.shader_cache_dir = next();
        else if (a == "--draw-distance") draw_distance = draw_distance_parse(next().c_str());
        else if (a == "--first-person") fp_slot = std::atoi(next().c_str());
        else if (a == "--size") { const std::string v = next(); if (std::sscanf(v.c_str(), "%ux%u", &opt.width, &opt.height) != 2) { std::fprintf(stderr, "bad --size\n"); return 1; } }
        else if (a == "--aspect") { const std::string v = next(); float x = 4, y = 3; if (std::sscanf(v.c_str(), "%f:%f", &x, &y) != 2 || y <= 0) { std::fprintf(stderr, "bad --aspect\n"); return 1; } opt.aspect = x / y; }
        else if (a == "--look-up") look_up = float(std::atof(next().c_str()));
        else if (a == "--near-to") { near_to = numbers(next()); if (near_to.size() != 4) { std::fprintf(stderr, "bad --near-to\n"); return 1; } }
        else if (a == "--blow") { const auto v = numbers(next()); if (v.size() < 2) { std::fprintf(stderr, "bad --blow\n"); return 1; } blow[0] = float(v[0]); blow[1] = float(v[1]); own_blow = true; }
        else if (a == "--kill" || a == "--hit") {
            const std::string v = next();
            const size_t p = v.find('@');
            if (p == std::string::npos) { std::fprintf(stderr, "bad %s\n", a.c_str()); return 1; }
            Kill k;
            k.all = v.compare(0, p, "all") == 0;
            if (!k.all) for (double s : numbers(v.substr(0, p), '+')) k.slots.push_back(int(s));
            k.at = std::atof(v.c_str() + p + 1);
            if (a == "--hit") k.share = 0.2f;
            if (const size_t c = v.find(':', p); c != std::string::npos) { if (k.share > 0.0f) k.share = float(std::atof(v.c_str() + c + 1)); else k.element = std::atoi(v.c_str() + c + 1); }
            kills.push_back(k);
        } else if (a == "--look") {
            const std::string v = next();
            const size_t c = v.find(':');
            const std::string where = v.substr(0, c);
            look.on = true; look.what = where[0];
            if (look.what == 's' || look.what == 'p') look.index = std::atoi(where.c_str() + 1);
            else { const auto n = numbers(where); if (n.size() != 3) { std::fprintf(stderr, "bad --look\n"); return 1; } look.what = 0; for (int k = 0; k < 3; ++k) look.at[k] = float(n[k]); }
            if (c != std::string::npos) {
                const auto n = numbers(v.substr(c + 1), ':');
                if (n.size() > 0) look.dist = float(n[0]);
                if (n.size() > 1) look.yaw = float(n[1]);
                if (n.size() > 2) look.pitch = float(n[2]);
                if (n.size() > 3) look.zoom = float(n[3]);
            }
        } else if (a == "--cam") {
            float v[7] = {0, 0, 0, 0, 0, 0, 1};
            if (std::sscanf(next().c_str(), "%f,%f,%f,%f,%f,%f,%f", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6) < 3) { std::fprintf(stderr, "bad --cam\n"); return 1; }
            free_cam = true; cam_pose.eye[0] = v[0]; cam_pose.eye[1] = v[1]; cam_pose.eye[2] = v[2];
            cam_pose.yaw = v[3] * 0.0174532925f; cam_pose.pitch = v[4] * 0.0174532925f; cam_pose.roll = v[5] * 0.0174532925f; cam_pose.zoom = v[6];
        } else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
    }
    if (every > 0.0 && to > from) for (double t = from; t <= to + 1e-6; t += every) at.push_back(t);
    std::sort(at.begin(), at.end());
    if ((tape_path.empty() == snap_path.empty()) || (!list && (disk_path.empty() || out.empty() || at.empty()))) {
        std::fprintf(stderr, "usage: gdl_fx_bench --tape FILE | --snap SNAP --disk IMG --out PREFIX --at T1,T2,... [options] | --tape FILE --list\n");
        return 1;
    }
    // the same variables the live game fills its options from (scene_source.cpp)
    const auto env = [](const char* name, unsigned& value, int most) { if (const char* v = std::getenv(name)) if (*v) value = static_cast<unsigned>(std::clamp(std::atoi(v), 0, most)); };
    env("GDL_SCENE_PARTICLES", opt.particle_quality, 2);
    env("GDL_SCENE_MATERIALS", opt.material_model, 1);
    env("GDL_SCENE_PBR_TEXTURES", opt.pbr_texture_detail, 2);
    env("GDL_SCENE_TRANSPARENCY", opt.transparent_surfaces, 1);
    env("GDL_SCENE_ENVIRONMENT", opt.environment_lighting, 2);
    env("GDL_SCENE_GEOMETRY", opt.geometry_detail, 3);
    if (const char* v = std::getenv("GDL_SCENE_TRANSLUCENT_SHADOWS")) opt.translucent_shadows = std::clamp(std::atoi(v), 0, 2);
    if (opt.aniso > 1) opt.mips = true;
    opt.draw_distance = draw_distance;
    if (opt.rt_level > 0 || std::getenv("GDL_SCENE_RT")) opt.msaa = 1;
    try {
        TapeReader tape;
        std::vector<uint8_t> held;
        if (!tape_path.empty()) { if (!tape.open(tape_path)) { std::fprintf(stderr, "%s: not a RAM tape\n", tape_path.c_str()); return 1; } }
        else held = load_ram(snap_path);
        SceneCapture cap;
        cap.set_enhancements(opt.enhancements);
        cap.set_gore_level(static_cast<GoreLevel>(opt.gore_level));

        if (list) {
            // deaths by the creature table (state 10), explosion objects by the /weapons object numbers the renderer knows
            std::map<uint32_t, uint32_t> state;
            std::map<uint64_t, float> seen;
            SceneFrame f;
            std::unique_ptr<gdl::FsysDisk> list_disk;
            std::unique_ptr<FsysFileSource> list_files;
            if (!disk_path.empty()) { list_disk = std::make_unique<gdl::FsysDisk>(disk_path); list_files = std::make_unique<FsysFileSource>(*list_disk); }
            TextureSource names(list_files.get());
            std::map<uint32_t, bool> weapons;
            float first = -1.0f, last = 0.0f;
            uint64_t bytes_pages = 0;
            while (tape.next()) {
                bytes_pages += tape.record.pages;
                const auto& r = tape.ram;
                const float t = tape.record.game_time;
                if (first < 0.0f) first = t;
                last = t;
                const uint32_t n = std::min<uint32_t>(get32(r, kCreatureCount), 25u);
                for (uint32_t i = 0; i < 25; ++i) {
                    const uint32_t c = kCreatures + i * kCreatureStride, s = i < n ? get32(r, c + 0x9C) : 0u;
                    if (s == 10 && state[i] != 10 && state[i] != 0)
                        std::printf("death %.3f slot %u kind %u at %.1f,%.1f,%.1f height %.1f ai %d\n", t, i, get32(r, c), getf(r, c + 0x2C), getf(r, c + 0x30), getf(r, c + 0x34), getf(r, c + 0x220),
                                    int16_t(get32(r, c + 0x2EC) & 0xFFFF));
                    state[i] = s;
                }
                cap.capture(r.data(), f, false);
                for (const SceneObject& o : f.objects) {
                    const uint32_t id = o.obj_id & 0xFFFFu;
                    if (id != 0x51u && id != 0xA2u && !(id >= 0x81u && id <= 0x8Du) && !(id >= 0x67u && id <= 0x73u)) continue;
                    const uint32_t model = o.obj_id >> 16;
                    if (!weapons.count(model)) weapons[model] = !list_files || names.model_dir(GuestRam(r.data()), model) == "/weapons";
                    if (!weapons[model]) continue;
                    const uint64_t key = (static_cast<uint64_t>(o.node) << 32) | o.obj_id;
                    const auto it = seen.find(key);
                    if (it == seen.end() || t - it->second > 0.6f)
                        std::printf("object %.3f model %u id 0x%02X node %08X at %.1f,%.1f,%.1f radius %.2f\n", t, o.obj_id >> 16, id, o.node, o.world[9], o.world[10], o.world[11], o.radius);
                    seen[key] = t;
                }
            }
            std::printf("tape: %llu captures, game time %.2f..%.2f, %.0f KB per capture\n", static_cast<unsigned long long>(tape.count), first, last,
                        tape.count ? bytes_pages * 4.0 / double(tape.count) : 0.0);
            return 0;
        }

        gdl::FsysDisk disk(disk_path);
        FsysFileSource files(disk);
        TextureSource textures(&files);
        gdl::gpu::d3d_debug::enable();
        SceneRenderer renderer(opt, &textures, DeviceBinding());
        struct DebugDump { SceneRenderer& r; ~DebugDump() { gdl::gpu::d3d_debug::report(r.device(), stdout); } } debug_dump{renderer};
        Offscreen off(renderer.device(), renderer.queue(), opt.width, opt.height);
        const OutputTargets targets = off.targets(false, raw);
        std::vector<uint8_t> colour, layer;
        std::vector<float> motion, depth;
        SceneFrame frames[2];
        int cur = 0;
        bool have_prev = false;
        uint32_t last_state = 0, last_models = 0;
        FirstPersonCamera first_person;
        const float t0 = held.empty() ? 0.0f : getf(held, kGameTime);
        const uint32_t vbl0 = held.empty() ? 0u : get32(held, kVbl);
        if (start < -1e8) start = held.empty() ? at.front() - 12.0 : 0.0;
        size_t next_at = 0;
        uint64_t n = 0;
        while (next_at < at.size()) {
            double now;
            const std::vector<uint8_t>* ram;
            if (held.empty()) {
                if (!tape.next()) { std::fprintf(stderr, "the tape ends at %.2f\n", tape.record.game_time); break; }
                now = tape.record.game_time;
                if (now < start) continue;
                ram = &tape.ram;
            } else {
                now = double(n) * step;
                putf(held, kGameTime, t0 + float(now));
                putf(held, kDt, float(step));
                put32(held, kVbl, vbl0 + uint32_t(std::lround(now * 60.0)));
                for (Kill& k : kills) {
                    if (k.done || now + 1e-6 < k.at) continue;
                    k.done = true;
                    const uint32_t count = std::min<uint32_t>(get32(held, kCreatureCount), 25u);
                    for (uint32_t s = 0; s < count; ++s) {
                        const uint32_t c = kCreatures + s * kCreatureStride;
                        const uint32_t st = get32(held, c + 0x9C);
                        if (!st || st == 10 || (!k.all && std::find(k.slots.begin(), k.slots.end(), int(s)) == k.slots.end())) continue;
                        if (own_blow) for (int p = 0; p < 4; ++p) {
                            const uint32_t pl = kPlayers + uint32_t(p) * kPlayerStride;
                            if (get32(held, pl + 0xC8) != 1) continue;
                            putf(held, pl + 0x34, getf(held, c + 0x2C) - blow[0] * 2.5f);
                            putf(held, pl + 0x3C, getf(held, c + 0x34) - blow[1] * 2.5f);
                            break;
                        }
                        if (k.share > 0.0f) { putf(held, c + 0x1E4, getf(held, c + 0x1E4) * (1.0f - k.share)); continue; }
                        put32(held, c + 0x9C, 10);
                        if (k.element >= 0) put32(held, c + 0x1D0, get32(held, kFlashElements + 4u * uint32_t(std::min(k.element, 4))));
                        putf(held, c + 0x1E4, 0.0f);
                        std::printf("kill %.3f slot %u kind %u at %.1f,%.1f,%.1f\n", now, s, get32(held, c), getf(held, c + 0x2C), getf(held, c + 0x30), getf(held, c + 0x34));
                    }
                }
                ram = &held;
            }
            ++n;
            SceneFrame& f = frames[cur];
            const bool moved_camera = free_cam || look.on || fp_slot >= 0;
            cap.capture(ram->data(), f, moved_camera || draw_distance > 0);
            const GuestRam s(ram->data());
            if (now < at[next_at] - pre && !have_prev) continue;      // the tracker needs the past, the renderer only the last second
            if (look.on) {
                float p[3] = {look.at[0], look.at[1], look.at[2]};
                if (look.what && !look.held) {
                    const uint32_t a = look.what == 's' ? kCreatures + uint32_t(look.index) * kCreatureStride + 0x2C : kPlayers + uint32_t(look.index) * kPlayerStride + 0x34;
                    for (int k = 0; k < 3; ++k) p[k] = look.at[k] = getf(*ram, a + 4u * uint32_t(k));
                    p[1] = look.at[1] += 0.8f + look_up;
                    look.held = look.what == 's';                     // the body is gone soon: the camera stays where it was
                }
                orbit(f, p, look);
            }
            if (free_cam) TitleCamera::transform(f, cam_pose);
            if (draw_distance > 0) select_draw_distance(s, f, opt.aspect, 1.0f, false, draw_distance);
            if (fp_slot >= 0 && !first_person.apply(s, f, fp_slot, now, 0, 0, 384.f * opt.aspect)) { std::fprintf(stderr, "no player in slot %d\n", fp_slot); return 1; }
            if (!held.empty() ? false : (f.state.game_state != last_state || f.state.model_count != last_models)) {
                if (last_models) { renderer.flush_caches(); textures.reset(); }
                last_state = f.state.game_state; last_models = f.state.model_count;
            }
            if (held.empty()) renderer.refresh_texture_state(s);
            std::vector<int> idx;
            const SceneFrame* prev = have_prev ? &frames[cur ^ 1] : nullptr;
            if (prev) pair_by_node(f, *prev, idx);
            const bool wanted = now + 1e-4 >= at[next_at];
            FrameInfo info;
            renderer.render(s, f, prev, prev ? &idx : nullptr, targets, &info);
            if (wanted) {
                const RenderStats st = renderer.stats();
                double gpu = st.gpu_ms, cpu = st.cpu_ms;
                if (timing > 0) {
                    gpu = cpu = 0;
                    for (int k = 0; k < timing; ++k) { renderer.render(s, f, prev, prev ? &idx : nullptr, targets, nullptr); gpu += renderer.stats().gpu_ms; cpu += renderer.stats().cpu_ms; }
                    gpu /= timing; cpu /= timing;
                }
                off.read(colour, motion, depth, layer, raw ? 15 : 1);
                char name[32];
                std::snprintf(name, sizeof name, "_%06d", static_cast<int>(std::lround(at[next_at] * 1000.0)));
                write_png(out + name + ".png", colour, opt.width, opt.height);
                if (raw) { write_raw(out + name + "_depth.f32", depth.data(), depth.size() * 4); write_raw(out + name + "_motion.f32", motion.data(), motion.size() * 4); }
                static const bool list_pools = std::getenv("GDL_GORE_POOLS") != nullptr;      // where the liquid on the floor comes from
                if (list_pools) for (const auto& q : f.gore.pools) if (q.radius_x > 0.5f)
                    std::printf("  pool %.1f,%.1f,%.1f born %.2f size %.2fx%.2f grow %.2f spray %.1f material %d colour %.3f %.3f %.3f alpha %.2f\n", q.center[0], q.center[1], q.center[2],
                                q.born, q.radius_x, q.radius_z, q.grow, q.spray, static_cast<int>(q.material), q.colour[0], q.colour[1], q.colour[2], q.alpha);
                std::printf("%s%s.png t %.3f gore pools %zu frags %zu drops %zu bursts %zu | fx groups %u spawned %u decals %u | gpu %.3f ms cpu %.2f ms\n", out.c_str(), name, now, f.gore.pools.size(),
                            f.gore.fragments.size(), f.gore.drops.size(), f.gore.bursts.size(), st.fx_groups, st.fx_spawned, st.fx_decals, gpu, cpu);
                if (!near_to.empty()) {
                    GeometryCache geometry;
                    for (const SceneObject& o : f.objects) {
                        const double dx = o.world[9] - near_to[0], dy = o.world[10] - near_to[1], dz = o.world[11] - near_to[2];
                        if (dx * dx + dy * dy + dz * dz > near_to[3] * near_to[3]) continue;
                        const uint32_t model = o.obj_id >> 16;
                        const auto list_ = textures.texture_names(s, model);
                        std::printf("  object %s 0x%X node %08X at %.1f,%.1f,%.1f radius %.2f flags %08X colour %08X transparency %d billboard %u:", textures.model_dir(s, model).c_str(), o.obj_id & 0xFFFFu,
                                    o.node, o.world[9], o.world[10], o.world[11], o.radius, o.flags, o.colour, o.transparency, o.billboard_applied);
                        std::vector<uint32_t> shown;
                        if (const Mesh* m = geometry.get(s, o)) for (const MeshTri& t : m->tris) {
                            if (std::find(shown.begin(), shown.end(), t.tex) != shown.end() || shown.size() > 7) continue;
                            shown.push_back(t.tex);
                            const uint32_t i = t.tex & 0xFFFFu;
                            std::printf(" %s", t.tex == kNoTexture ? "-" : i < list_.size() ? list_[i].c_str() : "?");
                        }
                        std::printf("\n");
                    }
                }
                std::fflush(stdout);
                while (next_at < at.size() && at[next_at] <= now + 1e-4) ++next_at;
            }
            have_prev = true;
            cur ^= 1;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "gdl_fx_bench: %s\n", e.what());
        return 1;
    }
    return 0;
}

// Everything the renderer reads from its environment is set by the caller, as in the game.
int main(int argc, char** argv) { return run(argc, argv); }
