// gdl_select3d_tool: off-screen check of the select-screen heroes.
//   gdl_select3d_tool --disk IMG dump CLASS [COLOUR [LEVEL]]          the tree, objects and sequences of a hero
//   gdl_select3d_tool --disk IMG render OUT_PREFIX [--size WxH] [--frames N] [--fps F] [--ss S] [--chosen P@T]
//                     [--class P=C ...] [--level L] [--shading off|enhanced|ultra] [--time T0] [--switch P@T=C]
//        writes OUT_PREFIX_NNN.png: the hero layer of the 4:3 picture (RGBA, straight alpha) at WxH, N frames at F fps
//        --skin DIR: a secret code character's model (e.g. sum, nin) replaces the base class model
//        (the same timeline the game uses: front-facing heroes, cursor swaps, the chosen flourish), and prints the GPU time.
//   gdl_select3d_tool --disk IMG fit CLASS[,CLASS...] [--perform DIR] [--time SECONDS]
//        the room a hero takes while idle (game pixels from the column's centre and the feet, at scale 1) for turns of
//        the body from -60 to 60 degrees: the numbers behind the framing table of select_stage.cpp
#include "hero_rig.h"
#include "hero_perform.h"
#include "select_stage.h"
#include "select3d_scene.h"
#include "scene_fsys_adapter.h"
#include "scene_offscreen.h"
#include "scene_renderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

using namespace gdl;
using namespace gdl::select3d;

namespace {
struct Cfg {
    std::string disk = "roms/gauntdl.img", cmd, out;
    int cls = 0, colour = 0, level = 0;
    uint32_t w = 960, h = 720;
    int frames = 1;
    double fps = 30, t0 = 0;
    float ss = 2.0f;
    int classes[4] = {-1, -1, -1, -1};
    int chosen_player = -1; double chosen_at = 0;
    struct Switch { int p; double t; int c; };
    std::vector<Switch> switches;
    int shading = 2;
    std::string skin;                // a secret code character's model directory ("sum") for classes 0..7
    std::string perform;             // folder of the new performances; empty: the arcade's animation
};

// One hero in the third column, where there is room on both sides; his silhouette from the depth buffer.
int fit(const Cfg& c, const std::string& list, scene::FileSource& files, HeroStore& store) {
    const Rect band{0.0f, kBandTop, 512.0f, kBandBottom};
    const uint32_t w = 512, h = uint32_t(band.h());
    scene::TextureSource textures(&files);
    scene_render::RenderOptions ro;
    ro.width = w; ro.height = h; ro.aspect = float(w) / float(h);
    ro.msaa = 1; ro.mips = true; ro.hud = false; ro.particles = false; ro.fog = false; ro.character_shading = c.shading;
    ro.rt_level = 0; ro.rt_gi_level = 0; ro.path_tracing = 0; ro.sync = true; ro.gamma = true;
    if (const char* cache = std::getenv("GDL_SHADER_CACHE")) if (*cache) ro.shader_cache_dir = cache;
    scene_render::SceneRenderer renderer(ro, &textures);
    scene_render::Offscreen off(renderer.device(), renderer.queue(), w, h);
    scene::HeroPerformer performer;
    if (!c.perform.empty()) performer.open(c.perform);
    const double seconds = c.t0 > 0 ? c.t0 : 9.0;
    for (size_t at = 0; at < list.size();) {
        const size_t end = std::min(list.find(',', at), list.size());
        const int cls = std::atoi(list.substr(at, end - at).c_str());
        at = end + 1;
        double clock = 0;
        for (int turn = -30; turn <= 30; turn += 15) {
            std::vector<float> left, right, top;
            for (double t = 0; t < seconds; t += 0.45) {
                Request::Column cols[4];
                cols[2].cls = cls; cols[2].colour = 2;
                cols[2].pose.cls = cls; cols[2].pose.raw = true; cols[2].pose.yaw = float(turn) * 0.0174532925f;
                cols[2].pose.anim_time = t; cols[2].pose.clock = clock += 0.45;
                scene::SceneFrame f;
                int shown[4];
                build_stage_frame(store, files, cols, renderer.game_width(), !std::getenv("GDL_HD_HEROES") || std::strcmp(std::getenv("GDL_HD_HEROES"), "0"), f, shown, c.perform.empty() ? nullptr : &performer);
                scene_render::FrameInfo info;
                renderer.render(store.guest(), f, nullptr, nullptr, off.targets(false), &info);
                std::vector<uint8_t> colour, layer; std::vector<float> motion, depth;
                off.read(colour, motion, depth, layer, 1 | 8);
                int x0 = int(w), x1 = -1, y0 = int(h);
                for (int y = 0; y < int(h); ++y) for (int x = 0; x < int(w); ++x)
                    if (depth[size_t(y) * w + size_t(x)] > 0) { x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); }
                if (x1 < 0) continue;
                left.push_back(pane_centre(2) - float(x0)); right.push_back(float(x1) - pane_centre(2));
                top.push_back(make_stage(5.6f).feet_row - (band.y0 + float(y0)));
            }
            const auto most = [](std::vector<float>& v) { std::sort(v.begin(), v.end()); return v.empty() ? 0.0f : v[(v.size() - 1) * 95 / 100]; };
            std::printf("fit %d %d %.0f %.0f %.0f\n", cls, turn, most(left), most(right), most(top));
        }
        std::fflush(stdout);
    }
    return 0;
}

} // namespace

