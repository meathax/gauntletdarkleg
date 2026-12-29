// See select3d_overlay.h.
#include "select3d/select3d_overlay.h"
#include "select3d/select3d_bridge.h"
#include "select3d/select_stage.h"
#include "select3d/select_frame_matte.h"

#include "code_char_art.h"
#include "hero_roster.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "platform.h"
#include "import/texture_cache.h"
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

// ---- the empty panels of the four player colours, in memory only: the redrawn ones of the HD HUD pack, else the pictures
// of the player's disk enlarged
constexpr int kPanelW = 112, kPanelH = 320, kUp = 8;           // the size of the HD pack's panels
constexpr int kTileW = kPanelW * kUp, kTileH = kPanelH * kUp;  // 896 x 2560
struct Panels {
    std::array<ImTextureData*, 4> texture{};
    std::array<ImTextureData*, 4> front{};                     // the silver frame and "PLAYER n" alone, over the heroes
    bool ready = false, failed = false;
    uint64_t revision = 0;                                     // textures::hud_revision they were made for
    std::future<std::vector<R::Image>> job;
};
Panels& panels() { static Panels p; return p; }
std::atomic<bool> g_shutting_down{false};

// The DAC table the game programs (gamma 1.7, docs/gpu_live.md "Round 7"): the arcade picture is seen through it, so
// the disk's panel pixels drawn by the host go through it too (measured: texel 16 -> 50, 49 -> 97, 57 -> 106 on screen).
// The HD pack's pictures are painted as they are seen.
uint8_t dac(uint8_t v) {
    static const std::array<uint8_t, 256> lut = [] {
        std::array<uint8_t, 256> t{};
        for (int i = 0; i < 256; ++i) t[size_t(i)] = uint8_t(std::lround(std::pow(i / 255.0, 1.0 / 1.7) * 255.0));
        return t;
    }();
    return lut[v];
}

