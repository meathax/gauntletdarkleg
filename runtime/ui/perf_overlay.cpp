// The F8 diagnostic overlay: the numbers of a window of half a second, and the drawing (perf_overlay.h, docs/perf_overlay.md).
#include "perf_sampler.h"
#include "perf_overlay.h"
#include "imgui.h"
#include <cfloat>
#include <cmath>

namespace gdl::perf_overlay {
namespace {

// What each key of perf_hub.h is called on screen. A key that is missing here is shown as it is.
constexpr Label kParts[] = {
    {"frame_begin", "Frame setup"}, {"setup_sky", "Sky background"}, {"rt_begin", "Level and characters"},
    {"rt_lighting", "Ray-traced lighting"}, {"rt_lighting/bvh", "Scene structure"}, {"rt_lighting/cache", "Light grid, cache"},
    {"rt_lighting/trace", "Tracing rays"}, {"rt_lighting/denoise", "Denoiser"}, {"rt_lighting/composite", "Combine"},
    {"rt_volume", "Volumetric fog"}, {"decals", "Decals, surface effects"}, {"sky_aerial", "Atmosphere"},
    {"pre_water", "Before water"}, {"water_copy", "Water: copy"}, {"mirror_replay", "Water: mirrored scene"},
    {"water_mirror", "Water: mirror"}, {"water_surface", "Water: surface"}, {"water_rt", "Water: ray tracing"}, {"water_resolve", "Water: resolve"},
    {"pre_gore", "Before gore"}, {"gore_base", "Gore"}, {"gore_fx", "Gore fluids"}, {"gore_solid", "Gore: flesh, blood"},
    {"objects", "See-through objects"}, {"polys", "Weapon trails"}, {"particles", "Particles"},
    {"smoke_begin", "Smoke: setup"}, {"smoke_draw", "Smoke"}, {"smoke_end", "Smoke: resolve"},
    {"fx_particles", "GPU particles"}, {"pickup_fx", "Pickup effects"}, {"gpu_fx", "Special effects"}, {"realm_hub", "Realm hub effects"},
    {"contact_ss", "Contact shadows, fog"}, {"bloom", "Bloom, exposure"}, {"grade", "Colour grading, skin"},
    {"hud_2d", "HUD and 2D art"}, {"deliver", "Resolve and output"}, {"submit", "Submit to driver"},
    {"present_source", "Picture hand-over"}, {"upscaler", "Upscaler"}, {"post", "CRT, final picture"},
    {"ui", "Overlays and menus"}, {"present_call", "Display wait"}, {"wait_gpu", "Waiting for the GPU"},
};
bool is_wait(const std::string& key) { return key == "wait_gpu" || key == "present_call"; }
bool is_part(const std::string& key) { return key.find('/') != std::string::npos; }

constexpr ImU32 kText = IM_COL32(236, 236, 232, 255), kDim = IM_COL32(168, 168, 164, 255), kTrack = IM_COL32(255, 255, 255, 22);
constexpr ImU32 kGpu = IM_COL32(236, 131, 43, 255), kGpuPart = IM_COL32(236, 131, 43, 150), kCpu = IM_COL32(74, 148, 232, 255), kWait = IM_COL32(140, 140, 140, 255);
constexpr ImU32 kBad = IM_COL32(255, 92, 82, 255), kPeak = IM_COL32(255, 255, 255, 220), kHead = IM_COL32(255, 214, 120, 255), kSteady = IM_COL32(140, 190, 150, 255);

struct Pen {
    ImDrawList* list;
    ImFont* font;
    float size, line;
    float width(const std::string& s) const { return font->CalcTextSizeA(size, FLT_MAX, 0, s.c_str()).x; }
    void text(float x, float y, ImU32 colour, const std::string& s) const { list->AddText(font, size, {std::floor(x), std::floor(y)}, colour, s.c_str()); }
    void right(float x, float y, ImU32 colour, const std::string& s) const { text(x - width(s), y, colour, s); }
    // Cut to a width, so a long name never runs into the numbers.
    std::string fit(std::string s, float room) const {
        if (width(s) <= room) return s;
        while (!s.empty() && width(s + "..") > room) s.pop_back();
        return s + "..";
    }
    void bar(float x, float y, float w, float h, double share, ImU32 colour, double peak = -1) const {
        if (w <= 0) return;
        list->AddRectFilled({x, y}, {x + w, y + h}, kTrack);
        const float f = static_cast<float>(std::clamp(share, 0.0, 1.0));
        if (f > 0) list->AddRectFilled({x, y}, {x + std::max(1.0f, w * f), y + h}, colour);
        if (peak > 0) { const float p = x + w * static_cast<float>(std::min(peak, 1.0)); list->AddRectFilled({p - 1, y - 1}, {p + 1, y + h + 1}, kPeak); }
    }
};
std::string fmt(const char* format, double v) { char b[64]; std::snprintf(b, sizeof b, format, v); return b; }
std::string count_text(uint32_t v) {
    if (v >= 1000000) return fmt("%.2fM", v / 1e6);
    if (v >= 10000) return fmt("%.1fk", v / 1e3);
    return std::to_string(v);
}
double nice_scale(double v) {
    for (const double s : {1.0, 2.0, 4.0, 8.0, 16.0, 32.0, 64.0, 128.0}) if (v <= s) return s;
    return v;
}

}  // namespace

struct Overlay::Impl {
    static constexpr int kQuiet = 6;        // a pass that has cost nothing for this many windows (3 s) is not listed
    struct Line { std::string key; double gpu = 0, cpu = 0, gpu_peak = 0, cpu_peak = 0, order = -1; int quiet = kQuiet + 1; };   // ms per presented frame
    Sampler sampler;
    perf::Window window;
    std::vector<Line> lines;
    System system;
    ImFont* font = nullptr;         // even-width figures, which the menu's book face does not have
    double taken = 0, gpu_total = 0, gpu_share = 0, scale = 1;      // scale: ms of a full bar

