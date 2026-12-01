#include "ui/hero_overlay.h"
#include "hero_roster.h"
#include "code_char_art.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "platform.h"
#include "save_profile.h"
#include "ui.h"
#include "ui_gdl.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "import/texture_cache.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace gdl::hero_overlay {
namespace {
namespace theme = menu_theme;
namespace R = hero_roster;

constexpr int kFace = 128;                    // face pictures after two Scale2x steps (32 -> 128)
constexpr int kThumbW = 320, kThumbH = 180;   // stored thumbnails
constexpr int kThumbCols = 3, kThumbRows = 5; // thumbnail sheet 1024 x 1024
constexpr int kSheet = 1024;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
ImU32 rgb(uint32_t c, float a = 1.0f) { return IM_COL32(c >> 16 & 255, c >> 8 & 255, c & 255, int(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f)); }
ImU32 with_alpha(ImU32 c, float a) {
    const unsigned v = unsigned(std::clamp(a, 0.0f, 1.0f) * float(c >> IM_COL32_A_SHIFT & 0xFF) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | v << IM_COL32_A_SHIFT;
}
ImU32 mix(ImU32 a, ImU32 b, float t) { return ui::mix(a, b, std::clamp(t, 0.0f, 1.0f)); }
constexpr ImU32 kIvory = IM_COL32(240, 228, 204, 255), kSecondary = IM_COL32(186, 170, 146, 255);
constexpr ImU32 kGold = IM_COL32(244, 190, 78, 255), kGoldDeep = IM_COL32(190, 146, 58, 255);
constexpr ImU32 kPewter = IM_COL32(150, 142, 160, 255), kPewterDark = IM_COL32(58, 50, 66, 255);

// Text with a soft drop shadow (readable over any picture).
void text(ImDrawList *l, ImFont *f, float px, ImVec2 at, ImU32 c, const std::string &s, float alpha = 1.0f) {
    const float o = std::max(1.0f, std::round(px * 0.07f));
    l->AddText(f, px, ImVec2(std::round(at.x) + o, std::round(at.y) + o), IM_COL32(0, 0, 0, int(200 * alpha)), s.c_str());
    l->AddText(f, px, ImVec2(std::round(at.x), std::round(at.y)), with_alpha(c, alpha), s.c_str());
}
ImVec2 measure(ImFont *f, float px, const std::string &s) { return f->CalcTextSizeA(px, FLT_MAX, 0, s.c_str()); }
std::string fit(ImFont *f, float px, std::string s, float w) {
    if (measure(f, px, s).x <= w) return s;
    while (!s.empty() && measure(f, px, s + "...").x > w) s.pop_back();
    return s + "...";
}
// Word-wrapped lines of `s` in width w (at most `max` lines; the last is shortened).
std::vector<std::string> wrap(ImFont *f, float px, const std::string &s, float w, size_t max) {
    std::vector<std::string> lines;
    std::istringstream in(s);
    std::string word, line;
    while (in >> word) {
        const std::string next = line.empty() ? word : line + " " + word;
        if (measure(f, px, next).x <= w || line.empty()) line = next;
        else { lines.push_back(line); line = word; }
    }
    if (!line.empty()) lines.push_back(line);
    if (lines.size() > max) {
        lines.resize(max);
        lines.back() = fit(f, px, lines.back() + " ...", w);
    }
    return lines;
}
ImFont *semibold() { return ui::font(ui::Font::Semibold); }
ImFont *regular() { return ui::font(ui::Font::Regular); }

// ---- Pictures: the class faces from the player's disk image and the thumbnails.
struct Sheets {
    ImTextureData *faces = nullptr, *thumbs = nullptr;
    bool faces_loading = false, faces_ready = false;
    uint64_t faces_revision = 0;   // textures::revision the faces were built for (HD HUD switch / pack)
    std::future<std::vector<R::Image>> faces_job;
    std::array<bool, 64> face_ok{};
    // thumbnails: slot -> key
    std::array<std::string, kThumbCols * kThumbRows> slot_key{};
    std::array<bool, kThumbCols * kThumbRows> slot_ok{};
};
Sheets &sheets() { static Sheets s; return s; }

ImTextureData *make_texture(int w, int h) {
    auto *t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    ImGui::RegisterUserTexture(t);
    return t;
}
void upload(ImTextureData *t, int x, int y, const R::Image &im) {
    if (!t || im.w <= 0 || im.h <= 0) return;
    const int w = std::min(im.w, t->Width - x), h = std::min(im.h, t->Height - y);
    for (int yy = 0; yy < h; ++yy)
        std::memcpy(t->GetPixelsAt(x, y + yy), &im.rgba[size_t(yy) * size_t(im.w)], size_t(w) * 4);
    if (t->Status == ImTextureStatus_OK) {
        ImTextureRect r{uint16_t(x), uint16_t(y), uint16_t(w), uint16_t(h)};
        t->Updates.push_back(r);
        t->UpdateRect = r;
        t->SetStatus(ImTextureStatus_WantUpdates);
    } else if (t->Status != ImTextureStatus_WantCreate) t->SetStatus(ImTextureStatus_WantCreate);
}

void ensure_textures() {
    auto &s = sheets();
    if (!ImGui::GetCurrentContext()) return;
    if (!s.faces) s.faces = make_texture(kFace * 8, kFace * 8);
    if (!s.thumbs) s.thumbs = make_texture(kSheet, kSheet);
    // The HD HUD switch or pack changed: rebuild the faces once the previous job is done.
    if (s.faces_ready && s.faces_revision != gdl::textures::revision.load()) {
        s.faces_loading = s.faces_ready = false;
        s.face_ok.fill(false);
    }
    if (!s.faces_loading) {
        s.faces_loading = true;
        s.faces_revision = gdl::textures::revision.load();
        const std::string disk = pc_menu_host_info().disk_image;
        s.faces_job = std::async(std::launch::async, [disk] {
            std::vector<R::Image> out(64);
            static const char *colours[4] = {"yel", "blu", "red", "gre"};
            static const char *upper[4] = {"YEL", "BLU", "RED", "GRE"};
            for (int c = 0; c < 4; ++c) {
                std::vector<std::string> names;
                for (int k = 0; k < 16; ++k) names.push_back(std::string(R::class_info(k).abbr) + "_FACE_" + upper[c]);
                std::vector<theme::BankPicture> pictures;
                theme::read_bank_pictures(disk, std::string("/players/sel/") + colours[c], names, pictures);
                for (int k = 0; k < 16 && k < int(pictures.size()); ++k) {
                    if (pictures[size_t(k)].rgba.empty()) continue;
                    R::Image im{pictures[size_t(k)].w, pictures[size_t(k)].h, pictures[size_t(k)].rgba};
                    // HD HUD textures (enhanced): the pack's 4x face, the same art the select screen shows;
                    // otherwise (or when the pack lacks it) two Scale2x steps of the arcade pixels.
                    std::vector<uint8_t> hd;
                    uint32_t scale = 4;
                    if (gdl::textures::replacement(reinterpret_cast<const uint8_t *>(im.rgba.data()), uint32_t(im.w), uint32_t(im.h), hd, true, &scale)) {
                        R::Image up{im.w * int(scale), im.h * int(scale), {}};
                        up.rgba.resize(size_t(up.w) * size_t(up.h));
                        std::memcpy(up.rgba.data(), hd.data(), std::min(hd.size(), up.rgba.size() * sizeof(up.rgba[0])));
                        im = std::move(up);
                    } else {
                        im = R::upscale_epx(R::upscale_epx(im));
                    }
                    if (im.w != kFace || im.h != kFace) im = R::downscale(im, kFace, kFace);
                    out[size_t(c * 16 + k)] = std::move(im);
                }
            }
            return out;
        });
    }
    if (!s.faces_ready && s.faces_job.valid() && s.faces_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto faces = s.faces_job.get();
        for (size_t i = 0; i < faces.size(); ++i) {
            if (faces[i].rgba.empty()) continue;
            upload(s.faces, int(i % 8) * kFace, int(i / 8) * kFace, faces[i]);
            s.face_ok[i] = true;
        }
        s.faces_ready = true;
    }
}
// A code character's select icon (code_char_art::Shown::icon, a HUD pack key) for player p; false when the pack
// has none or HD HUD textures are off (the caller then draws the base class's face). One texture per player.
bool draw_code_emblem(ImDrawList *l, ImVec2 a, ImVec2 b, int p, const std::string &key, float alpha) {
    struct Face { std::string key; uint64_t revision = 0; ImTextureData *tex = nullptr; bool ok = false; };
    static std::array<Face, 4> faces;
    if (key.empty() || p < 0 || p > 3 || !ImGui::GetCurrentContext()) return false;
    Face &f = faces[size_t(p)];
    const uint64_t revision = gdl::textures::revision.load();
    if (f.key != key || f.revision != revision) {   // a new choice or pack: decode once (one 256 x 256 image)
        f.key = key; f.revision = revision; f.ok = false;
        std::vector<uint8_t> hd;
        uint32_t scale = 4;
        if (gdl::textures::replacement_key(key, 32, 32, hd, true, &scale) && scale > 0) {
            R::Image im{int(32 * scale), int(32 * scale), {}};
            im.rgba.resize(size_t(im.w) * size_t(im.h));
            if (hd.size() >= im.rgba.size() * sizeof(im.rgba[0])) {
                std::memcpy(im.rgba.data(), hd.data(), im.rgba.size() * sizeof(im.rgba[0]));
                if (im.w != kFace || im.h != kFace) im = R::downscale(im, kFace, kFace);
                if (!f.tex) f.tex = make_texture(kFace, kFace);
                upload(f.tex, 0, 0, im);
                f.ok = true;
            }
        }
    }
    if (!f.ok) return false;
    const float r = std::max(2.0f, (b.x - a.x) * 0.08f);
    l->AddRectFilled(a, b, IM_COL32(12, 8, 15, int(240 * alpha)), r);
    l->AddImageRounded(f.tex->GetTexRef(), a, b, ImVec2(0.002f, 0.002f), ImVec2(0.998f, 0.998f), with_alpha(IM_COL32_WHITE, alpha), r);
    return true;
}
// A class face (player colour c), or a drawn emblem when the disk has none.
void draw_emblem(ImDrawList *l, ImVec2 a, ImVec2 b, int cls, int colour, float alpha) {
    auto &s = sheets();
    const R::ClassInfo &info = R::class_info(cls);
    const size_t i = size_t(std::clamp(colour, 0, 3) * 16 + std::clamp(cls, 0, 15));
    const float r = std::max(2.0f, (b.x - a.x) * 0.08f);
    l->AddRectFilled(a, b, IM_COL32(12, 8, 15, int(240 * alpha)), r);
    if (s.faces && s.face_ok[i]) {
        const float u0 = float(i % 8) * kFace / float(s.faces->Width), v0 = float(i / 8) * kFace / float(s.faces->Height);
        const float du = float(kFace) / float(s.faces->Width), dv = float(kFace) / float(s.faces->Height);
        l->AddImageRounded(s.faces->GetTexRef(), a, b, ImVec2(u0 + du * 0.004f, v0 + dv * 0.004f), ImVec2(u0 + du * 0.996f, v0 + dv * 0.996f),
                           with_alpha(IM_COL32_WHITE, alpha), r);
    } else {
        // Drawn emblem: a shield in the class colour with its initial.
        const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        const float h = (b.y - a.y) * 0.38f;
        const ImVec2 p[6] = {c + ImVec2(-h, -h), c + ImVec2(h, -h), c + ImVec2(h, h * 0.2f), c + ImVec2(0, h * 1.1f), c + ImVec2(-h, h * 0.2f), c + ImVec2(-h, -h)};
        l->AddConvexPolyFilled(p, 5, rgb(info.colour, 0.85f * alpha));
        l->AddPolyline(p, 6, with_alpha(kGold, alpha), std::max(1.0f, h * 0.08f), 0);
        const std::string letter(1, info.name[0]);
        ImFont *f = theme::title_font();
        const float px = h * 1.3f;
        const ImVec2 e = measure(f, px, letter);
        text(l, f, px, ImVec2(c.x - e.x * 0.5f, c.y - e.y * 0.55f), kIvory, letter, alpha);
    }
    l->AddRect(a, b, with_alpha(IM_COL32(0, 0, 0, 220), alpha), r, std::max(1.0f, (b.x - a.x) * 0.03f));
    l->AddRect(a + ImVec2(1, 1), b - ImVec2(1, 1), with_alpha(kPewter, alpha), r, std::max(1.0f, (b.x - a.x) * 0.02f));
}
// A thumbnail of `key` if it is in the sheet.
bool draw_thumb(ImDrawList *l, const std::string &key, ImVec2 a, ImVec2 b, float alpha, float rounding) {
    auto &s = sheets();
    if (!s.thumbs) return false;
    for (size_t i = 0; i < s.slot_key.size(); ++i) {
        if (!s.slot_ok[i] || s.slot_key[i] != key) continue;
        const float u0 = float(i % kThumbCols) * kThumbW / float(kSheet), v0 = float(i / kThumbCols) * kThumbH / float(kSheet);
        const float du = float(kThumbW) / float(kSheet), dv = float(kThumbH) / float(kSheet);
        // Fill the box keeping the thumbnail's 16:9 (crop the long side).
        const float bw = b.x - a.x, bh = b.y - a.y, want = bw / std::max(1.0f, bh), have = float(kThumbW) / float(kThumbH);
        float cu = 0, cv = 0;
        if (want > have) cv = (1.0f - have / want) * 0.5f; else cu = (1.0f - want / have) * 0.5f;
        l->AddImageRounded(s.thumbs->GetTexRef(), a, b, ImVec2(u0 + du * (cu + 0.002f), v0 + dv * (cv + 0.003f)),
                           ImVec2(u0 + du * (1 - cu - 0.002f), v0 + dv * (1 - cv - 0.003f)), with_alpha(IM_COL32_WHITE, alpha), rounding);
        return true;
    }
    return false;
}

// ---- Stone card: the menu's carved stone with the pewter rim and a player-colour rail.
void card(ImDrawList *l, ImVec2 a, ImVec2 b, float s, ImU32 accent, float alpha, bool focused) {
    const float r = std::round(5 * s);
    l->AddRectFilled(a + ImVec2(0, std::round(3 * s)), b + ImVec2(std::round(2 * s), std::round(5 * s)), IM_COL32(0, 0, 0, int(110 * alpha)), r);
    const int first = l->VtxBuffer.Size;
    theme::stone_panel(l, a, b, r, true);
    theme::frame(l, a, b);
    if (focused) {
        l->AddRect(a - ImVec2(2 * s, 2 * s), b + ImVec2(2 * s, 2 * s), with_alpha(kGold, 0.9f), r + 2 * s, std::max(1.5f, 2.2f * s));
    }
    // accent rail along the top
    l->AddRectFilled(ImVec2(a.x + 10 * s, a.y + 5 * s), ImVec2(b.x - 10 * s, a.y + 5 * s + std::max(2.0f, std::round(2.5f * s))), with_alpha(accent, 0.85f));
    if (alpha < 1.0f)
        for (int i = first; i < l->VtxBuffer.Size; ++i) {
            ImU32 &c = l->VtxBuffer[i].col;
            c = (c & ~IM_COL32_A_MASK) | (ImU32(float(c >> IM_COL32_A_SHIFT) * alpha + 0.5f) << IM_COL32_A_SHIFT);
        }
}

// ---- Thumbnails, sidecars and captures (UI thread).
struct Service {
    bool active = false;
    uint64_t capture_id = 0;
    std::string capture_path;
    std::vector<std::string> capture_keys;
    double capture_at = 0;
    R::Image latest;                 // last gameplay picture (downscaled)
    double latest_at = -1;
    std::future<R::Image> job;       // reading + downscaling a capture
    std::vector<std::string> job_keys;
    std::vector<std::string> deferred; // saved heroes waiting for this game's first gameplay picture
    std::map<std::string, int> gold; // sidecar values by key
    std::map<std::string, int> colour;
    uint64_t roster_generation = ~0ull;
    std::vector<std::string> roster_keys;
    std::map<std::string, std::filesystem::file_time_type> loaded_time;
    // diagnostics
    std::string diag_dir;
    double select_since = -1, title_since = -1;
    int select_players = 0;
    bool select_done = false, title_done = false, details_done = false;
    std::array<bool, 5> select_done_n{};
};
Service &svc() { static Service s; return s; }

// Snapshot cached per UI frame.
struct Frame {
    R::Snapshot snap;
    double at = -1;
};
Frame &frame_cache() { static Frame f; return f; }
const R::Snapshot &snap() {
    auto &f = frame_cache();
    const double t = now_s();
    if (t - f.at > 0.012) { f.snap = R::snapshot(); f.at = t; }
    return f.snap;
}

void write_sidecar(const std::string &key, int gold, int player) {
    const std::string folder = heroes_folder();
    if (folder.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(folder), ec);
    const auto path = std::filesystem::u8path(folder) / (key + ".txt");
    std::ofstream f(path, std::ios::trunc);
    f << "# Gauntlet Dark Legacy PC port: values the host read from the game's saved hero (display only)\n";
    if (gold >= 0) f << "gold=" << gold << "\n";
    if (player >= 0) f << "player=" << player << "\n";
}
void read_sidecar(const std::string &key) {
    auto &s = svc();
    const std::string folder = heroes_folder();
    if (folder.empty()) return;
    std::ifstream f(std::filesystem::u8path(folder) / (key + ".txt"));
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("gold=", 0) == 0) s.gold[key] = std::atoi(line.c_str() + 5);
        else if (line.rfind("player=", 0) == 0) s.colour[key] = std::clamp(std::atoi(line.c_str() + 7), 0, 3);
    }
}
// (Re)load the thumbnails of the roster's first heroes into the sheet.
void refresh_thumbs(const std::vector<R::SavedHero> &heroes) {
    auto &sh = sheets();
    auto &s = svc();
    if (!sh.thumbs) return;
    const std::string folder = heroes_folder();
    for (size_t i = 0; i < sh.slot_key.size(); ++i) {
        const std::string key = i < heroes.size() ? heroes[i].key() : std::string();
        bool ok = false;
        if (!key.empty() && !folder.empty()) {
            const auto path = std::filesystem::u8path(folder) / (key + ".png");
            std::error_code ec;
            const auto when = std::filesystem::last_write_time(path, ec);
            if (!ec) {
                if (sh.slot_key[i] == key && sh.slot_ok[i] && s.loaded_time[key] == when) continue;
                R::Image im;
                if (R::read_png(path.u8string(), im)) {
                    if (im.w != kThumbW || im.h != kThumbH) im = R::downscale(im, kThumbW, kThumbH);
                    upload(sh.thumbs, int(i % kThumbCols) * kThumbW, int(i / kThumbCols) * kThumbH, im);
                    s.loaded_time[key] = when;
                    ok = true;
                }
            }
        }
        sh.slot_key[i] = key;
        sh.slot_ok[i] = ok;
        if (!key.empty()) read_sidecar(key);
    }
}