// One arcade picture at kUp times its size.
R::Image panel_part(const theme::BankPicture& arcade) {
    R::Image im{arcade.w, arcade.h, arcade.rgba};
    std::vector<uint8_t> hd;
    uint32_t scale = 0;
    if (textures::replacement(reinterpret_cast<const uint8_t*>(im.rgba.data()), uint32_t(im.w), uint32_t(im.h), hd, true, &scale) && scale > 0) {
        R::Image up{im.w * int(scale), im.h * int(scale), {}};
        up.rgba.resize(size_t(up.w) * size_t(up.h));
        std::memcpy(up.rgba.data(), hd.data(), std::min(hd.size(), up.rgba.size() * 4));
        im = std::move(up);
    } else {
        for (uint32_t& c : im.rgba) c = uint32_t(dac(uint8_t(c))) | uint32_t(dac(uint8_t(c >> 8))) << 8 | uint32_t(dac(uint8_t(c >> 16))) << 16 | 0xFF000000u;
        for (int k = 1; k < kUp; k *= 2) im = R::upscale_epx(im);
    }
    if (im.w != arcade.w * kUp || im.h != arcade.h * kUp) im = R::downscale(im, arcade.w * kUp, arcade.h * kUp);
    return im;
}
// Where the silver frame covers a panel, 0..255, kTileW x kTileH: the outline of select_frame_matte.h, smoothed.
std::vector<uint8_t> frame_matte() {
    static_assert(kMatteW * 2 == kTileW && kMatteH * 2 == kTileH);
    std::vector<float> m(size_t(kMatteW) * kMatteH), t(m.size());
    size_t at = 0;
    unsigned run = 0, shift = 0;
    bool on = false;
    for (const uint8_t b : kFrameMatte) {
        run |= unsigned(b & 127) << shift;
        shift += 7;
        if (b & 128) continue;
        for (; run && at < m.size(); --run) m[at++] = on ? 1.0f : 0.0f;
        on = !on; run = shift = 0;
    }
    const auto x_of = [](int x) { return std::clamp(x, 0, kMatteW - 1); };
    const auto y_of = [](int y) { return std::clamp(y, 0, kMatteH - 1); };
    for (int y = 0; y < kMatteH; ++y) for (int x = 0; x < kMatteW; ++x) {
        const float* r = &m[size_t(y) * kMatteW];
        t[size_t(y) * kMatteW + size_t(x)] = r[x] * 0.4f + (r[x_of(x - 1)] + r[x_of(x + 1)]) * 0.24f + (r[x_of(x - 2)] + r[x_of(x + 2)]) * 0.06f;
    }
    for (int y = 0; y < kMatteH; ++y) for (int x = 0; x < kMatteW; ++x) {
        const auto v = [&](int k) { return t[size_t(y_of(y + k)) * kMatteW + size_t(x)]; };
        m[size_t(y) * kMatteW + size_t(x)] = v(0) * 0.4f + (v(-1) + v(1)) * 0.24f + (v(-2) + v(2)) * 0.06f;
    }
    std::vector<uint8_t> out(size_t(kTileW) * kTileH);
    for (int y = 0; y < kTileH; ++y) {
        const float fy = (float(y) - 0.5f) * 0.5f;
        const int y0 = int(std::floor(fy));
        const float *a = &m[size_t(y_of(y0)) * kMatteW], *b = &m[size_t(y_of(y0 + 1)) * kMatteW], ky = fy - float(y0);
        for (int x = 0; x < kTileW; ++x) {
            const float fx = (float(x) - 0.5f) * 0.5f;
            const int x0 = int(std::floor(fx));
            const float kx = fx - float(x0);
            const float p = a[x_of(x0)] * (1 - kx) + a[x_of(x0 + 1)] * kx, q = b[x_of(x0)] * (1 - kx) + b[x_of(x0 + 1)] * kx;
            // a little inside the outline, so that no rim of the painting comes along
            out[size_t(y) * kTileW + size_t(x)] = uint8_t(std::lround(255.0f * std::clamp((p + (q - p) * ky - 0.42f) / 0.4f, 0.0f, 1.0f)));
        }
    }
    return out;
}
// The panel's picture where the frame and the yellow "PLAYER n" are, clear elsewhere.
R::Image front_of(const R::Image& panel, const std::vector<uint8_t>& matte) {
    R::Image o = panel;
    for (int y = 0; y < kTileH; ++y) for (int x = 0; x < kTileW; ++x) {
        const size_t i = size_t(y) * kTileW + size_t(x);
        const uint32_t c = o.rgba[i];
        int a = matte[i];
        if (y > 21 * kUp && y < 45 * kUp && x > 25 * kUp && x < 87 * kUp) {
            const int r = int(c & 255), g = int(c >> 8 & 255), b = int(c >> 16 & 255);
            a = std::max(a, std::clamp((std::min(r, g) - b - 12) * 6, 0, 255));
        }
        o.rgba[i] = (c & 0x00FFFFFFu) | uint32_t(a) << 24;
    }
    return o;
}
// The four panels, then their fronts.
// S1 and S2 are painted and upscaled independently. Feather the adjoining
// edges in texture space once, before extracting the foreground silverwork.
void join_panel(R::Image& panel) {
    constexpr int seam = 256 * kUp, span = 8 * kUp;
    for (int dy = 0; dy < span; ++dy) {
        const float t = float(dy) / span;
        const int w = int(std::lround(128 * (1 - t*t*(3 - 2*t))));
        for (int x = 0; x < kTileW; ++x) {
            auto& a = panel.rgba[(seam - 1 - dy)*kTileW + x];
            auto& b = panel.rgba[(seam + dy)*kTileW + x];
            const auto mix = [w](uint32_t p, uint32_t q) {
                uint32_t rgb = 0xff000000u;
                for (int s : {0, 8, 16})
                    rgb |= ((((p >> s) & 255)*(256-w) + ((q >> s) & 255)*w + 128) >> 8) << s;
                return rgb;
            };
            const auto top = mix(a,b);
            b = mix(b,a);
            a = top;
        }
    }
}