    void refresh() {
        const double now = perf::now_seconds();
        if (now - taken < 0.5) return;
        taken = now;
        window = perf::hub().take();
        system = sampler.get();
        const double frames = std::max<uint32_t>(window.presents, 1);
        for (Line& l : lines) { l.gpu = l.cpu = 0; l.gpu_peak *= 0.8; l.cpu_peak *= 0.8; ++l.quiet; }
        double sum = 0;
        for (const perf::Row& r : window.rows) {
            auto it = std::find_if(lines.begin(), lines.end(), [&](const Line& l) { return l.key == r.key; });
            if (it == lines.end()) { lines.emplace_back().key = r.key; it = lines.end() - 1; }
            it->gpu = r.gpu_sum / frames; it->cpu = r.cpu_sum / frames;
            it->gpu_peak = std::max(it->gpu_peak, r.gpu_peak); it->cpu_peak = std::max(it->cpu_peak, r.cpu_peak);
            if (it->gpu >= 0.005 || it->cpu >= 0.005 || r.gpu_peak >= 0.05 || r.cpu_peak >= 0.05) it->quiet = 0;
            if (!is_part(it->key)) sum += r.gpu_sum;
        }
        gpu_total = sum / frames;
        gpu_share = window.seconds > 0 ? 100.0 * sum / (window.seconds * 1000.0) : 0;
        if (static const bool log = std::getenv("GDL_PERF_OVERLAY_LOG") != nullptr; log)
            std::fprintf(stderr, "PERF OVERLAY window: %.3f s, %u frames, timed GPU %.2f ms per frame = %.1f%%, card %.1f%% own %.1f%% others %.1f%% (%s), %.2f cores\n", window.seconds, window.presents,
                         gpu_total, gpu_share, system.gpu_all, system.gpu_own, system.gpu_others, system.gpu_other_name.c_str(), system.process_cores);
        // Most expensive first, by a slow mean so that rows do not jump; parts stay under their row, waits go last.
        for (Line& l : lines) {
            const double cost = is_wait(l.key) ? 0 : l.gpu + 0.5 * l.cpu;
            l.order = l.order < 0 ? cost : l.order + 0.3 * (cost - l.order);
        }
        std::map<std::string, double> rank;
        for (const Line& l : lines) if (!is_part(l.key)) rank[l.key] = l.order;
        const auto parent = [](const Line& l) { return l.key.substr(0, l.key.find('/')); };
        std::stable_sort(lines.begin(), lines.end(), [&](const Line& a, const Line& b) {
            const std::string pa = parent(a), pb = parent(b);
            if (pa != pb) { const double ra = rank[pa], rb = rank[pb]; return ra != rb ? ra > rb : pa < pb; }
            const bool ca = is_part(a.key), cb = is_part(b.key);
            return ca != cb ? !ca : ca && a.order > b.order;
        });
        double largest = 0;
        for (const Line& l : lines) if (!is_wait(l.key)) largest = std::max({largest, l.gpu, l.cpu});
        const double wanted = nice_scale(largest * 1.05);
        if (wanted > scale || largest < scale * 0.4) scale = wanted;
    }

    double gpu_load() const { return system.gpu_valid ? std::max(system.gpu_all, gpu_share) : gpu_share; }
    bool gpu_shared() const { return system.gpu_others >= 10; }