// ---- Title browsing state.
struct Title {
    int selected = -1;          // card under the controller / keyboard focus
    int hovered = -1;           // card under the mouse
    bool details = false;
    int details_index = -1;
    int first = 0;              // first card shown
    std::vector<std::array<float, 4>> rects; // cards of the last frame (index = hero index)
    std::array<float, 4> panel{}; // the whole strip
    std::array<float, 4> details_rect{};
    bool pad_last = false;
    int pad_style = 0;
    double opened_at = 0;
};
Title &title() { static Title t; return t; }
bool inside(const std::array<float, 4> &r, float x, float y) { return x >= r[0] && x < r[2] && y >= r[1] && y < r[3]; }

std::string play_time(int seconds) {
    char buf[32];
    if (seconds >= 3600) std::snprintf(buf, sizeof buf, "%dh %02dm", seconds / 3600, seconds / 60 % 60);
    else std::snprintf(buf, sizeof buf, "%dm %02ds", seconds / 60, seconds % 60);
    return buf;
}
int bits(uint32_t v) { int n = 0; while (v) { n += int(v & 1u); v >>= 1; } return n; }

}  // namespace

std::string heroes_folder() {
    const std::string &folder = pc_menu_host_info().save_folder;
    if (folder.empty()) return {};
    return (std::filesystem::u8path(folder) / "heroes").u8string();
}