std::vector<R::Image> build_panels(const std::string& disk) {
    static const char* colours[4] = {"YEL", "BLU", "RED", "GRE"};
    std::vector<std::string> names;
    for (const char* c : colours) { names.push_back(std::string("S1_") + c); names.push_back(std::string("S2_") + c); }
    std::vector<theme::BankPicture> pictures;
    if (!theme::read_bank_pictures(disk, "/select", names, pictures) || pictures.size() != 8) return {};
    for (const auto& p : pictures) if (p.rgba.empty()) return {};
    std::vector<std::future<R::Image>> parts;
    for (const auto& p : pictures) parts.push_back(std::async(std::launch::async, [&p] { return panel_part(p); }));
    auto matte = std::async(std::launch::async, frame_matte);
    std::vector<R::Image> out(4);
    for (int c = 0; c < 4; ++c) {
        // S1 is rows 0..255 of the panel, S2 rows 256..319; a panel shows 112 of their 128 columns
        R::Image& panel = out[size_t(c)];
        panel = {kTileW, kTileH, std::vector<uint32_t>(size_t(kTileW) * kTileH, 0xFF000000u)};
        for (int part = 0; part < 2; ++part) {
            const R::Image im = parts[size_t(c * 2 + part)].get();
            const int y0 = part ? 256 * kUp : 0;
            for (int y = 0; y < im.h && y0 + y < kTileH; ++y)
                for (int x = 0; x < std::min(kTileW, im.w); ++x)
                    panel.rgba[size_t(y0 + y) * kTileW + size_t(x)] = im.rgba[size_t(y) * size_t(im.w) + size_t(x)] | 0xFF000000u;
        }
        join_panel(panel);
    }
    const std::vector<uint8_t> frame = matte.get();
    std::vector<std::future<R::Image>> fronts;
    for (const auto& panel : out) fronts.push_back(std::async(std::launch::async, [&panel, &frame] { return front_of(panel, frame); }));
    std::vector<R::Image> front;
    for (auto& f : fronts) front.push_back(f.get());
    for (auto& f : front) out.push_back(std::move(f));
    return out;
}