    // What holds the frame rate back right now, in words.
    std::string verdict(const Session& s, bool& bad) const {
        bad = true;
        if (gpu_load() >= 85 && gpu_shared()) return "GPU is shared with " + system.gpu_other_name + fmt(" (%.0f%%)", system.gpu_others);
        if (gpu_load() >= 92) {
            const Line* top = nullptr;
            for (const Line& l : lines) if (!is_part(l.key) && (!top || l.gpu > top->gpu)) top = &l;
            return top && top->gpu > 0 ? "GPU is the limit. Largest: " + std::string(label(kParts, top->key.c_str())) : std::string("GPU is the limit");
        }
        const ThreadLoad* busy = nullptr;
        for (const ThreadLoad& t : system.threads) if (!busy || t.busiest > busy->busiest) busy = &t;
        if (busy && busy->busiest >= 90) return "CPU is the limit: " + busy->name;
        if (s.game_speed > 0 && s.game_speed < 96) return fmt("Game runs slow (%.0f%%)", s.game_speed) + (busy ? "; busiest: " + busy->name : std::string());
        bad = false;
        if (s.vsync) return "No limit reached: held by vsync";
        if (s.frame_cap) return "No limit reached: held by the " + std::to_string(s.frame_cap) + " FPS cap";
        return "No limit reached";
    }

    static void panel(const Pen& p, float x, float y, float w, float h) { p.list->AddRectFilled({x, y}, {x + w, y + h}, IM_COL32(10, 11, 14, 212), 5.0f); }

    void draw_parts(const Pen& p, float x, float y, float w, float bottom, const Session& s) const {
        const float pad = p.size * 0.6f, row = p.line * 1.06f, head = p.line * 2.35f;
        std::vector<const Line*> list;
        for (const Line& l : lines) if (l.quiet <= kQuiet) list.push_back(&l);
        const size_t shown = std::min(list.size(), static_cast<size_t>(std::max(0.0f, (bottom - y - pad * 2 - head) / row)));
        panel(p, x, y, w, pad * 2 + head + row * static_cast<float>(std::max<size_t>(shown, 1)));
        const float left = x + pad, cpu_x = x + w - pad, number = p.width("000.00"), gap = p.size * 0.5f;
        const float gpu_x = cpu_x - number - gap, bar_r = gpu_x - number - gap, bar_l = left + p.size * 13.2f;
        float at = y + pad;
        p.text(left, at, kHead, "What is being rendered");
        p.right(gpu_x, at, kGpu, "GPU ms"); p.right(cpu_x, at, kCpu, "CPU ms");
        at += p.line;
        p.text(left, at, kDim, "Per frame, full bar " + fmt("%.0f ms", scale) + ", tick: worst");
        p.right(gpu_x, at, kText, fmt("%.2f", gpu_total));
        at += p.line * 1.35f;
        if (!shown) p.text(left, at, kDim, s.scene_renderer ? "Measuring..." : "No timed passes in this view");
        for (size_t i = 0; i < shown; ++i, at += row) {
            const Line& l = *list[i];
            const bool part = is_part(l.key), wait = is_wait(l.key);
            const float indent = part ? p.size : 0;
            std::string name = label(kParts, l.key.c_str());
            if (l.key == "upscaler" && s.upscaler != "off") name += " (" + s.upscaler + ")";
            p.text(left + indent, at, part || wait ? kDim : kText, p.fit(name, bar_l - left - indent - gap));
            const float h = std::floor(p.line * 0.30f), top = std::floor(at + p.line * 0.16f);
            const bool has_gpu = l.gpu_peak > 0.0005 && !wait, has_cpu = l.cpu_peak > 0.0005;
            if (has_gpu) {
                p.bar(bar_l, top, bar_r - bar_l, h, l.gpu / scale, part ? kGpuPart : kGpu, l.gpu_peak / scale);
                p.right(gpu_x, at, part ? kDim : gpu_total > 0 && l.gpu > 0.3 * gpu_total ? kHead : kText, fmt("%.2f", l.gpu));
            }
            if (has_cpu) {
                p.bar(bar_l, top + h + 2, bar_r - bar_l, h, l.cpu / scale, wait ? kWait : kCpu, l.cpu_peak / scale);
                p.right(cpu_x, at, part || wait ? kDim : kText, fmt("%.2f", l.cpu));
            }
        }
    }

