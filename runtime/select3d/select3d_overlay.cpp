// See select3d_overlay.h.
#include "select3d/select3d_overlay.h"
#include "select3d/select3d_bridge.h"
#include "select3d/select_stage.h"

#include "hero_roster.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "platform.h"
#include "settings.h"
#include "ui.h"
#include "imgui.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <future>
#include <sstream>
#include <string>
#include <vector>

namespace gdl::select3d {
namespace {
namespace theme = menu_theme;
namespace R = hero_roster;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
ImU32 with_alpha(ImU32 c, float a) {
    const unsigned v = unsigned(std::clamp(a, 0.0f, 1.0f) * float(c >> IM_COL32_A_SHIFT & 0xFF) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | v << IM_COL32_A_SHIFT;
}

// ---- the empty panels of the four player colours and their ornaments (from the player's disk, in memory only)
constexpr int kPanelW = 112, kPanelH = 320, kUp = 4;          // two Scale2x steps
constexpr int kTileW = kPanelW * kUp, kTileH = kPanelH * kUp;  // 448 x 1280
struct Panels {
    ImTextureData* atlas = nullptr;                // 4 colours across, panel row then ornament row
    bool loading = false, ready = false, failed = false;
    std::string disk;
    std::future<std::vector<R::Image>> job;
};
Panels& panels() { static Panels p; return p; }

// The DAC table the game programs (gamma 1.7, docs/gpu_live.md "Round 7"): the arcade picture is seen through it, so
// the panel pixels drawn by the host go through it too (measured: texel 16 -> 50, 49 -> 97, 57 -> 106 on screen).
uint8_t dac(uint8_t v) {
    static const std::array<uint8_t, 256> lut = [] {
        std::array<uint8_t, 256> t{};
        for (int i = 0; i < 256; ++i) t[size_t(i)] = uint8_t(std::lround(std::pow(i / 255.0, 1.0 / 1.7) * 255.0));
        return t;
    }();
    return lut[v];
}

// One colour's panel (S1 rows 0..255 over S2 rows 256..319, the 112 columns a panel shows) and its ornament layer: the
// frame, the "PLAYER n" lettering and every silver ornament that reaches into the portrait (the curled corners, the
// lions at the feet), which are drawn again over the hero.
void build_panel(const theme::BankPicture& s1, const theme::BankPicture& s2, R::Image& panel, R::Image& ornament) {
    panel.w = ornament.w = kPanelW; panel.h = ornament.h = kPanelH;
    panel.rgba.assign(size_t(kPanelW) * kPanelH, 0xFF000000u);
    ornament.rgba.assign(size_t(kPanelW) * kPanelH, 0u);
    const Rect pr = column_portrait(0);
    for (int y = 0; y < kPanelH; ++y)
        for (int x = 0; x < kPanelW; ++x) {
            const theme::BankPicture& src = y < 256 ? s1 : s2;
            const int sy = y < 256 ? y : y - 256;
            if (x >= src.w || sy >= src.h) continue;
            uint32_t c = src.rgba[size_t(sy) * size_t(src.w) + size_t(x)];
            const uint8_t r = dac(uint8_t(c)), g = dac(uint8_t(c >> 8)), b = dac(uint8_t(c >> 16));
            const uint32_t out = uint32_t(r) | uint32_t(g) << 8 | uint32_t(b) << 16 | 0xFF000000u;
            panel.rgba[size_t(y) * kPanelW + size_t(x)] = out;
            // the ornament test: outside the portrait everything; inside, bright low-saturation (silver) or bright yellow
            // texels within 26 texels of the portrait's edge
            const bool inside = x >= int(pr.x0) && x < int(pr.x1) && y >= int(pr.y0) && y < int(pr.y1);
            bool keep = !inside;
            if (inside) {
                const float fr = (c & 255) / 255.0f, fg = (c >> 8 & 255) / 255.0f, fb = (c >> 16 & 255) / 255.0f;
                const float mx = std::max({fr, fg, fb}), mn = std::min({fr, fg, fb});
                const float sat = mx > 0 ? (mx - mn) / mx : 0;
                const bool silver = sat < 0.28f && mx > 0.30f;
                const bool yellow = fr > 0.5f && fg > 0.35f && fb < fg * 0.5f;
                const int d = std::min({x - int(pr.x0), int(pr.x1) - 1 - x, y - int(pr.y0), int(pr.y1) - 1 - y});
                keep = (silver || yellow) && d < 26;
            }
            if (keep) ornament.rgba[size_t(y) * kPanelW + size_t(x)] = out;
        }
}

void ensure_panels(const std::string& disk) {
    Panels& p = panels();
    if (!ImGui::GetCurrentContext()) return;
    if (!p.loading && !p.ready && !p.failed) {
        p.loading = true; p.disk = disk;
        p.job = std::async(std::launch::async, [disk] {
            std::vector<R::Image> out(8);
            static const char* colours[4] = {"YEL", "BLU", "RED", "GRE"};
            std::vector<std::string> names;
            for (const char* c : colours) { names.push_back(std::string("S1_") + c); names.push_back(std::string("S2_") + c); }
            std::vector<theme::BankPicture> pictures;
            if (!theme::read_bank_pictures(disk, "/select", names, pictures)) return std::vector<R::Image>{};
            for (int c = 0; c < 4; ++c) {
                const auto& s1 = pictures[size_t(c * 2)];
                const auto& s2 = pictures[size_t(c * 2 + 1)];
                if (s1.rgba.empty() || s2.rgba.empty()) return std::vector<R::Image>{};
                R::Image panel, ornament;
                build_panel(s1, s2, panel, ornament);
                out[size_t(c)] = R::upscale_epx(R::upscale_epx(panel));
                out[size_t(4 + c)] = R::upscale_epx(R::upscale_epx(ornament));
            }
            return out;
        });
    }
    if (p.loading && p.job.valid() && p.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto images = p.job.get();
        p.loading = false;
        if (images.size() != 8 || images[0].rgba.empty()) { p.failed = true; return; }
        auto* t = IM_NEW(ImTextureData)();
        t->Create(ImTextureFormat_RGBA32, kTileW * 4, kTileH * 2);
        for (int i = 0; i < 8; ++i) {
            const R::Image& im = images[size_t(i)];
            const int x0 = (i % 4) * kTileW, y0 = (i / 4) * kTileH;
            for (int y = 0; y < kTileH && y < im.h; ++y)
                std::memcpy(t->GetPixelsAt(x0, y0 + y), &im.rgba[size_t(y) * size_t(im.w)], size_t(std::min(kTileW, im.w)) * 4);
        }
        ImGui::RegisterUserTexture(t);
        t->SetStatus(ImTextureStatus_WantCreate);
        p.atlas = t; p.ready = true;
    }
}

// ---- per-column presentation state
struct Column {
    ColumnAnim anim;
    double covered_since = -1;   // the column shows the 3D hero since (cross-fade from the arcade art)
};
std::array<Column, 4>& columns() { static std::array<Column, 4> c; return c; }
// Without the Direct3D 12 presenter the band comes back to the CPU and is shown as an ImGui texture.
struct CpuBand { ImTextureData* tex = nullptr; std::vector<uint32_t> pixels; uint32_t w = 0, h = 0; double first_request = -1; };
CpuBand& cpu_band() { static CpuBand b; return b; }
ImTextureRef band_texture(double now) {
    CpuBand& b = cpu_band();
    if (b.first_request < 0) b.first_request = now;
    const CpuRenderFn fn = cpu_renderer();
    if (!fn || now - last_presenter_frame() < 1.5 || now - b.first_request < 1.5) return ImTextureRef(ImTextureID(kBandTextureId));
    uint32_t w = 0, h = 0;
    if (fn(b.pixels, w, h) && w && h) {
        if (b.tex && (b.w != w || b.h != h)) { b.tex->SetStatus(ImTextureStatus_WantDestroy); ImGui::UnregisterUserTexture(b.tex); b.tex = nullptr; }
        if (!b.tex) {
            b.tex = IM_NEW(ImTextureData)();
            b.tex->Create(ImTextureFormat_RGBA32, int(w), int(h));
            ImGui::RegisterUserTexture(b.tex);
            b.w = w; b.h = h;
        }
        std::memcpy(b.tex->GetPixels(), b.pixels.data(), size_t(w) * h * 4);
        // A second update before the backend took the first must stay an update: asking to create a texture the
        // backend already has takes a new presenter slot and never frees the old one (as ui/hero_overlay.cpp upload()).
        if (b.tex->Status == ImTextureStatus_OK || b.tex->Status == ImTextureStatus_WantUpdates) {
            ImTextureRect r{0, 0, uint16_t(w), uint16_t(h)};
            b.tex->Updates.resize(0);
            b.tex->Updates.push_back(r); b.tex->UpdateRect = r;
            b.tex->SetStatus(ImTextureStatus_WantUpdates);
        } else if (b.tex->Status != ImTextureStatus_WantCreate) b.tex->SetStatus(ImTextureStatus_WantCreate);
    }
    return b.tex ? b.tex->GetTexRef() : ImTextureRef(ImTextureID(kBandTextureId));
}
// every shown column covered (diagnostic captures, service())
double g_all_covered_since = -1;
int g_shown_players = 0;

int level_of(const std::string& v, std::initializer_list<const char*> names) {
    int i = 0;
    for (const char* n : names) { if (v == n) return i; ++i; }
    return 0;
}

void draw_motto(ImDrawList* l, const Rect& box, float u, const std::string& motto, float alpha) {
    if (motto.empty()) return;
    ImFont* f = theme::title_font();
    std::vector<std::string> lines;
    std::istringstream in(motto);
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    const float px = std::round(11.0f * u), lh = std::round(10.5f * u);
    float y = box.y0;
    for (const auto& line : lines) {
        float size = px;
        ImVec2 e = f->CalcTextSizeA(size, FLT_MAX, 0, line.c_str());
        if (e.x > box.w()) { size = std::floor(size * box.w() / e.x); e = f->CalcTextSizeA(size, FLT_MAX, 0, line.c_str()); }
        const ImVec2 at(std::round((box.x0 + box.x1 - e.x) * 0.5f), std::round(y));
        const float o = std::max(1.0f, std::round(u * 0.6f));
        // engraved silver as the arcade shows it (its text alternates white and black every other frame: seen as grey)
        for (int k = 0; k < 4; ++k)
            l->AddText(f, size, ImVec2(at.x + (k & 1 ? o : -o), at.y + (k & 2 ? o : -o)), IM_COL32(8, 6, 12, int(150 * alpha)), line.c_str());
        l->AddText(f, size, at, IM_COL32(176, 172, 184, int(210 * alpha)), line.c_str());
        y += lh;
    }
}

void draw_flare(ImDrawList* l, ImVec2 c, float r, float k, float t) {
    if (k <= 0.001f) return;
    // warm light behind the hero, widening as it fades
    for (int i = 6; i >= 1; --i) {
        const float rr = r * (0.35f + 0.13f * float(i)) * (0.85f + 0.3f * k);
        l->AddCircleFilled(c, rr, IM_COL32(255, 214, 120, int(34.0f * k * (7 - i) / 6.0f)), 48);
    }
    // a ring of gold glints rising
    for (int i = 0; i < 9; ++i) {
        const float a = float(i) * 0.69813f + t * 1.7f;
        const ImVec2 p(c.x + std::cos(a) * r * 0.75f, c.y + std::sin(a) * r * 0.9f - t * r * 0.4f);
        theme::gem(l, p, std::max(1.5f, r * 0.035f * k), IM_COL32(255, 232, 160, int(230 * k)));
    }
}
} // namespace

namespace { std::array<std::atomic<float>, 4> g_turn{}; }
void set_turn(int player, float x) { if (player >= 0 && player < 4) g_turn[size_t(player)].store(x, std::memory_order_relaxed); }

void draw(const PcSettings& settings, bool side_bands) {
    // 3D heroes removed from the select screen (user, 2026-11-27): the redrawn 2D select art is shown instead.
    // An old gdl_settings.ini with select_3d_models=on no longer brings them back.
    const bool on = false; (void)settings;
    auto& cols = columns();
    g_shown_players = 0;
    if (!on || !renderer_available()) { for (auto& c : cols) c = Column{}; g_all_covered_since = -1; return; }
    const R::Snapshot snap = R::snapshot();
    if (!snap.select.active) { for (auto& c : cols) c = Column{}; g_all_covered_since = -1; return; }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    const std::string disk = pc_menu_host_info().disk_image;
    if (disk.empty()) return;
    ensure_panels(disk);
    theme::ensure_loaded(disk);
    const double now = now_s();

    // the arcade picture, as hero_overlay places it
    Picture pic;
    pic.w = side_bands ? std::min(display.x, display.y * 4.0f / 3.0f) : display.x;
    pic.h = side_bands ? std::min(display.y, display.x * 3.0f / 4.0f) : display.y;
    pic.x = std::floor((display.x - pic.w) * 0.5f); pic.y = std::floor((display.y - pic.h) * 0.5f);
    const float u = pic.h / 384.0f;
    const ImVec2 fb = ImGui::GetIO().DisplayFramebufferScale;

    // the request for the presenter thread: this frame's poses
    static uint64_t serial = 0;
    Request rq;
    rq.serial = ++serial; rq.time = now; rq.disk = disk;
    rq.pic_w = uint32_t(std::lround(pic.w * std::max(0.5f, fb.x))); rq.pic_h = uint32_t(std::lround(pic.h * std::max(0.5f, fb.y)));
    rq.settings.character_shading = level_of(settings.character_shading, {"off", "enhanced", "ultra"});
    rq.settings.material_model = settings.material_model == "pbr" ? 1 : 0;
    rq.settings.pbr_texture_detail = settings.pbr_texture_detail == "derived" ? 1 : 0;
    rq.settings.environment_lighting = level_of(settings.environment_lighting, {"off", "low", "high"});
    rq.settings.geometry_detail = level_of(settings.geometry_detail, {"original", "smoothed", "enhanced"});
    rq.settings.anisotropy = int(std::clamp(settings.anisotropy, 1u, 16u));
    bool any = false;
    for (int p = 0; p < 4; ++p) {
        const R::SelectPlayer& pl = snap.select.players[size_t(p)];
        Request::Column& c = rq.columns[p];
        c.colour = p; c.level = pl.level; c.cls = pl.shown ? pl.character : -1;
        c.pose = column_update(cols[size_t(p)].anim, c.cls, pl.shown && pl.chosen, now, g_turn[size_t(p)].load(std::memory_order_relaxed));
        any = any || c.cls >= 0;
    }
    if (!any) { for (auto& c : cols) c.covered_since = -1; g_all_covered_since = -1; cpu_band().first_request = -1; return; }
    publish_request(rq);
    const ImTextureRef hero_band = band_texture(now);

    // ---- draw what the renderer has finished (the arcade art stays until then)
    const Panels& pn = panels();
    const Status st = status();
    const bool fresh = st.ready && now - st.rendered_at < 0.4 && st.width > 0 && st.height > 0;
    ImDrawList* l = ImGui::GetForegroundDrawList();
    const Rect band_game{0.0f, kBandTop, 512.0f, kBandBottom};
    const Rect band = to_display(band_game, pic);
    int shown = 0, covered = 0;
    for (int p = 0; p < 4; ++p) {
        if (rq.columns[p].cls >= 0) ++shown;
        Column& col = cols[size_t(p)];
        const Request::Column& c = rq.columns[p];
        if (c.cls < 0 || !fresh || !pn.ready || st.shown_class[p] < 0) { col.covered_since = -1; continue; }
        if (col.covered_since < 0) col.covered_since = now;
        const float in = float(std::clamp((now - col.covered_since) / 0.25, 0.0, 1.0));
        if (in >= 1.0f) ++covered;
        const ImU32 white = with_alpha(IM_COL32_WHITE, in);
        const Rect panel = to_display(column_panel(p), pic);
        const Rect portrait = to_display(column_portrait(p), pic);
        const ImTextureRef atlas = pn.atlas->GetTexRef();
        const float du = 1.0f / 4.0f, dv = 1.0f / 2.0f, half_u = 0.5f / float(kTileW * 4), half_v = 0.5f / float(kTileH * 2);
        const ImVec2 t0(du * float(p) + half_u, half_v), t1(du * float(p + 1) - half_u, dv - half_v);
        // 1: the empty panel over the arcade's art
        l->AddImage(atlas, ImVec2(panel.x0, panel.y0), ImVec2(panel.x1, panel.y1), t0, t1, white);
        // 2: the flourish light behind the hero, then the hero (inside the portrait)
        const ImVec2 chest(std::round((portrait.x0 + portrait.x1) * 0.5f), pic.y + 170.0f * u);
        if (c.pose.flare > 0) draw_flare(l, chest, 62.0f * u, c.pose.flare * in, float(now - std::floor(now)));
        l->PushClipRect(ImVec2(portrait.x0, portrait.y0), ImVec2(portrait.x1, portrait.y1), true);
        const ImVec2 h0((portrait.x0 - band.x0) / band.w(), (portrait.y0 - band.y0) / band.h());
        const ImVec2 h1((portrait.x1 - band.x0) / band.w(), (portrait.y1 - band.y0) / band.h());
        l->AddImage(hero_band, ImVec2(portrait.x0, portrait.y0), ImVec2(portrait.x1, portrait.y1), h0, h1,
                    with_alpha(IM_COL32_WHITE, in * c.pose.alpha));
        l->PopClipRect();
        // 3: the frame's ornaments over the hero, 4: the motto
        l->AddImage(atlas, ImVec2(panel.x0, panel.y0), ImVec2(panel.x1, panel.y1), ImVec2(t0.x, t0.y + dv), ImVec2(t1.x, t1.y + dv), white);
        draw_motto(l, to_display(column_motto(p), pic), u, snap.select.players[size_t(p)].motto, in);
    }
    g_shown_players = shown;
    if (shown && covered == shown) { if (g_all_covered_since < 0) g_all_covered_since = now; }
    else g_all_covered_since = -1;
}

void service(Platform& platform) {
    static const char* dir = std::getenv("GDL_SELECT3D_CAPTURE");
    if (!dir || !*dir) return;
    static const char* frames_env = std::getenv("GDL_SELECT3D_CAPTURE_FRAMES");
    static const char* step_env = std::getenv("GDL_SELECT3D_CAPTURE_STEP");
    static const int frames = std::max(1, frames_env ? std::atoi(frames_env) : 6);
    static const double step = std::max(0.02, step_env ? std::atof(step_env) : 0.25);
    static std::array<int, 5> taken{};
    static double last = 0;
    const int n = std::clamp(g_shown_players, 0, 4);
    if (!n || g_all_covered_since < 0 || taken[size_t(n)] >= frames) return;
    const double now = now_s();
    if (now - g_all_covered_since < 2.5 || now - last < step) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
    const auto path = std::filesystem::u8path(dir) / ("select3d_" + std::to_string(n) + "p_" + std::to_string(taken[size_t(n)]) + ".ppm");
    platform.request_capture(path.u8string());
    std::fprintf(stderr, "SELECT3D capture %s (hero renderer gpu %.3f ms)\n", path.u8string().c_str(), status().gpu_ms);
    ++taken[size_t(n)];
    last = now;
}

} // namespace gdl::select3d