// =====================================================================================
// Character select panels.
static void select_plaque(ImDrawList *l, ImVec2 a, ImVec2 b, float s, ImU32 accent, bool ready) {
    const float rim = std::max(1.0f, std::round(s));
    const float inset = std::round(3 * s);
    l->AddRectFilled(a + ImVec2(0, 2 * rim), b + ImVec2(0, 3 * rim), IM_COL32(6, 5, 10, 210));
    theme::stone_panel(l, a, b, 0.0f, true);
    l->AddRectFilled(a + ImVec2(rim, rim), b - ImVec2(rim, rim), IM_COL32(13, 12, 21, 98));
    l->AddRect(a, b, IM_COL32(101, 103, 121, 255), 0.0f, rim);
    l->AddRect(a + ImVec2(inset, inset), b - ImVec2(inset, inset), IM_COL32(41, 40, 55, 255));
    const ImU32 edge = mix(IM_COL32(96, 98, 116, 255), accent, ready ? 0.72f : 0.44f);
    l->AddLine(ImVec2(a.x + inset, a.y + rim), ImVec2(b.x - inset, a.y + rim), edge, rim);
    for (float x : {a.x + inset, b.x - inset}) {
        theme::gem(l, ImVec2(x, a.y + rim), 2.2f * s, edge);
        theme::gem(l, ImVec2(x, b.y - rim), 2.2f * s, kPewter);
    }
}

bool select_wanted() {
    const auto &s = snap();
    if (!s.select.active) return false;
    for (const auto &p : s.select.players) if (p.shown) return true;
    return false;
}