static int tool_main(int argc, char** argv) {
    Cfg c;
    std::vector<std::string> pos;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--disk") c.disk = next();
        else if (a == "--size") { const std::string s = next(); std::sscanf(s.c_str(), "%ux%u", &c.w, &c.h); }
        else if (a == "--frames") c.frames = std::atoi(next().c_str());
        else if (a == "--fps") c.fps = std::atof(next().c_str());
        else if (a == "--time") c.t0 = std::atof(next().c_str());
        else if (a == "--ss") c.ss = float(std::atof(next().c_str()));
        else if (a == "--level") c.level = std::atoi(next().c_str());
        else if (a == "--class") { int p = 0, k = 0; std::sscanf(next().c_str(), "%d=%d", &p, &k); if (p >= 1 && p <= 4) c.classes[p - 1] = k; }
        else if (a == "--chosen") { int p = 0; double t = 0; std::sscanf(next().c_str(), "%d@%lf", &p, &t); c.chosen_player = p - 1; c.chosen_at = t; }
        else if (a == "--switch") { Cfg::Switch s{}; std::sscanf(next().c_str(), "%d@%lf=%d", &s.p, &s.t, &s.c); s.p -= 1; c.switches.push_back(s); }
        else if (a == "--skin") c.skin = next();
        else if (a == "--perform") c.perform = next();
        else if (a == "--shading") { const std::string s = next(); c.shading = s == "off" ? 0 : s == "enhanced" ? 1 : 2; }
        else pos.push_back(a);
    }
    if (pos.empty()) { std::fprintf(stderr, "usage: see the header of select3d_tool.cpp\n"); return 2; }
    c.cmd = pos[0];
    FsysDisk disk(c.disk);
    scene::FsysFileSource files(disk);
    HeroStore store;
    if (c.cmd == "dump") {
        if (pos.size() > 1) c.cls = std::atoi(pos[1].c_str());
        if (pos.size() > 2) c.colour = std::atoi(pos[2].c_str());
        if (pos.size() > 3) c.level = std::atoi(pos[3].c_str());
        HeroRig* rig = store.hero(files, c.cls, c.colour, c.level);
        if (!rig) { std::fprintf(stderr, "hero failed: %s\n", store.error().c_str()); return 1; }
        const HeroFiles hf = hero_files(c.cls, c.colour, c.level);
        std::printf("model %s anim %s prefix %s weapon %s: model %d, %zu nodes, %zu sequences, idle %d victory %d, height %.2f, heap %zu\n",
                    hf.model_dir.c_str(), hf.anim_path.c_str(), hf.prefix.c_str(), hf.weapon.c_str(), rig->model, rig->nodes.size(), rig->seqs.size(),
                    rig->idle_seq, rig->victory_seq, rig->height, store.heap_used());
        const scene::GuestRam s = store.guest();
        for (size_t i = 0; i < rig->nodes.size(); ++i) {
            const auto& n = rig->nodes[i];
            std::printf("  %2zu %-20s parent %2d kind %d id %08x flags %08x track %08x swap %08x\n", i, n.name.c_str(), n.parent, n.kind,
                        s.u32(n.mbnode + 0x10), s.u32(n.mbnode + 4), n.track, n.swap);
        }
        scene::Mat34 I{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        store.pose(*rig, rig->idle_seq, 0, I);
        std::vector<scene::SceneObject> objs;
        store.collect(*rig, I, I, objs);
        for (const auto& o : objs)
            std::printf("  obj %08x depth %u path %u type %d r %.2f at %.2f %.2f %.2f flags %08x\n", o.obj_id, o.depth, o.path, o.mesh_type, o.radius, o.world[9], o.world[10], o.world[11], o.flags);
        return 0;
    }
    if (c.cmd == "fit" && pos.size() > 1) return fit(c, pos[1], files, store);
    if (c.cmd != "render" || pos.size() < 2) { std::fprintf(stderr, "unknown command\n"); return 2; }
    c.out = pos[1];
    bool any = false;
    for (int k : c.classes) any = any || k >= 0;
    if (!any) c.classes[0] = 0;

    // The band of the picture the heroes can appear in (portrait rows), rendered at ss times the output.
    const Rect band{0.0f, kBandTop, 512.0f, kBandBottom};
    const uint32_t bw = c.w, bh = uint32_t(std::lround(c.h * band.h() / 384.0f));
    const uint32_t iw = uint32_t(std::lround(bw * c.ss)), ih = uint32_t(std::lround(bh * c.ss));
    scene::TextureSource textures(&files);
    scene_render::RenderOptions ro;
    ro.width = iw; ro.height = ih; ro.aspect = float(iw) / float(ih);
    ro.msaa = 1; ro.aniso = 16; ro.mips = true; ro.hud = false; ro.particles = false; ro.fog = false;
    ro.character_shading = c.shading; ro.material_model = 1; ro.pbr_texture_detail = 1; ro.environment_lighting = 1; ro.geometry_detail = 1;
    ro.rt_level = 0; ro.rt_gi_level = 0; ro.path_tracing = 0; ro.sync = true; ro.gamma = true;
    if (const char* cache = std::getenv("GDL_SHADER_CACHE")) if (*cache) ro.shader_cache_dir = cache;
    scene_render::SceneRenderer renderer(ro, &textures);
    renderer.set_hero_stage({}, 16);
    scene_render::Offscreen off(renderer.device(), renderer.queue(), iw, ih);
    const float game_w = renderer.game_width();
    const char* models = std::getenv("GDL_HD_HEROES");
    const bool new_models = !models || std::string(models) != "0";
    std::printf("internal %ux%u (game width %.1f) for a band of %ux%u\n", iw, ih, game_w, bw, bh);

    ColumnAnim anims[4];
    scene::HeroPerformer performer;
    if (!c.perform.empty()) performer.open(c.perform);
    double gpu_total = 0; int gpu_n = 0; std::vector<double> gpu_all;
    for (int fr = 0; fr < c.frames; ++fr) {
        const double now = c.t0 + fr / c.fps;
        Request::Column cols[4];
        for (int p = 0; p < 4; ++p) {
            int cls = c.classes[p];
            for (const auto& sw : c.switches) if (sw.p == p && now >= sw.t) cls = sw.c;
            const bool chosen = c.chosen_player == p && now >= c.chosen_at;
            cols[p].colour = p; cols[p].level = c.level; cols[p].cls = cls; cols[p].skin = c.skin;
            cols[p].pose = column_update(anims[p], cls, chosen, now);
        }
        scene::SceneFrame f;
        int shown[4];
        build_stage_frame(store, files, cols, game_w, new_models, f, shown, c.perform.empty() ? nullptr : &performer);
        for (int p = 0; p < 4; ++p) if (cols[p].cls >= 0 && shown[p] < 0) { std::fprintf(stderr, "hero %d failed: %s\n", cols[p].cls, store.error().c_str()); return 1; }
        scene_render::FrameInfo info;
        renderer.render(store.guest(), f, nullptr, nullptr, off.targets(false), &info);
        if (fr >= 3 || c.frames <= 3) { gpu_total += renderer.stats().gpu_ms; ++gpu_n; gpu_all.push_back(renderer.stats().gpu_ms); }   // the first frames upload
        std::vector<uint8_t> colour, layer; std::vector<float> motion, depth;
        off.read(colour, motion, depth, layer, 1 | 8);
        // downsample: straight alpha from depth coverage, premultiplied colour averaged (the background is black)
        std::vector<uint8_t> out(size_t(c.w) * c.h * 4, 0);
        const uint32_t y_off = uint32_t(std::lround(c.h * band.y0 / 384.0f));
        for (uint32_t y = 0; y < bh && y + y_off < c.h; ++y)
            for (uint32_t x = 0; x < bw; ++x) {
                float sum[3] = {0, 0, 0}, cov = 0; int n2 = 0;
                const uint32_t x0 = uint32_t(x * c.ss), x1 = std::max(x0 + 1, uint32_t((x + 1) * c.ss));
                const uint32_t y0 = uint32_t(y * c.ss), y1 = std::max(y0 + 1, uint32_t((y + 1) * c.ss));
                for (uint32_t yy = y0; yy < y1 && yy < ih; ++yy)
                    for (uint32_t xx = x0; xx < x1 && xx < iw; ++xx) {
                        const size_t i = size_t(yy) * iw + xx;
                        for (int k = 0; k < 3; ++k) sum[k] += colour[i * 4 + k];
                        cov += depth[i] > 0.0f ? 1.0f : 0.0f; ++n2;
                    }
                if (!n2) continue;
                const float a = cov / n2;
                uint8_t* o = &out[(size_t(y + y_off) * c.w + x) * 4];
                float mx = 0;
                for (int k = 0; k < 3; ++k) mx = std::max(mx, sum[k] / n2 / 255.0f);
                const float aa = std::max(a, std::min(1.0f, mx));
                for (int k = 0; k < 3; ++k) o[k] = uint8_t(std::clamp(aa > 0 ? sum[k] / n2 / aa : 0.0f, 0.0f, 255.0f));
                o[3] = uint8_t(std::lround(aa * 255));
            }
        char name[512];
        std::snprintf(name, sizeof name, "%s_%03d.png", c.out.c_str(), fr);
        scene_render::write_png(name, out, c.w, c.h, true);
    }
    std::sort(gpu_all.begin(), gpu_all.end());
    std::printf("frames %d, GPU ms per frame: mean %.3f median %.3f min %.3f max %.3f; draws %u triangles %u textures %u\n", gpu_n, gpu_n ? gpu_total / gpu_n : 0.0, gpu_all.empty() ? 0.0 : gpu_all[gpu_all.size() / 2], gpu_all.empty() ? 0.0 : gpu_all.front(), gpu_all.empty() ? 0.0 : gpu_all.back(),
                renderer.stats().draws, renderer.stats().triangles, renderer.stats().textures);
    return 0;
}

// A missing or damaged disk image (FsysError) or a renderer start failure reports and exits instead of aborting.
int main(int argc, char** argv) {
    try {
        return tool_main(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "gdl_select3d_tool: %s\n", e.what());
        return 1;
    }
}