    void draw_system(const Pen& p, float x, float y, float w, float bottom, const Session& s) const {
        const float pad = p.size * 0.6f, left = x + pad, right = x + w - pad, inner = right - left, gap = p.size * 0.5f, row = p.line * 1.06f;
        std::vector<ThreadLoad> threads = system.threads;
        drop_if(threads, [](const ThreadLoad& t) { return t.total < 0.2; });
        std::sort(threads.begin(), threads.end(), [](const ThreadLoad& a, const ThreadLoad& b) { return a.busiest != b.busiest ? a.busiest > b.busiest : a.name < b.name; });
        const float graph = p.line * 3.2f, graph_at = p.line * 4.3f, load_at = graph_at + graph + p.line * 0.6f;
        const float threads_at = load_at + p.line * 1.1f + row * (2.0f + (system.gpu_valid ? 1.0f : 0.0f) + (s.vram_budget ? 1.0f : 0.0f)) + p.line * 0.5f;
        const float rows_at = threads_at + p.line * 1.1f, picture = p.line * 4.5f;
        const size_t room = static_cast<size_t>(std::max(0.0f, (bottom - y - pad * 2 - rows_at - picture) / row));
        if (threads.size() > room) threads.resize(room);
        const float picture_at = rows_at + row * static_cast<float>(std::max<size_t>(threads.size(), 1)) + p.line * 0.5f;
        panel(p, x, y, w, pad * 2 + picture_at + picture - p.line * 0.5f);
        y += pad;
        // ---- frame rate
        float at = y;
        const double fps = window.seconds > 0 ? window.presents / window.seconds : 0;
        p.text(left, at, kHead, fmt("%.0f FPS", fps));
        p.right(right, at, kText, (fps > 0 ? fmt("%.2f ms", 1000.0 / fps) : std::string("-")) + fmt(", worst %.1f ms", window.longest_ms));
        at += p.line;
        bool bad = false;
        const std::string why = verdict(s, bad);
        p.text(left, at, bad ? kBad : kText, p.fit(why, inner));
        at += p.line;
        const bool generated = !s.frame_generation.empty() && s.frame_generation != "off" && s.frame_generation != "none";
        p.text(left, at, kDim, p.fit(fmt("Game speed %.0f%%", s.game_speed) + (generated ? ". FPS is before frame generation" : ""), inner));
        at += p.line;
        if (window.hitch.at > 0) {
            const perf::Hitch& hitch = window.hitch;
            const double ago = std::floor(perf::now_seconds() - hitch.at);
            std::string line = std::to_string(window.hitches) + (window.hitches == 1 ? " hitch, " : " hitches, last ") + fmt("%.0f s ago: ", ago) + fmt("%.0f ms, ", hitch.ms);
            line += hitch.key ? std::string(hitch.gpu ? "GPU: " : "CPU: ") + label(kParts, hitch.key) + fmt(" %.0f ms", hitch.part_ms) : std::string("outside rendering");
            p.text(left, at, ago < 5 ? kBad : kDim, p.fit(line, inner));
        } else p.text(left, at, kDim, "No hitches since this was opened");
        // ---- frame times, newest at the right
        {
            at = y + graph_at;
            float ms[perf::Hub::kHistory], sorted[perf::Hub::kHistory];
            const size_t n = perf::hub().history(ms);
            std::copy_n(ms, n, sorted);
            if (n) std::nth_element(sorted, sorted + n / 2, sorted + n);
            const float median = n ? sorted[n / 2] : 16.7f, top = std::max(median * 3.0f, 1.0f), step = inner / static_cast<float>(perf::Hub::kHistory);
            p.list->AddRectFilled({left, at}, {right, at + graph}, kTrack);
            for (size_t i = 0; i < n; ++i) {
                const float bx = right - step * static_cast<float>(n - i), bh = std::min(ms[i] / top, 1.0f) * graph;
                p.list->AddRectFilled({bx, at + graph - bh}, {bx + std::max(step - 0.5f, 1.0f), at + graph}, ms[i] > median * 1.8f ? kBad : kSteady);
            }
            p.text(left + 4, at + 1, kDim, "Time of the last 240 frames, top " + fmt("%.0f ms", top));
        }
        const float number = p.width("000%") + gap, note_w = p.width("all 000%") + gap, bar_l = left + p.size * 13.2f, bar_w = right - number - note_w - bar_l;
        const auto line = [&](const std::string& name, double percent, ImU32 colour, const std::string& note) {
            const bool full = percent >= 90;
            p.text(left, at, kText, p.fit(name, bar_l - left - gap));
            p.bar(bar_l, std::floor(at + p.line * 0.24f), bar_w, std::floor(p.line * 0.52f), percent / 100.0, full ? kBad : colour);
            if (!note.empty()) p.right(right - number, at, kDim, note);
            p.right(right, at, full ? kBad : kText, fmt("%.0f%%", percent));
            at += row;
        };
        // ---- the whole GPU and processor
        at = y + load_at;
        p.text(left, at, kHead, "Load"); at += p.line * 1.1f;
        line("GPU", gpu_load(), kGpu, system.gpu_mhz ? std::to_string(system.gpu_mhz) + " MHz" : std::string());
        if (system.gpu_valid) {
            if (gpu_shared()) line("  " + system.gpu_other_name, system.gpu_others, kBad, "");
            else line("  not in the list", std::max(0.0, system.gpu_own - gpu_share), kGpuPart, "");
        }
        line("CPU, all cores", 100.0 * system.process_cores / system.cores, kCpu, fmt("%.1f cores", system.process_cores));
        if (s.vram_budget) line("Video memory", 100.0 * static_cast<double>(s.vram_used) / static_cast<double>(s.vram_budget), kWait, fmt("%.1f GB", static_cast<double>(s.vram_used) / 1073741824.0));
        // ---- threads
        at = y + threads_at;
        p.text(left, at, kHead, "CPU threads"); p.right(right, at, kDim, "100% = one full core");
        at = y + rows_at;
        for (const ThreadLoad& t : threads)
            line(t.count > 1 ? t.name + " x" + std::to_string(t.count) : t.name, t.busiest, kCpu, t.count > 1 ? fmt("all %.0f%%", t.total) : std::string());
        if (threads.empty()) p.text(left, at, kDim, "Measuring...");
        // ---- what is in the picture
        at = y + picture_at;
        const perf::Counters& c = perf::g_counters;
        const auto get = [](const std::atomic<uint32_t>& v) { return v.load(std::memory_order_relaxed); };
        p.text(left, at, kHead, "In the picture"); p.right(right, at, kDim, fmt("memory %.1f GB", static_cast<double>(system.memory) / 1073741824.0));
        at += p.line;
        if (!s.scene_renderer) { p.text(left, at, kDim, "Arcade renderer: see GPU load"); return; }
        p.text(left, at, kText, p.fit(count_text(get(c.objects)) + " objects, " + count_text(get(c.draws)) + " draws, " + count_text(get(c.triangles)) + " triangles", inner)); at += p.line;
        p.text(left, at, kText, p.fit(count_text(get(c.particles)) + " particles, " + count_text(get(c.rt_instances)) + " ray-traced objects, " + count_text(get(c.lights)) + " lights", inner)); at += p.line;
        p.text(left, at, kDim, p.fit("Rendered at " + std::to_string(get(c.width)) + "x" + std::to_string(get(c.height)) + ", shown at " + std::to_string(get(c.out_width)) + "x" + std::to_string(get(c.out_height)), inner));
    }
};

Overlay::Overlay() : impl_(std::make_unique<Impl>()) {
    if (const char* v = std::getenv("GDL_PERF_OVERLAY"); v && *v && std::strcmp(v, "0") != 0) toggle();
}
Overlay::~Overlay() {
    if (on_) perf::hub().enable(false);
}
void Overlay::toggle() {
    on_ = !on_;
    impl_->lines.clear(); impl_->window = {}; impl_->system = {};
    impl_->gpu_total = impl_->gpu_share = 0; impl_->scale = 1; impl_->taken = perf::now_seconds();
    perf::hub().enable(on_);
    if (on_) impl_->sampler.start(); else impl_->sampler.halt();
}
void Overlay::draw(const Session& session) {
    if (!on_) return;
    impl_->refresh();
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const float W = view->WorkSize.x, H = view->WorkSize.y;
    if (W < 320 || H < 240) return;
    Pen p;
    p.list = ImGui::GetForegroundDrawList();
    if (!impl_->font) impl_->font = ImGui::GetIO().Fonts->AddFontDefaultVector();
    p.font = impl_->font ? impl_->font : ImGui::GetFont();
    p.size = std::floor(std::clamp(std::min(H / 1080.0f, W / 1920.0f) * 16.0f, 9.0f, 36.0f));
    p.line = std::floor(p.size * 1.22f);
    const float margin = p.size * 0.7f, w = std::min(p.size * 32.0f, (W - margin * 3) * 0.5f), bottom = view->WorkPos.y + H - margin;
    impl_->draw_parts(p, view->WorkPos.x + margin, view->WorkPos.y + margin, w, bottom, session);
    impl_->draw_system(p, view->WorkPos.x + W - margin - w, view->WorkPos.y + margin, w, bottom, session);
}

}  // namespace gdl::perf_overlay