void draw_select(float ui_scale, bool side_bands) {
    const auto &sn = snap();
    if (!sn.select.active) return;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    theme::ensure_loaded(pc_menu_host_info().disk_image);
    theme::apply();
    ensure_textures();
    ImDrawList *l = ImGui::GetForegroundDrawList();
    // The arcade picture: a centred 4:3 of the full height when the bands beside it are free.
    const float pic_w = side_bands ? std::min(display.x, display.y * 4.0f / 3.0f) : display.x;
    const float pic_h = side_bands ? std::min(display.y, display.x * 3.0f / 4.0f) : display.y;
    const float pic_x = std::floor((display.x - pic_w) * 0.5f), pic_y = std::floor((display.y - pic_h) * 0.5f);
    const float band = side_bands ? pic_x : 0.0f;
    const float u = pic_h / 384.0f; // one arcade pixel
    float s = std::clamp(display.y / 1080.0f, 0.5f, 4.0f) * std::clamp(ui_scale, 0.75f, 1.5f);
    ui::apply_style(s);
    const bool wide = band >= 150.0f * s;
    for (int p = 0; p < 4; ++p) {
        const R::SelectPlayer &pl = sn.select.players[size_t(p)];
        if (!pl.shown) continue;
        const R::ClassInfo &info = R::class_info(pl.character);
        // a code character (runtime/code_char_art.h): its name, a line on its base class and its own select icon
        const code_char_art::Shown code = code_char_art::shown(p);
        const std::string hero_name = code.name.empty() ? std::string(info.name) : code.name;
        const std::string hero_desc = code.name.empty() ? std::string(info.description)
                                                        : "Secret code character. Fights as the " + std::string(info.name) + ".";
        const ImU32 accent = rgb(R::player_colour(p));
        const float fade = pl.chosen ? 0.72f : 1.0f;
        if (wide) {
            // ---- Beside the picture: players 1 and 2 at the left, 3 and 4 at the right.
            const bool left = p < 2;
            const float margin = std::round(12 * s);
            const float w = std::min(band - 2 * margin, std::round(300 * s));
            const float x0 = left ? std::round((band - w) * 0.5f) : std::round(display.x - band + (band - w) * 0.5f);
            const float slot_h = (display.y - 3 * margin) * 0.5f;
            const float y0 = std::round(margin + (p % 2) * (slot_h + margin));
            const float pad = std::round(std::clamp(w * 0.06f, 8 * s, 16 * s));
            // contents, sized from the panel's width (the band is 240 px at 1080p 16:9)
            const float emblem = std::round(std::min(w * 0.30f, 84 * s));
            const float name_px = std::max(15.0f, std::round(std::min(34 * s, w * 0.135f)));
            const float label_px = std::max(12.0f, std::round(std::min(17 * s, w * 0.078f))), small_px = std::max(11.5f, std::round(std::min(16 * s, w * 0.072f)));
            const float bar_h = std::max(3.0f, std::round(7 * s)), row_h = std::round(label_px * 1.2f + bar_h + 9 * s);
            ImFont *tf = theme::title_font(), *sf = semibold(), *rf = regular();
            const auto desc = wrap(rf, small_px, hero_desc, w - 2 * pad, 3);
            const float h = std::round(pad * 2 + 4 * s + emblem + 18 * s + 4 * row_h + 6 * s + float(desc.size()) * small_px * 1.3f + (pl.chosen ? label_px * 1.8f : 0));
            // centred a little above the middle of the player's half of the band
            const float y = std::round(y0 + std::max(0.0f, slot_h - h) * 0.3f);
            const ImVec2 a(x0, y), b(x0 + w, std::min(y + h, display.y - margin));
            select_plaque(l, a, b, s, accent, pl.chosen);
            // emblem, class name, player and colour, level and initials
            const ImVec2 ea(a.x + pad, a.y + pad + 4 * s), eb(ea.x + emblem, ea.y + emblem);
            if (!draw_code_emblem(l, ea, eb, p, code.icon, fade)) draw_emblem(l, ea, eb, pl.character, p, fade);
            const float tx = eb.x + std::round(pad * 0.8f), tw = b.x - tx - pad * 0.5f;
            const float nm_px = std::max(10.0f, std::floor(name_px * std::min(1.0f, tw / std::max(1.0f, measure(tf, name_px, hero_name).x))));
            const std::string name = hero_name;
            text(l, tf, nm_px, ImVec2(tx, ea.y + (name_px - nm_px) * 0.6f), kGold, name, fade);
            const float l2 = ea.y + name_px * 1.08f;
            const std::string who = "Player " + std::to_string(p + 1) + "  \xC2\xB7  " + R::player_colour_name(p);
            const std::string who_short = "Player " + std::to_string(p + 1);
            text(l, sf, label_px, ImVec2(tx, l2), accent, measure(sf, label_px, who).x <= tw ? who : fit(sf, label_px, who_short, tw), fade);
            std::string lv = "Level " + std::to_string(pl.level);
            // The hero's name (docs/save_game.md); the arcade's initials only for a slot without one.
            const std::string shown = profile::shown_name(p);
            if (!shown.empty()) lv += "  \xC2\xB7  " + shown;
            else if (!pl.initials.empty()) lv += "  \xC2\xB7  " + pl.initials;
            text(l, rf, small_px, ImVec2(tx, l2 + label_px * 1.25f), kSecondary, fit(rf, small_px, lv, tw), fade);
            float yy = eb.y + std::round(10 * s);
            theme::rule(l, a.x + pad, b.x - pad, yy, with_alpha(kPewter, 0.64f * fade));
            yy += std::round(8 * s);
            // statistics: the order of the arcade's sheet (strength, speed, armor, magic)
            static const char *labels[4] = {"Strength", "Speed", "Armor", "Magic"};
            const int focus_stat = info.focus == 0 ? R::Strength : info.focus == 1 ? R::Armor : info.focus == 2 ? R::Magic : R::Speed;
            float top = 0;
            for (int k = 0; k < 4; ++k) top = std::max(top, pl.stat_max[size_t(k)]);
            for (int k = 0; k < 4; ++k) {
                const float v = pl.stat[size_t(k)], m = pl.stat_max[size_t(k)];
                const bool focus = k == focus_stat;
                const ImU32 ink = focus ? kGold : kIvory;
                text(l, sf, label_px, ImVec2(a.x + pad, yy), ink, labels[k], fade);
                char num[16]; std::snprintf(num, sizeof num, "%d", int(std::lround(v)));
                const ImVec2 ne = measure(sf, label_px, num);
                text(l, sf, label_px, ImVec2(b.x - pad - ne.x, yy), ink, num, fade);
                if (focus) theme::gem(l, ImVec2(a.x + pad + measure(sf, label_px, labels[k]).x + 9 * s, yy + label_px * 0.55f), 4 * s, with_alpha(kGold, fade));
                const float by = yy + label_px * 1.2f + 2 * s, bx0 = a.x + pad, bx1 = b.x - pad;
                l->AddRectFilled(ImVec2(bx0, by), ImVec2(bx1, by + bar_h), IM_COL32(8, 7, 12, int(230 * fade)));
                // the class maximum, as a darker track, and the value
                const float scale = top > 0 ? 1.0f / top : 0.0f;
                if (m > 0) l->AddRectFilled(ImVec2(bx0, by), ImVec2(bx0 + (bx1 - bx0) * std::min(1.0f, m * scale), by + bar_h), with_alpha(mix(accent, IM_COL32(37, 34, 49, 255), 0.78f), fade));
                const float fill = top > 0 ? std::min(1.0f, v * scale) : 0.0f;
                if (fill > 0) {
                    const ImU32 low = with_alpha(focus ? kGoldDeep : mix(accent, kPewterDark, 0.44f), fade);
                    const ImU32 high = with_alpha(focus ? kGold : mix(accent, kPewter, 0.25f), fade);
                    l->AddRectFilledMultiColor(ImVec2(bx0, by), ImVec2(bx0 + (bx1 - bx0) * fill, by + bar_h), high, high, low, low);
                }
                l->AddRect(ImVec2(bx0, by), ImVec2(bx1, by + bar_h), with_alpha(kPewterDark, fade));
                yy += row_h;
            }
            yy += std::round(2 * s);
            for (const auto &line : desc) { text(l, rf, small_px, ImVec2(a.x + pad, yy), kSecondary, line, fade); yy += small_px * 1.3f; }
            if (pl.chosen) {
                yy += std::round(4 * s);
                const std::string ready = "Ready for the journey";
                text(l, sf, label_px, ImVec2(std::round((a.x + b.x - std::min(measure(sf, label_px, ready).x, w - 2 * pad)) * 0.5f), yy), kGold, fit(sf, label_px, ready, w - 2 * pad));
            }
        } else {
            // ---- 4:3: a compact strip in the player's column, over the lower part of the character art
            // (between the class motto, which ends near y 245, and the stat tabs from y 312 of 384).
            static const float column_x[4] = {0, 112, 288, 400};
            const float cx0 = pic_x + (column_x[p] + 5) * u, cx1 = pic_x + (column_x[p] + 107) * u;
            const float w = cx1 - cx0, pad = std::max(3.0f, std::round(3.0f * u));
            ImFont *tf = theme::title_font(), *rf = regular(), *sf = semibold();
            float name_px = std::round(std::min(10.5f * u, (w - 2 * pad) / 4.6f));
            const float small_px = std::max(7.0f, std::round(6.4f * u));
            name_px = std::max(9.0f, std::floor(name_px * std::min(1.0f, (w - 2 * pad) / std::max(1.0f, measure(tf, name_px, hero_name).x))));
            const auto desc = wrap(rf, small_px, hero_desc, w - 2 * pad, u < 0.8f ? 1 : 2);
            const float ready_h = pl.chosen ? small_px * 1.3f : 0.0f;
            const float y0 = pic_y + 254 * u, y1 = std::round(y0 + pad * 2 + name_px * 1.05f + float(desc.size()) * small_px * 1.15f + ready_h);
            const ImVec2 a(cx0, y0), b(cx1, y1);
            select_plaque(l, a, b, u * 0.55f, accent, pl.chosen);
            const std::string name = hero_name;
            text(l, tf, name_px, ImVec2(std::round((a.x + b.x - measure(tf, name_px, name).x) * 0.5f), a.y + pad), kGold, name, fade);
            float yy = a.y + pad + name_px * 1.05f;
            for (const auto &line : desc) {
                text(l, rf, small_px, ImVec2(std::round((a.x + b.x - measure(rf, small_px, line).x) * 0.5f), yy), kIvory, line, fade);
                yy += small_px * 1.15f;
            }
            if (pl.chosen) {
                const std::string ready = "Ready";
                text(l, sf, small_px, ImVec2(std::round((a.x + b.x - measure(sf, small_px, ready).x) * 0.5f), yy), kGold, ready);
            }
        }
    }
}