void ensure_panels(const std::string& disk) {
    if (g_shutting_down.load(std::memory_order_acquire)) return;
    Panels& p = panels();
    if (!ImGui::GetCurrentContext()) return;
    if (p.ready) {
        for (auto* arr : {&p.texture, &p.front})
            for (ImTextureData* t : *arr)
                if (t && t->Pixels && t->Status == ImTextureStatus_Destroyed)
                    t->SetStatus(ImTextureStatus_WantCreate);
    }
    const uint64_t revision = textures::hud_revision.load();
    if (!p.job.valid() && (p.revision != revision || (!p.ready && !p.failed))) {      // the old ones stay until the new are made
        p.revision = revision;
        p.job = std::async(std::launch::async, build_panels, disk);
    }
    if (!p.job.valid() || p.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const auto images = p.job.get();
    if (images.size() != 8) { p.failed = !p.ready; return; }
    for (size_t c = 0; c < 8; ++c) {
        ImTextureData*& t = c < 4 ? p.texture[c] : p.front[c - 4];
        const bool fresh = !t;
        if (fresh) { t = IM_NEW(ImTextureData)(); t->Create(ImTextureFormat_RGBA32, kTileW, kTileH); ImGui::RegisterUserTexture(t); }
        std::memcpy(t->GetPixels(), images[c].rgba.data(), images[c].rgba.size() * 4);
        if (t->Status == ImTextureStatus_OK || t->Status == ImTextureStatus_WantUpdates) {
            const ImTextureRect r{0, 0, uint16_t(kTileW), uint16_t(kTileH)};
            t->Updates.resize(0); t->Updates.push_back(r); t->UpdateRect = r;
            t->SetStatus(ImTextureStatus_WantUpdates);
        } else if (t->Status != ImTextureStatus_WantCreate) t->SetStatus(ImTextureStatus_WantCreate);
    }
    p.ready = true;
}

// ---- per-column presentation state
// Without the Direct3D 12 presenter the band comes back to the CPU and is shown as an ImGui texture.
struct CpuBand {
    ImTextureData* tex = nullptr;
    std::vector<ImTextureData*> retired;
    std::vector<uint32_t> pixels;
    uint32_t w = 0, h = 0;
    void reap_retired() {
        for (auto it = retired.begin(); it != retired.end();) {
            ImTextureData* t = *it;
            if (t->Status == ImTextureStatus_Destroyed || !ImGui::GetCurrentContext()) {
                if (ImGui::GetCurrentContext()) ImGui::UnregisterUserTexture(t);
                IM_DELETE(t);
                it = retired.erase(it);
            } else {
                ++it;
            }
        }
    }
};
CpuBand& cpu_band() { static CpuBand b; return b; }
ImTextureRef band_texture() {
    CpuBand& b = cpu_band();
    b.reap_retired();
    const char* backend = ImGui::GetIO().BackendRendererName;
    const bool d3d_presenter = backend && std::strcmp(backend, "gdl_presenter_d3d12") == 0;
    if (d3d_presenter) return ImTextureRef(ImTextureID(kBandTextureId));
    const CpuRenderFn fn = cpu_renderer();
    if (!fn) return ImTextureRef();
    uint32_t w = 0, h = 0;
    if (fn(b.pixels, w, h) && w && h) {
        if (b.tex && (b.w != w || b.h != h)) {
            b.tex->SetStatus(ImTextureStatus_WantDestroy);
            b.retired.push_back(b.tex);
            b.tex = nullptr;
        }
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
    if (b.tex && b.tex->Pixels && b.tex->Status == ImTextureStatus_Destroyed)
        b.tex->SetStatus(ImTextureStatus_WantCreate);
    return b.tex ? b.tex->GetTexRef() : ImTextureRef();
}
// every shown column covered (diagnostic captures, service())
double g_all_covered_since = -1;
int g_shown_players = 0;

int level_of(const std::string& v, std::initializer_list<const char*> names) {
    int i = 0;
    for (const char* n : names) { if (v == n) return i; ++i; }
    return 0;
}

void draw_motto(ImDrawList* l, const Rect& box, float sx, float u, const std::string& motto, float alpha, bool showcase) {
    if (motto.empty()) return;
    ImFont* f = theme::title_font();
    std::vector<std::string> lines;
    std::istringstream in(motto);
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    const float px = std::round(11.0f * u), lh = std::round(10.5f * u);
    float y = box.y0;
    if (showcase) {
        // Fade the caption into the painted landscape before the silver trim.
        const float mid = (box.x0 + box.x1) * 0.5f;
        const ImU32 ink = IM_COL32(10, 7, 25, int(205 * alpha));
        const ImU32 clear = IM_COL32(10, 7, 25, 0);
        const ImU32 gold = IM_COL32(250, 211, 135, int(205 * alpha));
        const float top = box.y0 - 4 * u, base = box.y1 + 3 * u;
        for (float side : {-1.f, 1.f}) {
            const float edge = mid + side * 47.0f * sx;
            const float end = mid + side * 26.0f * sx;
            const float start = mid + side * std::min(4.0f * u, 26.0f * sx);
            l->AddRectFilled({std::min(mid, end), top}, {std::max(mid, end), base}, ink);
            if (side < 0) l->AddRectFilledMultiColor({edge, top}, {end, base}, clear, ink, ink, clear);
            else l->AddRectFilledMultiColor({end, top}, {edge, base}, ink, clear, clear, ink);
            l->AddLine({start, top}, {end, top}, gold, std::max(1.f, u * .55f));
        }
        l->AddQuadFilled({mid, top - 2*u}, {mid + 2*u, top}, {mid, top + 2*u}, {mid - 2*u, top}, gold);
        y += (box.h() - lh * float(lines.size())) * .5f;
    }
    for (const auto& line : lines) {
        float size = px;
        ImVec2 e = f->CalcTextSizeA(size, FLT_MAX, 0, line.c_str());
        if (e.x > box.w()) { size = std::floor(size * box.w() / e.x); e = f->CalcTextSizeA(size, FLT_MAX, 0, line.c_str()); }
        const ImVec2 at(std::round((box.x0 + box.x1 - e.x) * 0.5f), std::round(y));
        const float o = std::max(1.0f, std::round(u * 0.6f));
        // engraved silver as the arcade shows it (its text alternates white and black every other frame: seen as grey)
        for (int k = 0; k < 4; ++k)
            l->AddText(f, size, ImVec2(at.x + (k & 1 ? o : -o), at.y + (k & 2 ? o : -o)), IM_COL32(8, 6, 12, int(150 * alpha)), line.c_str());
        l->AddText(f, size, at, showcase ? IM_COL32(255, 236, 194, int(255 * alpha)) : IM_COL32(176, 172, 184, int(210 * alpha)), line.c_str());
        y += lh;
    }
}

void draw_flare(ImDrawList* l, ImVec2 c, float r, float k, float t) {
    if (k <= 0.001f) return;
    // warm light behind the hero, widening as it fades
    for (int i = 6; i >= 1; --i) {
        const float rr = r * (0.35f + 0.13f * float(i)) * (0.85f + 0.3f * k);
        l->AddCircleFilled(c, rr, IM_COL32(255, 214, 120, int(34.0f * k * float(7 - i) / 6.0f)), 48);
    }
    // a ring of gold glints rising
    for (int i = 0; i < 9; ++i) {
        const float a = float(i) * 0.69813f + t * 1.7f;
        const ImVec2 p(c.x + std::cos(a) * r * 0.75f, c.y + std::sin(a) * r * 0.9f - t * r * 0.4f);
        theme::gem(l, p, std::max(1.5f, r * 0.035f * k), IM_COL32(255, 232, 160, int(230 * k)));
    }
}
// The hero's soft shadow on the ground of the panel.
void draw_shadow(ImDrawList* l, ImVec2 c, float rx, float ry, float k) {
    for (int i = 0; i < 8; ++i) {
        const float s = 1.0f - 0.11f * float(i);
        l->AddEllipseFilled(c, ImVec2(rx * s, ry * s), IM_COL32(4, 3, 10, int(22.0f * k)), 0.0f, 40);
    }
}

// The arcade picture, as hero_overlay places it.
Picture picture(bool side_bands, ImVec2 display = ImGui::GetIO().DisplaySize) {
    Picture pic;
    pic.w = side_bands ? std::min(display.x, display.y * 4.0f / 3.0f) : display.x;
    pic.h = side_bands ? std::min(display.y, display.x * 3.0f / 4.0f) : display.y;
    pic.x = std::floor((display.x - pic.w) * 0.5f); pic.y = std::floor((display.y - pic.h) * 0.5f);
    return pic;
}
Request make_request(const PcSettings& settings, uint32_t pic_w, uint32_t pic_h, const std::string& disk, double now) {
    static uint64_t serial = 0;
    Request rq;
    rq.serial = ++serial; rq.time = now; rq.disk = disk;
    rq.pic_w = pic_w; rq.pic_h = pic_h;
    rq.settings.character_shading = level_of(settings.character_shading, {"off", "enhanced", "ultra"});
    rq.settings.material_model = settings.material_model == "pbr" ? 1 : 0;
    rq.settings.pbr_texture_detail = settings.pbr_texture_detail == "derived" ? 1 : 0;
    rq.settings.environment_lighting = level_of(settings.environment_lighting, {"off", "low", "high"});
    rq.settings.geometry_detail = level_of(settings.geometry_detail, {"original", "smoothed", "enhanced", "ultra"});
    rq.settings.anisotropy = int(std::clamp(settings.anisotropy, 1u, 16u));
    rq.settings.character_models = settings.character_models == "enhanced" ? 1 : 0;
    rq.settings.hd_textures = settings.hd_world_textures == "enhanced";
    return rq;
}
Request request(const PcSettings& settings, const Picture& pic, const std::string& disk, double now) {
    const ImVec2 fb = ImGui::GetIO().DisplayFramebufferScale;
    return make_request(settings, uint32_t(std::lround(pic.w * std::max(0.5f, fb.x))),
                        uint32_t(std::lround(pic.h * std::max(0.5f, fb.y))), disk, now);
}
// The heroes stand on the screen wherever the 3D scene is drawn by the port: with the arcade's own renderer (the Arcade
// Original preset, the stock view) its painted heroes stay.
bool wanted(const PcSettings& settings) { return settings.scene_source && renderer_available(); }
} // namespace

namespace { std::array<std::atomic<float>, 4> g_turn{}; }
void set_turn(int player, float x) { if (player >= 0 && player < 4) g_turn[size_t(player)].store(x, std::memory_order_relaxed); }

void prepare(const PcSettings& settings, bool side_bands, int (*start_class)(), int pixel_w, int pixel_h) {
    if (g_shutting_down.load(std::memory_order_acquire) || !wanted(settings) || !ImGui::GetCurrentContext()) return;
    static double last = 0;
    const double now = now_s();
    if (now - last < 0.1) return;
    last = now;
    const std::string disk = pc_menu_host_info().disk_image;
    uint32_t pic_w = 0, pic_h = 0;
    if (pixel_w > 0 && pixel_h > 0) {
        const Picture pic = picture(side_bands, ImVec2(float(pixel_w), float(pixel_h)));
        pic_w = uint32_t(std::lround(pic.w));
        pic_h = uint32_t(std::lround(pic.h));
    } else {
        // ImGui has no display size before the first overlay frame.
        ImVec2 display = ImGui::GetIO().DisplaySize;
        ImVec2 fb = ImGui::GetIO().DisplayFramebufferScale;
        if (display.x <= 0 || display.y <= 0) {
            display = {float(settings.width), float(settings.height)};
            fb = {1.0f, 1.0f};
        }
        const Picture pic = picture(side_bands, display);
        pic_w = uint32_t(std::lround(pic.w * std::max(0.5f, fb.x)));
        pic_h = uint32_t(std::lround(pic.h * std::max(0.5f, fb.y)));
    }
    if (disk.empty() || pic_w < 64 || pic_h < 48) return;
    ensure_panels(disk);
    if (!status().error.empty()) return;
    Request rq = make_request(settings, pic_w, pic_h, disk, now);
    rq.prepare = true;
    rq.columns[0].cls = start_class ? start_class() : -1;
    publish_request(rq);
}

bool draw(const PcSettings& settings, bool side_bands, bool under_transition, unsigned plaque_mask) {
    static std::array<ColumnAnim, 4> cols{};
    static int last_frame = -1;
    const auto off = [&] { cols = {}; g_shown_players = 0; g_all_covered_since = -1; return true; };
    if (last_frame != ImGui::GetFrameCount() - 1) off();
    last_frame = ImGui::GetFrameCount();
    if (g_shutting_down.load(std::memory_order_acquire) || !wanted(settings)) return off();
    const R::Snapshot snap = R::snapshot();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const std::string disk = pc_menu_host_info().disk_image;
    if (!snap.select.active || display.x <= 0 || display.y <= 0 || disk.empty()) return off();
    ensure_panels(disk);
    theme::ensure_loaded(disk);
    const double now = now_s();
    const Picture pic = picture(side_bands);
    const float u = pic.h / 384.0f;

    // ---- the request for the presenter thread: this frame's poses
    const Status st = status();
    const bool fresh = st.ready && now - st.rendered_at < 2.0 && st.width > 0 && st.height > 0;
    Request rq = request(settings, pic, disk, now);
    int shown = 0, there = 0;
    for (int p = 0; p < 4; ++p) {
        const R::SelectPlayer& pl = snap.select.players[size_t(p)];
        Request::Column& c = rq.columns[p];
        c.colour = p; c.level = pl.level; c.cls = pl.shown ? pl.character : -1;
        c.choosing = pl.shown && !pl.chosen;
        if (pl.shown) c.skin = code_char_art::shown(p).dir;
        c.pose = column_update(cols[size_t(p)], c.cls, pl.shown && pl.chosen, now, g_turn[size_t(p)].load(std::memory_order_relaxed), fresh ? st.shown_class[p] : -1);
        if (c.cls < 0) continue;
        ++shown;
        if (c.pose.alpha >= 1.0f && fresh && st.shown_class[p] == c.cls) ++there;
    }
    if (!shown || !st.error.empty()) return off();
    publish_request(rq);
    const ImTextureRef hero_band = band_texture();

    // Cover the painting immediately. Only the model fades in as its frame arrives.
    const Panels& pn = panels();
    g_shown_players = shown;
    if (there == shown && pn.ready && !under_transition) { if (g_all_covered_since < 0) g_all_covered_since = now; }
    else g_all_covered_since = -1;

    ImDrawList* l = under_transition ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
    const Rect band = to_display(Rect{0.0f, kBandTop, 512.0f, kBandBottom}, pic);
    const float sx = pic.w / 512.0f;
    const int active_models = (fresh && st.character_models >= 0) ? st.character_models : rq.settings.character_models;
    const auto showcase = [&](int p) { return active_models != 0 && rq.columns[p].skin.empty(); };
    for (int p = 0; p < 4; ++p) {
        if (rq.columns[p].cls < 0) continue;
        const Rect panel = to_display(column_panel(p), pic);
        if (!pn.ready) {
            l->AddRectFilled(ImVec2(panel.x0, panel.y0), ImVec2(panel.x1, panel.y1), IM_COL32(19, 20, 31, 255));
            continue;
        }
        l->AddImage(pn.texture[size_t(p)]->GetTexRef(), ImVec2(panel.x0, panel.y0), ImVec2(panel.x1, panel.y1), ImVec2(0.5f / kTileW, 0.5f / kTileH),
                    ImVec2(1.0f - 0.5f / kTileW, 1.0f - 0.5f / kTileH));
    }
    for (int p = 0; p < 4; ++p) {
        const ColumnPose& pose = rq.columns[p].pose;
        if (rq.columns[p].cls < 0) continue;
        const float cx = pic.x + column_centre(p) * sx;
        draw_shadow(l, ImVec2(cx, pic.y + (showcase(p) ? kShowcaseFloor : 297.0f) * u), 34.0f * sx, 34.0f * 0.2f * u, pose.alpha);
        if (pose.flare > 0) draw_flare(l, ImVec2(cx, pic.y + 170.0f * u), 62.0f * u, pose.flare, float(now - std::floor(now)));
    }
    // The heroes are one picture, each in a pane of his own; his panel shows the middle of it.
    const bool have_band = hero_band._TexData != nullptr || hero_band._TexID != ImTextureID_Invalid;
    if (fresh && have_band) for (int p = 0; p < 4; ++p) {
        const float a = rq.columns[p].cls < 0 ? 0.0f : rq.columns[p].pose.alpha;
        if (a <= 0) continue;
        const Rect panel = to_display(column_panel(p), pic), pane = column_pane(p);
        l->AddImage(hero_band, ImVec2(panel.x0, band.y0), ImVec2(panel.x1, band.y1), ImVec2(pane.x0 / 512.0f, 0), ImVec2(pane.x1 / 512.0f, 1),
                    with_alpha(IM_COL32_WHITE, a));
    }
    if (!pn.ready) return false;
    // The silver frame lies over them.
    for (int p = 0; p < 4; ++p) {
        if (rq.columns[p].cls < 0) continue;
        const Rect panel = to_display(column_panel(p), pic);
        l->AddImage(pn.front[size_t(p)]->GetTexRef(), ImVec2(panel.x0, panel.y0), ImVec2(panel.x1, panel.y1), ImVec2(0.5f / kTileW, 0.5f / kTileH),
                    ImVec2(1.0f - 0.5f / kTileW, 1.0f - 0.5f / kTileH));
        // Close the open lattice over the stat tabs. The guest border starts
        // two rows below the image edge. Share rounded edges between neighbours.
        const float left = std::round(panel.x0), right = std::round(panel.x1);
        const auto strip = [&](float y0, float y1, ImU32 a, ImU32 b) {
            l->AddRectFilledMultiColor({left, std::round(panel.y1 + y0*u)}, {right, std::round(panel.y1 + y1*u)}, a,a,b,b);
        };
        const ImU32 base = IM_COL32(18,18,30,255), steel = IM_COL32(94,100,116,255);
        strip(-13, -3, IM_COL32(18,18,30,0), base);
        strip(-3, 0, base, IM_COL32(45,46,62,255));
        strip(0, 1, steel, IM_COL32(174,181,193,255));
        strip(1, 2.5f, steel, base);
    }
    for (int p = 0; p < 4; ++p)
        if (rq.columns[p].cls >= 0 && !(plaque_mask & (1u << p)))
            draw_motto(l, to_display(showcase(p) ? showcase_motto(p) : column_motto(p), pic),
                       sx, u, snap.select.players[size_t(p)].motto, 1.0f, showcase(p));
    return there == shown;
}

void shutdown() {
    g_shutting_down.store(true, std::memory_order_release);
    Panels& p = panels();
    if (p.job.valid()) {
        try { (void)p.job.get(); } catch (...) {}
    }
    const bool has_ctx = ImGui::GetCurrentContext() != nullptr;
    for (auto* arr : {&p.texture, &p.front}) {
        for (ImTextureData*& t : *arr) {
            if (!t) continue;
            if (has_ctx) ImGui::UnregisterUserTexture(t);
            IM_DELETE(t);
            t = nullptr;
        }
    }
    p.ready = false;
    p.failed = false;
    p.revision = 0;
    CpuBand& b = cpu_band();
    b.reap_retired();
    if (b.tex) {
        if (has_ctx) ImGui::UnregisterUserTexture(b.tex);
        IM_DELETE(b.tex);
        b.tex = nullptr;
    }
    b.pixels.clear();
    b.w = b.h = 0;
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
