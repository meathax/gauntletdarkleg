// SPDX-License-Identifier: BSD-3-Clause
// Option preview capture director (scene_preview_capture.h).
#include "scene_preview_capture.h"
#include "../ui/preview_image.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace gdl::gpu::preview_capture {
namespace {
constexpr uint32_t kPlaying = 0x400F;   // g_gameState "playing a level" (docs/game_state_map.md)
constexpr int kThumbW = 320, kThumbH = 180;

std::vector<std::string> split(const std::string& line, char sep) {
    std::vector<std::string> out; size_t pos = 0;
    for (;;) {
        const size_t end = line.find(sep, pos);
        out.push_back(line.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return out;
}
// A crop as previews::crop() takes it: fractions of the picture (written so that NaN fails; the cut converts them to pixels).
bool crop_ok(double x, double y, double w) { return w > 0 && w <= 1 && x >= -1 && x <= 1 && y >= -1 && y <= 1; }
void progress(const Tasks& t, const std::string& line) {
    if (t.progress_file.empty()) return;
    std::ofstream out(std::filesystem::u8path(t.progress_file), std::ios::binary | std::ios::app);
    out << line << '\n';
}
bool cancelled(const Tasks& t) {
    std::error_code ec;
    return !t.cancel_file.empty() && std::filesystem::exists(std::filesystem::u8path(t.cancel_file), ec);
}
}

std::string format_variables(const Variables& variables) {
    if (variables.empty()) return "-";
    std::string out;
    for (const auto& v : variables) { if (!out.empty()) out += ';'; out += v.first + '=' + v.second; }
    return out;
}
Variables parse_variables(const std::string& text) {
    Variables out;
    if (text.empty() || text == "-") return out;
    for (const auto& item : split(text, ';')) {
        const size_t eq = item.find('=');
        if (eq != std::string::npos && eq > 0) out.emplace_back(item.substr(0, eq), item.substr(eq + 1));
    }
    return out;
}
std::string format_tasks(const Tasks& t) {
    std::ostringstream o;
    o << "GDL_PREVIEW_TASKS 1\n" << "scene\t" << t.scene << "\nplay_fields\t" << t.play_fields << "\ntimeout\t" << t.timeout_seconds
      << "\ncrop\t" << t.crop_x << ' ' << t.crop_y << ' ' << t.crop_w << "\ncancel\t" << t.cancel_file << "\nprogress\t" << t.progress_file << '\n';
    for (const auto& s : t.shots) {
        std::string flags = s.ray_tracing ? "rt" : "";
        if (s.crop_w > 0) {
            char c[96]; std::snprintf(c, sizeof c, "crop=%g:%g:%g", s.crop_x, s.crop_y, s.crop_w);
            flags += (flags.empty() ? "" : ",") + std::string(c);
        }
        o << "shot\t" << s.file << '\t' << format_variables(s.variables) << (flags.empty() ? "" : "\t" + flags) << '\n';
    }
    return o.str();
}
bool parse_tasks(const std::string& text, Tasks& out, std::string* error) {
    out = Tasks{};
    std::istringstream in(text);
    std::string line; bool header = false; int number = 0;
    auto fail = [&](const std::string& why) { if (error) *error = "line " + std::to_string(number) + ": " + why; return false; };
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (!header) { if (line != "GDL_PREVIEW_TASKS 1") return fail("not a preview task file"); header = true; continue; }
        const auto f = split(line, '\t');
        const std::string& key = f[0];
        if (key == "shot") {
            if (f.size() < 3 || f.size() > 4 || f[1].empty()) return fail("shot needs FILE, VARIABLES [FLAGS]");
            Shot shot{f[1], parse_variables(f[2])};
            if (f.size() == 4)
                for (const auto& flag : split(f[3], ',')) {
                    if (flag == "rt") shot.ray_tracing = true;
                    else if (flag.rfind("crop=", 0) == 0) {
                        if (std::sscanf(flag.c_str() + 5, "%lf:%lf:%lf", &shot.crop_x, &shot.crop_y, &shot.crop_w) != 3 || !crop_ok(shot.crop_x, shot.crop_y, shot.crop_w))
                            return fail("bad crop " + flag);
                    } else return fail("unknown flag " + flag);
                }
            out.shots.push_back(std::move(shot));
            continue;
        }
        if (f.size() != 2) return fail("expected KEY<tab>VALUE");
        if (key == "scene") out.scene = f[1];
        else if (key == "play_fields") out.play_fields = static_cast<unsigned>(std::strtoul(f[1].c_str(), nullptr, 10));
        else if (key == "timeout") out.timeout_seconds = std::strtod(f[1].c_str(), nullptr);
        else if (key == "cancel") out.cancel_file = f[1];
        else if (key == "progress") out.progress_file = f[1];
        else if (key == "crop") { if (std::sscanf(f[1].c_str(), "%lf %lf %lf", &out.crop_x, &out.crop_y, &out.crop_w) != 3) return fail("crop needs X Y WIDTH"); if (!crop_ok(out.crop_x, out.crop_y, out.crop_w)) return fail("bad crop " + f[1]); }
        else return fail("unknown key " + key);
    }
    if (!header) return fail("empty file");
    return true;
}

Result run(const Tasks& t, const Hooks& h) {
    const double start = h.now();
    progress(t, "waiting " + t.scene);
    // 1. The level: `play_fields` captures while the game state says "playing a level" (a few short gaps allowed).
    uint64_t seen = 0; unsigned playing = 0;
    for (;;) {
        if (h.stopping()) return Result::stopped;
        if (cancelled(t)) { progress(t, "cancelled"); return Result::cancelled; }
        if (h.now() - start > t.timeout_seconds) { progress(t, "timeout"); return Result::timeout; }
        uint32_t state = 0, vbl = 0; uint64_t captures = 0;
        h.capture_state(state, vbl, captures);
        if (captures != seen) {
            playing = state == kPlaying ? playing + static_cast<unsigned>(captures - seen) : 0;
            seen = captures;
        }
        if (playing >= t.play_fields) break;
        h.sleep(0.05);
    }
    // 2. Freeze: pause the guest, then wait until no capture has arrived for a while.
    h.pause(true);
    {
        uint64_t last = seen; double quiet_since = h.now();
        while (h.now() - quiet_since < h.freeze_quiet) {
            if (h.stopping()) return Result::stopped;
            uint32_t state = 0, vbl = 0; uint64_t captures = 0;
            h.capture_state(state, vbl, captures);
            if (captures != last) { last = captures; quiet_since = h.now(); }
            h.sleep(0.05);
        }
        uint32_t state = 0, vbl = 0; uint64_t captures = 0;
        h.capture_state(state, vbl, captures);
        progress(t, "frozen " + std::to_string(vbl));
    }
    // The card's ray tracing is known once the first renderer exists (long before the level is reached).
    std::string rt_reason;
    const int rt = h.ray_tracing ? h.ray_tracing(&rt_reason) : -1;
    progress(t, "ray_tracing\t" + std::to_string(rt) + "\t" + rt_reason);
    // 3. Shots on the frozen capture.
    for (const Shot& shot : t.shots) {
        if (h.stopping()) return Result::stopped;
        if (cancelled(t)) { progress(t, "cancelled"); return Result::cancelled; }
        if (shot.ray_tracing && rt == 0) { progress(t, "skip\t" + shot.file + "\tray tracing"); continue; }
        const auto target = std::filesystem::u8path(shot.file);
        const auto ppm = target.parent_path() / "preview_tmp.ppm";
        const uint64_t before = h.creations();
        h.apply(shot.variables);
        // A recreated renderer shows its first frames only after the preparation thread has rebuilt what it needs; the
        // stability test below covers that and the temporal accumulation of the lighting.
        // A background build can take longer than this wait on a busy PC (the child runs below normal priority): without
        // `rebuilding` the old renderer's picture would settle and be stored, and the next shot's change would drop the
        // build before it was ever shown (both pictures of the pair equal). So wait for the build to be installed.
        {
            const double wait_began = h.now();
            bool seen = false;
            for (int idle = 0;;) {
                if (h.stopping()) return Result::stopped;
                if (h.rebuilding && h.rebuilding()) { seen = true; idle = 0; if (h.now() - wait_began > h.first_picture_max) break; }
                else if (h.creations() != before || ++idle > (seen ? 20 : 40)) break;
                h.sleep(0.05);
            }
        }
        // The settling time counts from the first 3D picture: a ray-traced renderer can take many seconds to build its
        // acceleration structures and shaders, and the arcade picture (source A) is shown meanwhile.
        const double began = h.now();
        double first = -1;
        previews::Image last, image;
        bool stable = false, have = false;
        while (h.now() - (first < 0 ? began : first) < (first < 0 ? h.first_picture_max : h.settle_max)) {
            h.sleep(h.settle_step);
            if (h.stopping()) return Result::stopped;
            if (cancelled(t)) { progress(t, "cancelled"); return Result::cancelled; }
            const unsigned r = h.last_result();
            previews::Image full;
            if (!(r == 0 || r == 5) || !h.capture(previews::utf8(ppm)) || !previews::read_ppm(ppm, full)) continue;
            if (first < 0) first = h.now();
            image = previews::downscale((shot.crop_w > 0 ? previews::crop(full, shot.crop_x, shot.crop_y, shot.crop_w) : previews::crop(full, t.crop_x, t.crop_y, t.crop_w)), kThumbW, kThumbH);
            if (have && h.now() - first >= h.settle_min && previews::mean_difference(image, last) < h.stable_difference) { stable = true; break; }
            last = image; have = true;
        }
        std::error_code ec; std::filesystem::remove(ppm, ec);
        if (!have) { progress(t, "fail\t" + shot.file + "\tno 3D picture"); continue; }
        if (!previews::write_png(target, stable ? image : last)) { progress(t, "fail\t" + shot.file + "\tcannot write"); continue; }
        progress(t, std::string(stable ? "ok\t" : "ok_unsettled\t") + shot.file);
    }
    progress(t, "done");
    return Result::done;
}

}