// =====================================================================================
// Title: "Your Heroes".
bool title_details_open() { return title().details; }
void close_details() { title().details = false; }

bool title_process_event(const SDL_Event &e) {
    auto &t = title();
    const auto &s = snap();
    const int n = int(s.heroes.size());
    auto open = [&](int i) { if (i >= 0 && i < n) { t.details = true; t.details_index = i; t.selected = i; t.opened_at = now_s(); } };
    auto move = [&](int d) {
        if (!n) return;
        t.selected = t.selected < 0 ? (d > 0 ? 0 : n - 1) : (t.selected + d + n) % n;
        if (t.details) t.details_index = t.selected;
    };
    switch (e.type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        t.pad_last = true;
        switch (SDL_GetGamepadTypeForID(e.gbutton.which)) {
        case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: t.pad_style = 1; break;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: t.pad_style = 2; break;
        default: t.pad_style = 0; break;
        }
        if (t.details) {
            if (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) move(-1);
            else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) move(1);
            else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST || e.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH ||
                     e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH || e.gbutton.button == SDL_GAMEPAD_BUTTON_START) t.details = false;
            return true;
        }
        if (!n) return false;
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) { move(-1); return true; }
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) { move(1); return true; }
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH) { open(t.selected < 0 ? 0 : t.selected); return true; }
        return false;
    case SDL_EVENT_GAMEPAD_BUTTON_UP: return t.details;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: return t.details;
    case SDL_EVENT_KEY_DOWN: {
        t.pad_last = false;
        const auto k = e.key.scancode;
        const bool shift = (e.key.mod & SDL_KMOD_SHIFT) != 0;
        if (t.details) {
            if (k == SDL_SCANCODE_TAB) move(shift ? -1 : 1);
            else if (k == SDL_SCANCODE_ESCAPE || k == SDL_SCANCODE_BACKSPACE || k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER ||
                     k == SDL_SCANCODE_SPACE || k == SDL_SCANCODE_I) t.details = false;
            return true;
        }
        if (!n) return false;
        if (k == SDL_SCANCODE_TAB) { move(shift ? -1 : 1); return true; }
        if (k == SDL_SCANCODE_I && !e.key.repeat) { open(t.selected < 0 ? 0 : t.selected); return true; }
        return false;
    }
    case SDL_EVENT_KEY_UP: case SDL_EVENT_TEXT_INPUT: return t.details;
    case SDL_EVENT_MOUSE_MOTION: {
        t.hovered = -1;
        for (size_t i = 0; i < t.rects.size(); ++i) if (inside(t.rects[i], e.motion.x, e.motion.y)) t.hovered = int(i);
        if (t.details) return true;
        return inside(t.panel, e.motion.x, e.motion.y);
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        t.pad_last = false;
        if (t.details) {
            if (!inside(t.details_rect, e.button.x, e.button.y) || e.button.button == SDL_BUTTON_RIGHT) t.details = false;
            else t.details = false; // a click on the details closes them too
            return true;
        }
        for (size_t i = 0; i < t.rects.size(); ++i)
            if (inside(t.rects[i], e.button.x, e.button.y)) { if (e.button.button == SDL_BUTTON_LEFT) open(int(i)); return true; }
        return inside(t.panel, e.button.x, e.button.y);
    }
    case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_WHEEL:
        if (t.details) return true;
        if (e.type == SDL_EVENT_MOUSE_WHEEL && inside(t.panel, e.wheel.mouse_x, e.wheel.mouse_y)) { move(e.wheel.y > 0 ? -1 : 1); return true; }
        return inside(t.panel, e.type == SDL_EVENT_MOUSE_WHEEL ? e.wheel.mouse_x : e.button.x, e.type == SDL_EVENT_MOUSE_WHEEL ? e.wheel.mouse_y : e.button.y);
    default: return t.details;
    }
}

namespace {
void details_view(ImDrawList *l, ImVec2 display, float s, const R::SavedHero &h, float in) {
    auto &t = title();
    auto &sv = svc();
    const std::string key = h.key();
    const R::ClassInfo &info = R::class_info(h.class_id);
    const int colour = sv.colour.count(key) ? sv.colour[key] : 0;
    const ImU32 accent = rgb(R::player_colour(colour));
    // facts first: the panel is as tall as its contents
    std::vector<std::pair<std::string, std::string>> facts;
    facts.push_back({"Time played", play_time(h.play_seconds)});
    if (sv.gold.count(key)) facts.push_back({"Gold", std::to_string(sv.gold[key])});
    facts.push_back({"Runestones", std::to_string(bits(h.rune_bits)) + " of 13"});
    facts.push_back({"Enemies slain", std::to_string(h.enemies)});
    facts.push_back({"Generators destroyed", std::to_string(h.generators)});
    facts.push_back({"Treasures found", std::to_string(h.treasures)});
    facts.push_back({"Credits used", std::to_string(h.credits)});
    if (h.garm || h.skorne) facts.push_back({"Garm / Skorne defeated", std::to_string(h.garm) + " / " + std::to_string(h.skorne)});
    std::string realms;
    for (int bit = 0; bit < 11; ++bit) if (h.realm_bits >> bit & 1u) { if (!realms.empty()) realms += ", "; realms += R::realm_of_bit(bit); }
    if (realms.empty()) realms = "none yet";
    std::string others;
    for (int k = 0; k < 16; ++k) if (k != h.class_id && h.classes[size_t(k)].level > 1) {
        if (!others.empty()) others += ", ";
        others += std::string(R::class_info(k).name) + " " + std::to_string(h.classes[size_t(k)].level);
    }
    ImFont *tf = theme::title_font(), *sf = semibold(), *rf = regular();
    const float w = std::min(display.x - 40 * s, std::round(820 * s));
    const float pad = std::round(26 * s);
    const float big = std::round(48 * s), mid = std::round(28 * s), body = std::round(18 * s), small = std::round(16 * s);
    const float label_w = std::round(200 * s);
    const auto realm_lines = wrap(rf, body, realms, w - 2 * pad - label_w, 2);
    const auto other_lines = wrap(rf, body, others, w - 2 * pad - label_w, 2);
    const float pw = std::round((w - 3 * pad) * 0.52f), ph = std::round(pw * 9.0f / 16.0f);
    const float rows = float((facts.size() + 1) / 2);
    const float h0 = std::min(display.y - 40 * s, std::round(pad + 4 * s + ph + pad * 0.8f + 16 * s + rows * body * 1.6f + 8 * s +
                                                            float(realm_lines.size() + other_lines.size()) * body * 1.45f + small * 2.4f + pad));
    l->AddRectFilled(ImVec2(0, 0), display, IM_COL32(0, 0, 0, int(150 * in)));
    const ImVec2 a(std::round((display.x - w) * 0.5f), std::round((display.y - h0) * 0.5f)), b(a.x + w, a.y + h0);
    t.details_rect = {a.x, a.y, b.x, b.y};
    card(l, a, b, s, accent, in, false);
    // picture of the last adventure (or the class face)
    const ImVec2 pa(a.x + pad, a.y + pad + 4 * s), pb(pa.x + pw, pa.y + ph);
    l->AddRectFilled(pa - ImVec2(3 * s, 3 * s), pb + ImVec2(3 * s, 3 * s), IM_COL32(0, 0, 0, int(230 * in)), 4 * s);
    if (!draw_thumb(l, key, pa, pb, in, 3 * s)) {
        l->AddRectFilled(pa, pb, IM_COL32(20, 14, 26, int(255 * in)), 3 * s);
        const float e = std::round(ph * 0.7f);
        draw_emblem(l, ImVec2((pa.x + pb.x - e) * 0.5f, (pa.y + pb.y - e) * 0.5f), ImVec2((pa.x + pb.x + e) * 0.5f, (pa.y + pb.y + e) * 0.5f), h.class_id, colour, in);
    }
    l->AddRect(pa - ImVec2(2 * s, 2 * s), pb + ImVec2(2 * s, 2 * s), with_alpha(kPewter, in), 4 * s, std::max(1.0f, 1.5f * s));
    // name block: initials, class with its face, level, description
    const float nx = pb.x + pad, nw = b.x - pad - nx;
    float y = pa.y - 4 * s;
    text(l, tf, big, ImVec2(nx, y), kIvory, h.initials, in);
    y += big * 1.08f;
    const float face = std::round(mid * 1.25f);
    draw_emblem(l, ImVec2(nx, y), ImVec2(nx + face, y + face), h.class_id, colour, in);
    text(l, tf, mid, ImVec2(nx + face + 10 * s, y + (face - mid) * 0.35f), kGold, fit(tf, mid, info.name, nw - face - 10 * s), in);
    y += face + 8 * s;
    text(l, sf, body, ImVec2(nx, y), accent, "Level " + std::to_string(h.level), in);
    y += body * 1.5f;
    for (const auto &line : wrap(rf, small, info.description, nw, 3)) { text(l, rf, small, ImVec2(nx, y), kSecondary, line, in); y += small * 1.3f; }
    // facts in two columns
    float fy = pb.y + pad * 0.8f;
    theme::rule(l, a.x + pad, b.x - pad, fy, with_alpha(kGold, 0.6f * in));
    fy += std::round(16 * s);
    const float col_w = (w - 2 * pad - pad) * 0.5f;
    for (size_t i = 0; i < facts.size(); ++i) {
        const float cx = a.x + pad + float(i % 2) * (col_w + pad), cy = fy + float(i / 2) * body * 1.6f;
        text(l, rf, body, ImVec2(cx, cy), kSecondary, facts[i].first, in);
        const ImVec2 e = measure(rf, body, facts[i].second);
        text(l, rf, body, ImVec2(cx + col_w - e.x, cy), kIvory, facts[i].second, in);
    }
    fy += rows * body * 1.6f + 8 * s;
    text(l, rf, body, ImVec2(a.x + pad, fy), kSecondary, "Realms completed", in);
    for (const auto &line : realm_lines) { text(l, rf, body, ImVec2(a.x + pad + label_w, fy), kIvory, line, in); fy += body * 1.45f; }
    if (!other_lines.empty()) {
        text(l, rf, body, ImVec2(a.x + pad, fy), kSecondary, "Other classes", in);
        for (const auto &line : other_lines) { text(l, rf, body, ImVec2(a.x + pad + label_w, fy), kIvory, line, in); fy += body * 1.45f; }
    }
    const std::string hint = t.pad_last ? "LB / RB  other heroes      B  close" : "Tab  other heroes      Esc  close";
    text(l, rf, small, ImVec2(std::round((a.x + b.x - measure(rf, small, hint).x) * 0.5f), b.y - pad - small * 0.9f), kSecondary, hint, in);
}
}

namespace { struct SlotArea { bool on = false, sides = false; float top = 0, bottom = 0; } g_slots; }
void set_title_slot_area(bool on, bool sides, float top, float bottom) { g_slots = {on, sides, top, bottom}; }
void draw_title(float ui_scale, float visibility) {
    if (visibility <= 0.01f) return;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    const auto &s = snap();
    auto &t = title();
    auto &sv = svc();
    ensure_textures();
    if (s.generation && sv.roster_generation != s.generation) {
        // cheap check: roster keys changed?
        std::vector<std::string> keys;
        for (const auto &h : s.heroes) keys.push_back(h.key());
        if (keys != sv.roster_keys || sv.roster_generation == ~0ull) { sv.roster_keys = keys; refresh_thumbs(s.heroes); }
        sv.roster_generation = s.generation;
    }
    const float sc = std::clamp(display.y / 1080.0f, 0.5f, 4.0f) * std::clamp(ui_scale, 0.75f, 1.5f);
    ui::apply_style(sc);
    ImDrawList *l = ImGui::GetForegroundDrawList();
    const float in = visibility;
    const int n = int(s.heroes.size());
    if (t.selected >= n) t.selected = n - 1;
    ImFont *tf = theme::title_font(), *sf = semibold(), *rf = regular();
    // Placement: a column at the right; at 16:9 it sits in the band beside the 4:3 attract picture.
    // Wide windows: inside the band beside the attract picture; narrower ones: over its right edge.
    const float band = std::max(0.0f, (display.x - display.y * 4.0f / 3.0f) * 0.5f);
    const bool in_band = band >= 180 * sc;
    const float margin = std::round((in_band ? 12 : 22) * sc);
    const float w = std::round(in_band ? std::min(band - 2 * margin, 340 * sc) : 270 * sc);
    const float x0 = in_band ? std::round(display.x - band + (band - w) * 0.5f) : std::round(display.x - margin - w), x1 = x0 + w;
    float top = std::round(display.y * 0.05f), bottom = std::round(display.y * 0.72f);
    // One title layout with the couch-join slots (front_end.cpp slot_layout): beside the picture the
    // heroes fill the right band above P3 / P4; with the slots along the top they start below them.
    if (g_slots.on && g_slots.sides) bottom = std::min(bottom, std::round(g_slots.top - 16 * sc));
    if (g_slots.on && !g_slots.sides) top = std::max(top, std::round(g_slots.bottom + 16 * sc));
    const float head_px = std::round(std::min(32 * sc, w * 0.14f)), name_px = std::round(std::min(28 * sc, w * 0.125f));
    const float line_px = std::round(std::min(16 * sc, w * 0.072f));
    // header
    t.rects.assign(size_t(n), {0, 0, 0, 0});
    const std::string head = "Your Heroes";
    const ImVec2 he = measure(tf, head_px, head);
    float y = top;
    if (!s.roster_valid && n == 0) { t.panel = {0, 0, 0, 0}; return; } // no NVRAM data yet (still starting)
    text(l, tf, head_px, ImVec2(std::round((x0 + x1 - he.x) * 0.5f), y), kGold, head, in);
    y += head_px * 1.15f;
    theme::rule(l, x0 + 10 * sc, x1 - 10 * sc, y, with_alpha(kGold, 0.55f * in));
    y += std::round(12 * sc);
    const float card_pad = std::round(10 * sc);
    const float thumb_h = std::round((w - 2 * card_pad) * 9.0f / 16.0f);
    const float card_h = std::round(card_pad * 2 + thumb_h + name_px * 1.1f + line_px * 1.35f + 6 * sc);
    const float gap = std::round(12 * sc);
    const int fits = std::max(1, int((bottom - y + gap) / (card_h + gap)));
    if (n == 0) {
        const auto lines = wrap(rf, line_px, "No heroes are saved on this cabinet yet. Enter your initials and a password when you join a game, and your hero will be remembered here.", w - 2 * card_pad - 6 * sc, 8);
        const ImVec2 a(x0, y), b(x1, y + std::round(card_pad * 2 + 10 * sc + float(lines.size()) * line_px * 1.3f));
        card(l, a, b, sc, kGoldDeep, 0.92f * in, false);
        float yy = a.y + card_pad + 6 * sc;
        for (const auto &line : lines) {
            text(l, rf, line_px, ImVec2(a.x + card_pad + 3 * sc, yy), kSecondary, line, in);
            yy += line_px * 1.3f;
        }
        t.panel = {x0, top, x1, b.y};
        return;
    }
    // keep the selected card in view
    if (t.selected >= 0) {
        if (t.selected < t.first) t.first = t.selected;
        if (t.selected >= t.first + fits) t.first = t.selected - fits + 1;
    }
    t.first = std::clamp(t.first, 0, std::max(0, n - fits));
    for (int i = t.first; i < std::min(n, t.first + fits); ++i) {
        const R::SavedHero &h = s.heroes[size_t(i)];
        const std::string key = h.key();
        const R::ClassInfo &info = R::class_info(h.class_id);
        const int colour = sv.colour.count(key) ? sv.colour[key] : 0;
        const ImU32 accent = rgb(R::player_colour(colour));
        const bool focused = i == t.selected || i == t.hovered;
        const ImVec2 a(x0, y), b(x1, y + card_h);
        t.rects[size_t(i)] = {a.x, a.y, b.x, b.y};
        card(l, a, b, sc, accent, (focused ? 1.0f : 0.94f) * in, focused);
        const ImVec2 pa(a.x + card_pad, a.y + card_pad + 4 * sc), pb(b.x - card_pad, pa.y + thumb_h);
        l->AddRectFilled(pa - ImVec2(2 * sc, 2 * sc), pb + ImVec2(2 * sc, 2 * sc), IM_COL32(0, 0, 0, int(230 * in)), 3 * sc);
        const bool shot = draw_thumb(l, key, pa, pb, in, 2 * sc);
        if (!shot) {
            // no picture yet: the class face on a dark vignette, in the class colour
            const ImU32 c0 = with_alpha(mix(rgb(info.colour), IM_COL32(10, 6, 12, 255), 0.78f), in), c1 = with_alpha(IM_COL32(10, 6, 12, 255), in);
            l->AddRectFilledMultiColor(pa, pb, c0, c0, c1, c1);
            const float e = std::round(thumb_h * 0.78f);
            const ImVec2 ea(std::round((pa.x + pb.x - e) * 0.5f), std::round((pa.y + pb.y - e) * 0.5f));
            draw_emblem(l, ea, ea + ImVec2(e, e), h.class_id, colour, in);
        } else {
            // the class face as a small emblem in the corner of the picture
            const float e = std::round(thumb_h * 0.36f);
            const ImVec2 ea(pa.x + 6 * sc, pb.y - e - 6 * sc);
            draw_emblem(l, ea, ea + ImVec2(e, e), h.class_id, colour, in);
        }
        l->AddRect(pa - ImVec2(1, 1), pb + ImVec2(1, 1), with_alpha(kPewterDark, in), 3 * sc, std::max(1.0f, sc));
        float ty = pb.y + std::round(6 * sc);
        text(l, tf, name_px, ImVec2(a.x + card_pad + 2 * sc, ty), focused ? kGold : kIvory, h.initials, in);
        const std::string lvl = "Level " + std::to_string(h.level);
        const ImVec2 le = measure(sf, line_px * 1.1f, lvl);
        text(l, sf, line_px * 1.1f, ImVec2(b.x - card_pad - le.x, ty + (name_px - line_px * 1.1f) * 0.5f), accent, lvl, in);
        ty += name_px * 1.08f;
        std::string line = std::string(info.name) + "  \xC2\xB7  " + play_time(h.play_seconds);
        if (sv.gold.count(key)) line += "  \xC2\xB7  " + std::to_string(sv.gold[key]) + " gold";
        text(l, rf, line_px, ImVec2(a.x + card_pad + 2 * sc, ty), kSecondary, fit(rf, line_px, line, w - 2 * card_pad), in);
        y += card_h + gap;
    }
    // footer: how to browse, and "n more"
    std::string hint;
    if (n > fits) hint = std::to_string(t.first + 1) + "-" + std::to_string(std::min(n, t.first + fits)) + " of " + std::to_string(n) + "   ";
    hint += t.pad_last ? "LB / RB  browse    Y  details" : "Tab  browse    I  details";
    text(l, rf, line_px, ImVec2(std::round((x0 + x1 - measure(rf, line_px, hint).x) * 0.5f), y - gap + 6 * sc), kSecondary, fit(rf, line_px, hint, w), in);
    t.panel = {x0, top, x1, y};
    if (t.details && t.details_index >= 0 && t.details_index < n) {
        const float k = float(std::clamp((now_s() - t.opened_at) / 0.15, 0.0, 1.0));
        details_view(l, display, sc, s.heroes[size_t(t.details_index)], in * k);
    } else t.details = false;
}

// =====================================================================================
// Service: thumbnails and diagnostics.
void service(Platform &platform) {
    auto &s = svc();
    const double t = now_s();
    if (!s.active) {
        s.active = true;
        if (const char *d = std::getenv("GDL_HERO_UI_CAPTURE"); d && *d) { s.diag_dir = d; std::error_code ec; std::filesystem::create_directories(std::filesystem::u8path(s.diag_dir), ec); }
    }
    const std::string folder = heroes_folder();
    // Sidecars: values of the saved block (gold) the NVRAM copy does not keep.
    for (const auto &note : R::take_save_notes()) {
        std::cout << "Hero roster: " << note.key << " saved by the game" << (note.player >= 0 ? " (player " + std::to_string(note.player + 1) + ")" : std::string()) << std::endl;
        if (note.gold >= 0 || note.player >= 0) {
            write_sidecar(note.key, note.gold, note.player);
            if (note.gold >= 0) s.gold[note.key] = note.gold;
            if (note.player >= 0) s.colour[note.key] = note.player;
        }
    }
    // Finished capture -> downscale on a worker.
    if (!s.capture_path.empty() && !s.job.valid()) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(std::filesystem::u8path(s.capture_path), ec);
        if (!ec && size > 16) {
            const std::string path = s.capture_path;
            s.job_keys = s.capture_keys;
            s.capture_path.clear(); s.capture_keys.clear();
            s.job = std::async(std::launch::async, [path] {
                R::Image full, out;
                for (int attempt = 0; attempt < 20 && !R::read_ppm(path, full); ++attempt) std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if (full.w > 0) out = R::downscale(R::trim_black_bars(full), kThumbW, kThumbH, 0.3f);
                std::error_code e2; std::filesystem::remove(std::filesystem::u8path(path), e2);
                return out;
            });
        } else if (t - s.capture_at > 10.0) { s.capture_path.clear(); s.capture_keys.clear(); }
    }
    if (s.job.valid() && s.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        R::Image im = s.job.get();
        if (im.w > 0) {
            // A gameplay picture: kept for the next save, and given now to heroes saved before any play
            // of this game (the game also saves a passport when it is made on the select screen).
            s.latest = im; s.latest_at = t;
            for (const auto &key : s.deferred) if (std::find(s.job_keys.begin(), s.job_keys.end(), key) == s.job_keys.end()) s.job_keys.push_back(key);
            s.deferred.clear();
            for (const auto &key : s.job_keys)
                if (!folder.empty() && R::write_png((std::filesystem::u8path(folder) / (key + ".png")).u8string(), im))
                    std::cout << "Hero roster: picture of " << key << " saved" << std::endl;
        }
        if (!s.job_keys.empty()) { auto &sh = sheets(); for (auto &k : sh.slot_key) k.clear(); s.roster_keys.clear(); }
        s.job_keys.clear();
    }
    // Back in the attract sequence (a game ended, a board reset): the last game's pictures are no longer this game's.
    if (snap().game_state >= 0x8000u && snap().game_state <= 0x8009u) { s.latest = R::Image{}; s.deferred.clear(); }
    // New request from the hub.
    if (s.capture_path.empty() && !s.job.valid()) {
        R::CaptureRequest req = R::take_capture_request();
        if (req.valid && !folder.empty()) {
            if (req.for_save && s.latest.w > 0 && t - s.latest_at < 15 * 60.0) {
                for (const auto &key : req.keys)
                    if (R::write_png((std::filesystem::u8path(folder) / (key + ".png")).u8string(), s.latest))
                        std::cout << "Hero roster: picture of " << key << " saved" << std::endl;
                auto &sh = sheets(); for (auto &k : sh.slot_key) k.clear(); s.roster_keys.clear();
            } else if (req.for_save) {
                // Saved before this game showed any play: the picture follows from the first gameplay shot.
                for (const auto &key : req.keys) if (std::find(s.deferred.begin(), s.deferred.end(), key) == s.deferred.end()) s.deferred.push_back(key);
            } else {
                std::error_code ec;
                std::filesystem::create_directories(std::filesystem::u8path(folder), ec);
                s.capture_path = (std::filesystem::u8path(folder) / (".capture_" + std::to_string(req.id) + ".ppm")).u8string();
                s.capture_keys = req.for_save ? req.keys : std::vector<std::string>{};
                s.capture_at = t;
                platform.request_capture(s.capture_path);
            }
        }
    }
    // Diagnostic pictures.
    if (!s.diag_dir.empty() && s.capture_path.empty()) {
        const auto &sn = snap();
        int shown = 0;
        for (const auto &p : sn.select.players) shown += p.shown ? 1 : 0;
        bool all_chosen_or_choosing = shown > 0;
        if (shown && shown == s.select_players) {
            if (s.select_since < 0) s.select_since = t;
            if (t - s.select_since > 2.5 && !s.select_done_n[size_t(std::min(shown, 4))] && all_chosen_or_choosing) {
                s.select_done_n[size_t(std::min(shown, 4))] = true;
                platform.request_capture((std::filesystem::u8path(s.diag_dir) / ("hero_select_" + std::to_string(shown) + "p.ppm")).u8string());
            }
        } else { s.select_players = shown; s.select_since = -1; }
        const bool on_title = platform.front_end_screen() == FrontEndScreen::Title && !platform.front_end_confirming() && sn.roster_valid &&
                              (platform.game_status() & Platform::StatusAttractReady) != 0;
        if (on_title) {
            if (s.title_since < 0) s.title_since = t;
            auto &tt = title();
            if (!s.title_done && t - s.title_since > 4.0) { s.title_done = true; platform.request_capture((std::filesystem::u8path(s.diag_dir) / "hero_title.ppm").u8string()); }
            else if (s.title_done && !s.details_done && !sn.heroes.empty() && t - s.title_since > 5.0 && !tt.details) { tt.selected = 0; tt.details = true; tt.details_index = 0; tt.opened_at = t - 1; }
            else if (s.title_done && !s.details_done && tt.details && t - s.title_since > 6.0) {
                s.details_done = true;
                platform.request_capture((std::filesystem::u8path(s.diag_dir) / "hero_title_details.ppm").u8string());
            } else if (s.details_done && tt.details && t - s.title_since > 7.0) tt.details = false;
        } else s.title_since = -1;
    }
}

}  // namespace gdl::hero_overlay
