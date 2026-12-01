// Gold progress on screen: see gold_hud.h and docs/gold_economy.md ("On screen").
#include "ui/gold_hud.h"
#include "ui/achievement_toasts.h"
#include "ui/layout.h"
#include "menu_theme.h"
#include "imgui_internal.h"
#if defined(GDL_TEXTURE_WEBP)
#include "webp/decode.h"
#endif
#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>

// The art atlas (tools/ui_art/make_gold_art.py), embedded by tools/embed_files.py (CMakeLists.txt).
extern "C" {
extern const unsigned char gdl_gold_art[];
extern const unsigned gdl_gold_art_size;
}

namespace gdl::gold_hud {
namespace {
namespace theme = menu_theme;
namespace L = ui_layout;
using achievement_toasts::scaled;
using achievement_toasts::detail::slab_path;
using achievement_toasts::detail::set_alpha;
using achievement_toasts::detail::diamond;
using achievement_toasts::detail::ease_out_back;

constexpr uint32_t kStateTally = 0x4011u;          // the level-end board (achievements.cpp)
constexpr uint64_t kCardDelayMs = 5000, kCardMs = 7000, kBannerMs = 5600, kBoardFadeMs = 450;
// Atlas cells (make_gold_art.py): emblems at 384 px in a 3 x 2 grid, then a row at y 768.
constexpr float kAtlasW = 1152, kIconAtlasH = 960, kAtlasH = 1440;
struct Sprite { float x, y, w, h; };
constexpr Sprite kSlab{0, 960, 768, 288}, kGoldChip{0, 1248, 384, 64}, kSteelChip{384, 1248, 384, 64};
constexpr Sprite kRule{0, 1312, 384, 40}, kTrough{384, 1312, 384, 48}, kFill{0, 1360, 384, 40};
constexpr Sprite kEmber{384, 1360, 384, 32}, kRays{768, 960, 384, 288}, kGlow{768, 1248, 384, 192};
constexpr ImU32 kHero[4] = {IM_COL32(232, 192, 72, 255), IM_COL32(86, 132, 226, 255), IM_COL32(212, 70, 58, 255), IM_COL32(82, 178, 98, 255)};
constexpr ImU32 kRankColour[6] = {IM_COL32(150, 146, 150, 255), IM_COL32(205, 127, 72, 255), IM_COL32(196, 204, 214, 255),
                                  IM_COL32(244, 196, 72, 255), IM_COL32(240, 118, 60, 255), IM_COL32(186, 120, 255, 255)};
constexpr ImU32 kGold = IM_COL32(236, 198, 110, 255), kCream = IM_COL32(252, 238, 212, 255), kBody = IM_COL32(214, 200, 186, 255);
constexpr ImU32 kSteel = IM_COL32(150, 162, 173, 255), kShadow = IM_COL32(7, 8, 12, 255), kMuted = IM_COL32(160, 148, 138, 255);

// ---- Simulation thread -> UI thread.
std::mutex mutex;
struct Inbox {
    uint32_t state = 0;
    std::array<Seat, 4> seats;
    std::vector<gold::BountyNote> bounties;
    std::vector<gold::RankUp> ranks;
    bool clear = false;
} inbox;

// ---- UI thread.
struct Note { gold::BountyNote n; uint64_t got = 0, card = 0; };
struct Banner { gold::RankUp r; uint64_t start = 0; };
struct Ui {
    uint32_t state = 0;
    std::array<Seat, 4> seats;
    std::vector<Note> notes;            // this level's bounties
    uint32_t level = ~0u;
    uint64_t board_since = 0, board_end = 0;   // the board is up since / faded out from (0: neither)
    bool board_seen = false;
    std::deque<Banner> banners;
    bool chime = false;
} ui;

void pump(uint64_t now) {
    std::vector<gold::BountyNote> bounties;
    std::vector<gold::RankUp> ranks;
    {
        std::lock_guard lock(mutex);
        if (inbox.clear) { ui.notes.clear(); ui.banners.clear(); ui.level = ~0u; ui.board_since = ui.board_end = 0; ui.board_seen = false; inbox.clear = false; }
        ui.state = inbox.state;
        ui.seats = inbox.seats;
        bounties.swap(inbox.bounties);
        ranks.swap(inbox.ranks);
    }
    now = std::max<uint64_t>(now, 1);
    for (auto &b : bounties) {
        // A new level (or the same level played again after its board): a fresh board.
        if (b.level != ui.level || (ui.notes.empty() && !ui.board_since)) { ui.notes.clear(); ui.level = b.level; ui.board_seen = false; ui.board_since = ui.board_end = 0; }
        // A player paid twice for a level (should not happen): the newest wins.
        ui.notes.erase(std::remove_if(ui.notes.begin(), ui.notes.end(), [&](const Note &n) { return n.n.player == b.player; }), ui.notes.end());
        ui.notes.push_back({std::move(b), now, 0});
    }
    for (auto &r : ranks) ui.banners.push_back({std::move(r), 0});
    // The board: up while the game shows its tally, then a short fade, then this level's bounties are done.
    const bool board = ui.state == kStateTally && !ui.notes.empty();
    if (board && !ui.board_since) { ui.board_since = now; ui.board_end = 0; ui.board_seen = true; }
    if (!board && ui.board_since) { ui.board_since = 0; ui.board_end = now; }
    if (ui.board_end && now >= ui.board_end + kBoardFadeMs) { ui.board_end = 0; ui.notes.clear(); ui.board_seen = false; }
    // No board yet a while after the exit (a partner still playing): the bounty shows as a card.
    if (!ui.board_seen)
        for (auto &n : ui.notes) if (!n.card && now >= n.got + kCardDelayMs) n.card = now;
    while (!ui.banners.empty() && ui.banners.front().start && now >= ui.banners.front().start + kBannerMs) ui.banners.pop_front();
    if (!ui.banners.empty() && !ui.banners.front().start) { ui.banners.front().start = now; ui.chime = true; }
}

bool card_visible(const Note &n, uint64_t now) { return n.card && !ui.board_seen && now < n.card + kCardMs; }

// ---- Art.
struct Art { ImTextureData *tex = nullptr; ImGuiContext *ctx = nullptr; float height = 0; bool tried = false; } art;
bool ensure_art() {
    if (art.ctx != ImGui::GetCurrentContext()) { art = Art{}; art.ctx = ImGui::GetCurrentContext(); }
    if (art.tried) return art.tex != nullptr;
    art.tried = true;
#if defined(GDL_TEXTURE_WEBP)
    int w = 0, h = 0;
    if (!gdl_gold_art_size || !WebPGetInfo(gdl_gold_art, gdl_gold_art_size, &w, &h) ||
        w != int(kAtlasW) || (h != int(kAtlasH) && h != int(kIconAtlasH))) return false;
    auto *t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    if (!WebPDecodeRGBAInto(gdl_gold_art, gdl_gold_art_size, static_cast<uint8_t *>(t->GetPixels()), size_t(w) * size_t(h) * 4, w * 4)) {
        IM_DELETE(t);
        return false;
    }
    t->UseColors = true;
    ImGui::RegisterUserTexture(t);
    art.tex = t;
    art.height = float(h);
    return true;
#else
    return false;
#endif
}
// A cell of the atlas drawn into [a, b].
void cell(ImDrawList *list, ImVec2 a, ImVec2 b, float x, float y, float w, float h, ImU32 tint) {
    list->AddImage(art.tex->GetTexRef(), a, b, ImVec2(x / kAtlasW, y / art.height), ImVec2((x + w) / kAtlasW, (y + h) / art.height), tint);
}

bool painted_ui() { return ensure_art() && art.height == kAtlasH; }

void painted_cell(ImDrawList *list, ImVec2 a, ImVec2 b, Sprite sprite, float alpha) {
    cell(list, a, b, sprite.x, sprite.y, sprite.w, sprite.h, scaled(IM_COL32_WHITE, 1.0f, alpha));
}

// Only the centre spans stretch. All slices share the exact same edges in screen and texture space.
void sliced(ImDrawList *list, ImVec2 a, ImVec2 b, Sprite sprite, float source_x, float source_y,
            float corner_x, float corner_y, float alpha) {
    corner_x = std::min(corner_x, (b.x - a.x) * 0.5f);
    corner_y = std::min(corner_y, (b.y - a.y) * 0.5f);
    const float x[]{a.x, a.x + corner_x, b.x - corner_x, b.x};
    const float y[]{a.y, a.y + corner_y, b.y - corner_y, b.y};
    const float u[]{sprite.x, sprite.x + source_x, sprite.x + sprite.w - source_x, sprite.x + sprite.w};
    const float v[]{sprite.y, sprite.y + source_y, sprite.y + sprite.h - source_y, sprite.y + sprite.h};
    const ImU32 tint = scaled(IM_COL32_WHITE, 1.0f, alpha);
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            if (x[col] < x[col + 1] && y[row] < y[row + 1])
                cell(list, {x[col], y[row]}, {x[col + 1], y[row + 1]}, u[col], v[row],
                     u[col + 1] - u[col], v[row + 1] - v[row], tint);
}
// Coin (or chest) icon, centred.
void icon(ImDrawList *list, ImVec2 c, float size, bool chest, float alpha) {
    const ImU32 tint = IM_COL32(255, 255, 255, int(255 * alpha));
    const ImVec2 a(std::round(c.x - size * 0.5f), std::round(c.y - size * 0.5f)), b(a.x + std::round(size), a.y + std::round(size));
    if (ensure_art()) {
        if (size <= 110) cell(list, a, b, chest ? 1056.0f : 960.0f, 768, 96, 96, tint);
        else cell(list, a, b, chest ? 192.0f : 0.0f, 768, 192, 192, tint);
        return;
    }
    list->AddCircleFilled(c, size * 0.44f, scaled(IM_COL32(150, 100, 30, 255), 1.0f, alpha), 32);
    list->AddCircleFilled(c, size * 0.38f, scaled(kGold, 1.0f, alpha), 32);
}

std::string upper(std::string s) {
    for (char &ch : s) if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
    return s;
}
std::string who(int player, const std::string &name) { return name.empty() ? "Player " + std::to_string(player + 1) : name; }

// Text with a drop shadow (readable over any picture); `bold` adds a faux bold pass (blackletter).
void shadowed(ImDrawList *list, ImFont *f, float size, ImVec2 at, ImU32 col, const std::string &text, float s, float alpha, bool bold = false) {
    list->AddText(f, size, ImVec2(std::round(at.x + s), std::round(at.y + s * 1.5f)), IM_COL32(0, 0, 0, int(230 * alpha)), text.c_str());
    list->AddText(f, size, ImVec2(std::round(at.x), std::round(at.y)), col, text.c_str());
    if (bold) list->AddText(f, size, ImVec2(at.x + std::max(0.5f, 0.6f * s), at.y), col, text.c_str());
}
float width_of(ImFont *f, float size, const std::string &t) { return f->CalcTextSizeA(size, FLT_MAX, 0, t.c_str()).x; }
// The largest size up to `size` at which `t` fits `room`.
float fit(ImFont *f, float size, const std::string &t, float room) {
    const float w = width_of(f, size, t);
    return w > room && w > 0 ? std::floor(size * room / w) : size;
}

// A carved slate slab with a steel bevel (the achievement pop-up's look), accent-coloured studs.
void slab(ImDrawList *list, ImVec2 a, ImVec2 b, float s, ImU32 accent, float alpha) {
    const float cut = std::round(12 * s);
    for (int i = 3; i >= 1; --i) {
        const float g = float(i) * 3.5f * s;
        slab_path(list, ImVec2(a.x - g * 0.4f, a.y + g * 0.5f), ImVec2(b.x + g * 0.4f, b.y + g * 1.2f), cut + g);
        list->PathFillConvex(IM_COL32(0, 0, 0, int(44 * alpha)));
    }
    if (painted_ui()) {
        sliced(list, a, b, kSlab, 92, 88, std::round(24 * s), std::round(23 * s), alpha);
        return;
    }
    const int first = list->VtxBuffer.Size;
    slab_path(list, a, b, cut);
    list->PathFillConvex(IM_COL32_WHITE);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, a, b, IM_COL32(46, 42, 50, 255), IM_COL32(14, 12, 18, 255));
    set_alpha(list, first, 0.94f * alpha);
    // a warm glow from the top, as torch light on stone
    list->PushClipRect(a, b, true);
    list->AddRectFilledMultiColor(a, ImVec2(b.x, a.y + (b.y - a.y) * 0.45f), scaled(accent, 1.0f, 0.10f * alpha), scaled(accent, 1.0f, 0.10f * alpha),
                                  scaled(accent, 1.0f, 0.0f), scaled(accent, 1.0f, 0.0f));
    list->PopClipRect();
    slab_path(list, a, b, cut);
    list->PathStroke(scaled(kShadow, 1.0f, alpha), std::max(2.0f, 4 * s), ImDrawFlags_Closed);
    slab_path(list, a, b, cut);
    list->PathStroke(scaled(kSteel, 0.88f, alpha), std::max(1.0f, 2.0f * s), ImDrawFlags_Closed);
    const ImVec2 inset(4 * s, 4 * s);
    slab_path(list, a + inset, b - inset, std::max(1.0f, cut - 2 * s));
    list->PathStroke(scaled(kSteel, 0.55f, alpha), std::max(1.0f, s), ImDrawFlags_Closed);
    list->AddLine(ImVec2(a.x + cut, a.y), ImVec2(b.x - cut, a.y), scaled(kSteel, 1.28f, alpha), std::max(1.0f, s));
    for (float dx : {-1.0f, 1.0f})
        for (float dy : {-1.0f, 1.0f}) {
            const ImVec2 corner(dx > 0 ? a.x : b.x, dy > 0 ? a.y : b.y);
            diamond(list, ImVec2(corner.x + dx * cut * 0.55f, corner.y + dy * cut * 0.55f), 3.5f * s, scaled(accent, 0.85f, alpha), scaled(kShadow, 1.0f, alpha));
        }
}
// A gold rule with a diamond in the middle.
void rule(ImDrawList *list, float x0, float x1, float y, float s, ImU32 col, float alpha) {
    const float th = std::max(1.0f, std::round(s)), gx = std::round((x0 + x1) * 0.5f);
    if (painted_ui() && x1 > x0) {
        // Keep the centre diamond and its engraved shoulders at a fixed size.
        const float half = std::min(28 * s, (x1 - x0) * 0.5f);
        const float u[]{0, 136, 248, 384};
        const float x[]{x0, gx - half, gx + half, x1};
        for (int i = 0; i < 3; ++i)
            if (x[i] < x[i + 1])
                painted_cell(list, {x[i], y - 4 * s}, {x[i + 1], y + 5 * s},
                             {kRule.x + u[i], kRule.y, u[i + 1] - u[i], kRule.h}, alpha);
        return;
    }
    const ImU32 on = scaled(col, 0.9f, alpha * 0.75f), off = scaled(col, 0.9f, 0.0f);
    list->AddRectFilledMultiColor(ImVec2(x0, y), ImVec2(gx - 5 * s, y + th), off, on, on, off);
    list->AddRectFilledMultiColor(ImVec2(gx + 5 * s, y), ImVec2(x1, y + th), on, off, off, on);
    diamond(list, ImVec2(gx, y + th * 0.5f), std::round(3 * s), on, 0);
}

// ---- The bounty panel (board column or card). Returns its height; draws only when `list` is set.
float bounty_panel(ImDrawList *list, ImVec2 a, float w, float s, const Note &note, float alpha, float age) {
    const auto &n = note.n;
    ImFont *gothic = theme::gothic_font(), *title = theme::title_font(), *semi = ui::font(ui::Font::Semibold), *body = ui::font(ui::Font::Regular);
    const auto rows = gold_progress::bounty_rows(n);
    const float pad = std::round(14 * s), inner = w - 2 * pad;
    const float tag_h = std::round(30 * s), name_px = std::round(20 * s), row_px = std::round(21 * s), val_px = std::round(24 * s);
    const float det_px = std::round(18 * s), tot_px = std::round(40 * s), lab_px = std::round(27 * s);
    float h = pad + tag_h + std::round(8 * s) + name_px * 1.25f + std::round(10 * s);
    for (const auto &r : rows) h += std::round(row_px * 1.35f) + (r.detail.empty() ? 0.0f : std::round(det_px * 1.2f));
    h += std::round(10 * s) + tot_px * 1.15f + pad;
    h = std::round(h);
    if (!list) return h;
    const ImU32 pc = kHero[std::clamp(n.player, 0, 3)];
    const ImVec2 b(a.x + w, a.y + h);
    slab(list, a, b, s, pc, alpha);
    float y = a.y + pad;
    const float cx = std::round(a.x + w * 0.5f);
    // Tag: a pointed chip, gold for a first clear, steel for a replay.
    {
        const std::string tag = gold_progress::bounty_tag(n);
        const bool first = n.first_clear;
        const float tsz = fit(title, std::round(21 * s), tag, inner - tag_h * 1.6f);
        const float tw = width_of(title, tsz, tag), tip = std::round(tag_h * 0.5f), cw = std::round(tw + tip * 2.2f);
        const ImVec2 ca(std::round(cx - cw * 0.5f), y), cb(ca.x + cw, y + tag_h);
        auto chip = [&] {
            list->PathLineTo(ImVec2(ca.x, ca.y + tip)); list->PathLineTo(ImVec2(ca.x + tip * 0.6f, ca.y));
            list->PathLineTo(ImVec2(cb.x - tip * 0.6f, ca.y)); list->PathLineTo(ImVec2(cb.x, ca.y + tip));
            list->PathLineTo(ImVec2(cb.x - tip * 0.6f, cb.y)); list->PathLineTo(ImVec2(ca.x + tip * 0.6f, cb.y));
        };
        const ImU32 tc = first ? IM_COL32(244, 196, 72, 255) : kSteel;
        if (painted_ui()) {
            sliced(list, ca, cb, first ? kGoldChip : kSteelChip, 54, 0, 13 * s, 0, alpha);
        } else {
            const int f0 = list->VtxBuffer.Size;
            chip(); list->PathFillConvex(IM_COL32_WHITE);
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, f0, list->VtxBuffer.Size, ca, ImVec2(ca.x, cb.y), scaled(tc, 0.5f, 1.0f), scaled(tc, 0.16f, 1.0f));
            set_alpha(list, f0, 0.96f * alpha);
            chip(); list->PathStroke(scaled(tc, 1.05f, alpha), std::max(1.0f, 1.4f * s), ImDrawFlags_Closed);
        }
        const float flash = first ? std::clamp(1.0f - std::fabs(age - 450.0f) / 350.0f, 0.0f, 1.0f) : 0.0f;
        if (flash > 0) for (int i = 4; i >= 1; --i) list->AddCircleFilled(ImVec2(cx, y + tag_h * 0.5f), cw * 0.3f * float(i) * 0.5f, scaled(tc, 1.0f, alpha * 0.05f * flash), 32);
        shadowed(list, title, tsz, ImVec2(cx - tw * 0.5f, y + (tag_h - tsz) * 0.5f), scaled(first ? IM_COL32(255, 246, 224, 255) : kCream, 1.0f, alpha), tag, s, alpha);
        y += tag_h + std::round(8 * s);
    }
    // Whose bounty: the hero's name in the player's colour.
    {
        const std::string nm = upper(who(n.player, n.name));
        const float sz = fit(title, name_px, nm, inner);
        const float nw = width_of(title, sz, nm);
        shadowed(list, title, sz, ImVec2(cx - nw * 0.5f, y), scaled(pc, 1.1f, alpha), nm, s, alpha);
        y += name_px * 1.25f;
        rule(list, a.x + pad, b.x - pad, std::round(y + 3 * s), s, kGold, alpha);
        y += std::round(10 * s);
    }
    // The parts, counting up one after another.
    auto count = [&](int v, float start, float span) {
        const float k = std::clamp((age - start) / span, 0.0f, 1.0f);
        return int(std::lround(double(v) * double(1.0f - (1.0f - k) * (1.0f - k))));
    };
    float start = 350.0f;
    for (const auto &r : rows) {
        const float rk = std::clamp((age - start + 120.0f) / 220.0f, 0.0f, 1.0f);
        const float ra = alpha * rk;
        const std::string v = gold_progress::grouped(uint64_t(count(r.gold, start, 650.0f)));
        const float vw = width_of(title, val_px, v);
        const float lsz = fit(semi, row_px, r.label, inner - vw - 8 * s);
        shadowed(list, semi, lsz, ImVec2(a.x + pad + (1.0f - rk) * -10 * s, y + (val_px - lsz) * 0.5f), scaled(kCream, 1.0f, ra), r.label, s, ra);
        shadowed(list, title, val_px, ImVec2(b.x - pad - vw, y), scaled(kGold, 1.0f, ra), v, s, ra);
        y += std::round(row_px * 1.35f);
        if (!r.detail.empty()) {
            const float dsz = fit(body, det_px, r.detail, inner);
            shadowed(list, body, dsz, ImVec2(a.x + pad, y - std::round(4 * s)), scaled(kMuted, 1.0f, ra * 0.95f), r.detail, s, ra);
            y += std::round(det_px * 1.2f);
        }
        start += 260.0f;
    }
    rule(list, a.x + pad, b.x - pad, std::round(y + 2 * s), s, kGold, alpha);
    y += std::round(10 * s);
    // The total: a coin, "Bounty", and the gold in large figures, glowing as it lands.
    {
        const float tstart = start + 100.0f, span = 800.0f;
        const int shown = count(n.parts.total, tstart, span);
        const float land = std::clamp(1.0f - std::fabs(age - (tstart + span)) / 380.0f, 0.0f, 1.0f);
        const std::string v = "+" + gold_progress::grouped(uint64_t(shown));
        const float coin = std::round(tot_px * 0.95f);
        const float vsz = fit(gothic, tot_px, v, inner - coin - width_of(gothic, lab_px, "Bounty") - 14 * s);
        const float vw = width_of(gothic, vsz, v);
        const ImVec2 cc(a.x + pad + coin * 0.5f, y + tot_px * 0.55f);
        if (land > 0) for (int i = 4; i >= 1; --i) list->AddCircleFilled(cc, coin * (0.5f + 0.2f * float(i)), IM_COL32(255, 200, 90, int(16 * land * alpha)), 32);
        icon(list, cc, coin * (1.0f + 0.12f * land), false, alpha);
        shadowed(list, gothic, lab_px, ImVec2(a.x + pad + coin + 8 * s, y + (tot_px - lab_px) * 0.6f), scaled(kGold, 1.0f, alpha), "Bounty", s, alpha, true);
        const ImVec2 vp(b.x - pad - vw, y);
        if (land > 0)
            for (int i = 0; i < 4; ++i) {
                const ImVec2 o(std::cos(float(i) * 1.5708f) * 2 * s, std::sin(float(i) * 1.5708f) * 2 * s);
                list->AddText(gothic, vsz, ImVec2(vp.x + o.x, vp.y + o.y), IM_COL32(255, 210, 110, int(70 * land * alpha)), v.c_str());
            }
        const int f0 = list->VtxBuffer.Size;
        shadowed(list, gothic, vsz, vp, IM_COL32(255, 255, 255, int(255 * alpha)), v, s, alpha, true);
        // gold gradient on the figures (the shadow pass is the first third of the vertices)
        const int n3 = (list->VtxBuffer.Size - f0) / 3;
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, f0 + n3, list->VtxBuffer.Size, ImVec2(0, vp.y + vsz * 0.25f), ImVec2(0, vp.y + vsz * 0.95f),
                                                      IM_COL32(255, 244, 200, 255), IM_COL32(226, 152, 52, 255));
    }
    return h;
}

// ---- The rank-up banner.
void banner(ImDrawList *list, ImVec2 view_pos, ImVec2 view_size, float s, float center_y, const Banner &bn, uint64_t now) {
    const float age = float(now - bn.start), left = float(bn.start + kBannerMs - std::min<uint64_t>(now, bn.start + kBannerMs));
    const float in = std::clamp(age / 520.0f, 0.0f, 1.0f), out = std::clamp(left / 520.0f, 0.0f, 1.0f);
    const float alpha = std::min(std::clamp(age / 180.0f, 0.0f, 1.0f), out);
    const int rank = std::clamp(bn.r.rank, 0, 5);
    const ImU32 rc = kRankColour[rank];
    ImFont *gothic = theme::gothic_font(), *title = theme::title_font(), *body = ui::font(ui::Font::Regular);
    const float w = std::min(std::round(780 * s), view_size.x - 32 * s), h = std::round(176 * s);
    const float em = std::round(232 * s);   // the emblem with its frame ornaments (the medallion is 80% of it)
    const float x0 = std::round(view_pos.x + (view_size.x - w) * 0.5f + em * 0.28f);
    const float drop = (1.0f - ease_out_back(in)) * -40 * s + (1.0f - out) * (1.0f - out) * -30 * s;
    const ImVec2 a(x0, std::round(center_y - h * 0.5f + drop)), b(a.x + w - em * 0.28f, a.y + h);
    slab(list, a, b, s, rc, alpha);
    // The emblem overlaps the slab's left edge: rays turn behind it and it stamps down from larger.
    const ImVec2 ec(a.x + em * 0.30f, (a.y + b.y) * 0.5f);
    const float land = std::clamp(1.0f - std::fabs(age - 620.0f) / 420.0f, 0.0f, 1.0f);
    const bool painted = painted_ui();
    if (painted) {
        const ImVec2 glow_half(em * 0.76f, em * 0.56f);
        painted_cell(list, ec - glow_half, ec + glow_half, kGlow, alpha * (0.32f + 0.4f * land));
        const float angle = age * 0.00035f;
        const float ray_half = em * (0.83f + 0.08f * land);
        const float cs = std::cos(angle), sn = std::sin(angle);
        auto corner = [&](float x, float y) {
            y *= kRays.h / kRays.w;
            return ec + ImVec2(x * cs - y * sn, x * sn + y * cs) * ray_half;
        };
        list->AddImageQuad(art.tex->GetTexRef(), corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1),
                           {kRays.x/kAtlasW, kRays.y/art.height}, {(kRays.x+kRays.w)/kAtlasW, kRays.y/art.height},
                           {(kRays.x+kRays.w)/kAtlasW, (kRays.y+kRays.h)/art.height}, {kRays.x/kAtlasW, (kRays.y+kRays.h)/art.height},
                           scaled(IM_COL32_WHITE, 1.0f, alpha * (0.48f + 0.45f * land)));
    } else {
        for (int i = 0; i < 16; ++i) {
            const float ang = float(i) * 0.3926991f + age * 0.00035f;
            const float r0 = em * 0.42f, r1 = em * (0.66f + 0.08f * float(i & 1)) * (0.9f + 0.1f * land);
            const ImVec2 p0(ec.x + std::cos(ang - 0.06f) * r0, ec.y + std::sin(ang - 0.06f) * r0), p1(ec.x + std::cos(ang) * r1, ec.y + std::sin(ang) * r1),
                p2(ec.x + std::cos(ang + 0.06f) * r0, ec.y + std::sin(ang + 0.06f) * r0);
            list->AddTriangleFilled(p0, p1, p2, scaled(rc, 1.1f, alpha * (0.18f + 0.25f * land)));
        }
        for (int i = 5; i >= 1; --i) list->AddCircleFilled(ec, em * (0.42f + 0.06f * float(i)), scaled(rc, 1.0f, alpha * (0.03f + 0.04f * land)), 48);
    }
    if (age > 560.0f && age < 1300.0f) {
        const float k = (age - 560.0f) / 740.0f;
        list->AddCircle(ec, em * (0.5f + 0.9f * k), scaled(rc, 1.2f, alpha * (1.0f - k) * 0.8f), 64, std::max(1.0f, 3.0f * s * (1.0f - k)));
    }
    const float stamp = age < 620.0f ? 1.0f + 0.5f * std::pow(1.0f - std::clamp((age - 120.0f) / 500.0f, 0.0f, 1.0f), 2.0f) : 1.0f;
    emblem(list, ec, em * stamp, rank, alpha * std::clamp((age - 80.0f) / 240.0f, 0.0f, 1.0f));
    // Text: header, the rank in the title lettering, its perk.
    const float tx = ec.x + em * 0.56f, room = b.x - tx - std::round(18 * s);
    float y = a.y + std::round(16 * s);
    {
        const std::string head = "Hoard rank reached", name = who(bn.r.player, bn.r.name);
        const float hsz = std::round(27 * s);
        shadowed(list, gothic, hsz, ImVec2(tx, y), scaled(kGold, 1.0f, alpha), head, s, alpha, true);
        const float nsz = fit(title, std::round(19 * s), upper(name), std::max(10.0f, room - width_of(gothic, hsz, head) - 16 * s));
        const float nw = width_of(title, nsz, upper(name));
        shadowed(list, title, nsz, ImVec2(b.x - std::round(18 * s) - nw, y + (hsz - nsz) * 0.6f), scaled(kHero[std::clamp(bn.r.player, 0, 3)], 1.1f, alpha), upper(name), s, alpha);
        y += hsz + std::round(4 * s);
        rule(list, tx, tx + room, y + 2 * s, s, rc, alpha);
        y += std::round(8 * s);
    }
    {
        const std::string big = upper(treasury::rank_name(rank)) + "!";
        const float bsz = fit(title, std::round(58 * s), big, room);
        if (land > 0)
            for (int i = 0; i < 4; ++i) {
                const ImVec2 o(std::cos(float(i) * 1.5708f) * 2.5f * s, std::sin(float(i) * 1.5708f) * 2.5f * s);
                list->AddText(title, bsz, ImVec2(tx + o.x, y + o.y), scaled(rc, 1.0f, alpha * 0.25f * land), big.c_str());
            }
        const int f0 = list->VtxBuffer.Size;
        shadowed(list, title, bsz, ImVec2(tx, y), IM_COL32(255, 255, 255, int(255 * alpha)), big, s, alpha);
        const int half = (list->VtxBuffer.Size - f0) / 2;
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, f0 + half, list->VtxBuffer.Size, ImVec2(0, y + bsz * 0.15f), ImVec2(0, y + bsz * 0.9f),
                                                      IM_COL32(255, 244, 206, 255), rank == 5 ? IM_COL32(200, 140, 255, 255) : IM_COL32(226, 156, 56, 255));
        y += bsz * 1.02f;
    }
    {
        const std::string perk = std::string("Perk: ") + treasury::rank_perk_text(rank);
        const float psz = fit(body, std::round(25 * s), perk, room);
        shadowed(list, body, psz, ImVec2(tx, y), scaled(kBody, 1.0f, alpha * 0.97f), perk, s, alpha);
    }
    // Time-left ember line along the bottom.
    const float frac = std::clamp(left / float(kBannerMs), 0.0f, 1.0f), ly = b.y - std::round(5 * s);
    const float lx0 = ec.x + em * 0.5f, lx1 = lx0 + (b.x - 14 * s - lx0) * frac;
    if (lx1 > lx0) {
        if (painted)
            sliced(list, ImVec2(lx0, ly - 4 * s), ImVec2(lx1, ly + 4 * s), kEmber, 28, 0, 7 * s, 0, alpha);
        else
            list->AddRectFilledMultiColor(ImVec2(lx0, ly - s), ImVec2(lx1, ly + s), scaled(rc, 0.6f, alpha * 0.2f), scaled(rc, 1.0f, alpha * 0.85f),
                                          scaled(rc, 1.0f, alpha * 0.85f), scaled(rc, 0.6f, alpha * 0.2f));
    }
}
}  // namespace

// ---- Simulation thread.
void feed(uint32_t game_state, const std::array<Seat, 4> &seats, std::vector<gold::BountyNote> bounties, std::vector<gold::RankUp> rank_ups) {
    std::lock_guard lock(mutex);
    inbox.state = game_state;
    inbox.seats = seats;
    for (auto &b : bounties) inbox.bounties.push_back(std::move(b));
    for (auto &r : rank_ups) inbox.ranks.push_back(std::move(r));
    if (inbox.bounties.size() > gold::kBountyNotes) inbox.bounties.erase(inbox.bounties.begin(), inbox.bounties.end() - long(gold::kBountyNotes));
    if (inbox.ranks.size() > 12) inbox.ranks.erase(inbox.ranks.begin(), inbox.ranks.end() - 12);
}
void clear() {
    std::lock_guard lock(mutex);
    inbox.bounties.clear();inbox.ranks.clear();inbox.clear = true;
}

// ---- UI thread.
bool wanted(uint64_t now) {
    pump(now);
    if (ui.board_since || ui.board_end || !ui.banners.empty()) return true;
    for (const auto &n : ui.notes) if (card_visible(n, now)) return true;
    return false;
}
bool take_chime() { const bool c = ui.chime; ui.chime = false; return c; }

void draw(ImDrawList *list, ImVec2 pos, ImVec2 size, float ui_scale, bool side_bands, uint64_t now) {
    pump(now);
    if (size.x < 64 || size.y < 64) return;
    now = std::max<uint64_t>(now, 1);
    // The arcade picture: a centred 4:3 of the full height when the bands beside it are free (hero_overlay).
    const float pic_w = side_bands ? std::min(size.x, size.y * 4.0f / 3.0f) : size.x;
    const float pic_h = side_bands ? std::min(size.y, size.x * 3.0f / 4.0f) : size.y;
    const ImVec2 pic(pos.x + (size.x - pic_w) * 0.5f, pos.y + (size.y - pic_h) * 0.5f);
    const float s = std::clamp(pic_h / 1080.0f, 0.5f, 3.0f) * std::clamp(ui_scale, 0.75f, 2.0f);
    const bool board = ui.board_since || ui.board_end;
    if (board && !ui.notes.empty()) {
        // Each paid player's column of the game's board (512 units wide: 0, 112, 288, 400; 112 wide), over the
        // treasure heap under the GOLD / KILLS / EXP lines.
        const float alpha = ui.board_since ? std::clamp(float(now - ui.board_since) / 350.0f, 0.0f, 1.0f)
                                           : 1.0f - std::clamp(float(now - ui.board_end) / float(kBoardFadeMs), 0.0f, 1.0f);
        const float age = ui.board_since ? float(now - ui.board_since) : 1e9f;
        static constexpr float kColumn[4] = {0, 112, 288, 400};
        for (const auto &n : ui.notes) {
            const int p = std::clamp(n.n.player, 0, 3);
            const float cx0 = pic.x + (kColumn[p] + 7.0f) / 512.0f * pic_w, cw = (112.0f - 14.0f) / 512.0f * pic_w;
            const float ps = std::min(s * 1.25f, cw / 220.0f);   // as large as the column allows
            const float h = bounty_panel(nullptr, ImVec2(), cw, ps, n, alpha, age);
            const float top = std::min(pic.y + pic_h * 0.28f, pic.y + pic_h * 0.80f - h);
            const float rise = (1.0f - std::clamp(age / 420.0f, 0.0f, 1.0f));
            bounty_panel(list, ImVec2(std::round(cx0), std::round(top + rise * rise * 30 * s)), std::round(cw), ps, n, alpha, age);
        }
    } else {
        // Cards (the board has not come): a column at the left, the oldest on top.
        float y = pic.y + pic_h * 0.30f;
        const float cs = s * 1.2f, w = std::round(std::min(330.0f * s, size.x * 0.3f)), x = std::round(pos.x + std::max(24.0f * s, (pic.x - pos.x - w) * 0.5f));
        for (const auto &n : ui.notes) {
            if (!card_visible(n, now)) continue;
            const float age = float(now - n.card), left = float(n.card + kCardMs - now);
            const float alpha = std::min(std::clamp(age / 220.0f, 0.0f, 1.0f), std::clamp(left / 450.0f, 0.0f, 1.0f));
            const float slide = (1.0f - ease_out_back(std::clamp(age / 520.0f, 0.0f, 1.0f))) * -(w + 40 * s);
            const float h = bounty_panel(nullptr, ImVec2(), w, cs, n, alpha, age);
            bounty_panel(list, ImVec2(x + slide, std::round(y)), w, cs, n, alpha, age);
            y += h + std::round(12 * s);
        }
    }
    if (!ui.banners.empty() && ui.banners.front().start) {
        // Over the board: below the treasure heaps' middle, clear of the players' figures; in play: the upper third.
        const float cy = board ? pic.y + pic_h * 0.70f : pic.y + pic_h * 0.27f;
        banner(list, pos, size, s, cy, ui.banners.front(), now);
    }
}

void emblem(ImDrawList *list, ImVec2 c, float size, int rank, float alpha) {
    rank = std::clamp(rank, 0, 5);
    if (alpha <= 0.0f) return;
    if (ensure_art()) {
        const ImU32 tint = IM_COL32(255, 255, 255, int(255 * std::clamp(alpha, 0.0f, 1.0f)));
        const ImVec2 a(std::round(c.x - size * 0.5f), std::round(c.y - size * 0.5f)), b(std::round(c.x + size * 0.5f), std::round(c.y + size * 0.5f));
        if (size <= 128) cell(list, a, b, 384.0f + 96.0f * float(rank), 768, 96, 96, tint);
        else cell(list, a, b, 384.0f * float(rank % 3), 384.0f * float(rank / 3), 384, 384, tint);
        return;
    }
    // Without the art: a drawn medallion in the rank's metal.
    const auto tier = rank >= 5 ? achievements::Tier::Epic : rank >= 3 ? achievements::Tier::Long : rank >= 2 ? achievements::Tier::Medium : achievements::Tier::Quick;
    achievement_toasts::medallion(list, c, size * 0.45f, tier, rank > 0, alpha);
}

float progress_line(ImDrawList *list, ImVec2 at, float width, float s, const gold_progress::Progress &p, float alpha) {
    const auto &c = ui::palette();
    const float px = ui::size::kBody, rpx = ui::size::kLead;
    const std::string rank = treasury::rank_name(p.rank);
    // The longest wording that fits: Full, then Short, then Tight.
    std::string rest;
    for (auto d : {gold_progress::Detail::Full, gold_progress::Detail::Short, gold_progress::Detail::Tight}) {
        rest = gold_progress::line(p, d).substr(rank.size());
        if (ui::text_size(rank.c_str(), ui::Font::Semibold, rpx).x + ui::text_size(rest.c_str(), ui::Font::Regular, px).x <= width ||
            d == gold_progress::Detail::Tight) break;
    }
    auto with = [&](ImU32 col, float k) { return scaled(col, 1.0f, k * alpha); };
    const ImVec2 re = L::text(list, "body", "gold:rank", at, rank, ui::Font::Semibold, rpx, with(kGold, 1.0f), width);
    const ImVec2 rs = ui::text_size(rest.c_str(), ui::Font::Regular, px);
    const ImVec2 ce = L::text(list, "body", "gold:line", ImVec2(at.x + re.x, at.y + std::round((re.y - rs.y) * 0.6f)), rest, ui::Font::Regular, px,
                              with(c.text, 0.9f), std::max(1.0f, width - re.x));
    const float th = std::max(re.y, ce.y);
    const float by = std::round(at.y + th + 6 * s), bh = std::max(4.0f, std::round(8 * s));
    if (list) {
        const ImVec2 ba(at.x, by), bb(at.x + width, by + bh);
        const float fx = std::round(at.x + width * std::clamp(p.fraction, 0.0f, 1.0f));
        if (painted_ui()) {
            sliced(list, ba, bb, kTrough, 54, 0, 7 * s, 0, alpha);
            if (fx > ba.x + 2 * s)
                sliced(list, ba + ImVec2(s, s), {fx - s, bb.y - s}, kFill, 36, 0, 5 * s, 0, alpha);
        } else {
            list->AddRectFilled(ba, bb, IM_COL32(8, 6, 8, int(220 * alpha)), bh * 0.5f);
            if (fx > at.x + 1) {
                const ImU32 l = p.rank >= 5 ? IM_COL32(150, 90, 230, 255) : IM_COL32(150, 96, 30, 255), r = p.rank >= 5 ? IM_COL32(236, 200, 255, 255) : IM_COL32(255, 222, 130, 255);
                const int f0 = list->VtxBuffer.Size;
                list->AddRectFilled(ba, ImVec2(fx, bb.y), IM_COL32_WHITE, bh * 0.5f);
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, f0, list->VtxBuffer.Size, ba, ImVec2(fx, ba.y), l, r);
                set_alpha(list, f0, alpha);
                list->AddLine(ImVec2(at.x + bh * 0.5f, ba.y + 1), ImVec2(fx - bh * 0.5f, ba.y + 1), IM_COL32(255, 250, 230, int(90 * alpha)), 1.0f);
                if (p.fraction < 1.0f) diamond(list, ImVec2(fx, ba.y + bh * 0.5f), bh * 0.9f, with(IM_COL32(255, 236, 180, 255), 1.0f), with(kShadow, 1.0f));
            }
            list->AddRect(ba, bb, with(IM_COL32(120, 96, 70, 255), 0.6f), bh * 0.5f, std::max(1.0f, s * 0.8f));
        }
    }
    return by + bh - at.y;
}

float pause_card(ImDrawList *list, ImVec2 top, float width, float s, int player) {
    Seat seat;
    {
        std::lock_guard lock(mutex);
        seat = inbox.seats[size_t(std::clamp(player, 0, 3))];
    }
    if (seat.name.empty()) return 0;
    const auto p = gold_progress::of_hero(seat.name, seat.code);
    const auto &c = ui::palette();
    const float w = std::round(std::min(width, 660 * s)), h = std::round(112 * s), em = std::round(104 * s);
    const ImVec2 a(std::round(top.x - w * 0.5f), std::round(top.y)), b(a.x + w, a.y + h);
    if (!list) return h;
    if (painted_ui()) {
        slab(list, a, b, s, kRankColour[p.rank], 1.0f);
    } else {
        theme::stone_panel(list, a, b, 4 * s, true);
        theme::frame(list, a, b);
    }
    L::region("gold", ImRect(a, b));
    const ImVec2 ec(a.x + std::round(8 * s) + em * 0.5f, (a.y + b.y) * 0.5f);
    for (int i = 3; i >= 1; --i) list->AddCircleFilled(ec, em * (0.42f + 0.07f * float(i)), scaled(kRankColour[p.rank], 1.0f, 0.05f), 40);
    emblem(list, ec, em, p.rank);
    const float tx = ec.x + em * 0.5f + std::round(14 * s), room = b.x - tx - std::round(16 * s);
    float y = a.y + std::round(14 * s);
    // The hero's name, and the purse ("Gold": what can be spent) at the right.
    const std::string purse = seat.gold >= 0 ? "Gold " + gold_progress::grouped(uint64_t(seat.gold)) : std::string();
    const ImVec2 pe = ui::text_size(purse.c_str(), ui::Font::Semibold, ui::size::kBody);
    const float coin = std::round(22 * s);
    const float npx = std::round(24 * s);
    const ImVec2 ne = L::title(list, "gold", "gold:hero", ImVec2(tx, y), seat.name.c_str(), npx, scaled(kHero[std::clamp(player, 0, 3)], 1.1f, 1.0f),
                               std::max(10.0f, room - (purse.empty() ? 0 : pe.x + coin + 20 * s)));
    if (!purse.empty()) {
        const float px = b.x - std::round(16 * s) - pe.x;
        icon(list, ImVec2(px - coin * 0.5f - 6 * s, y + ne.y * 0.5f), coin, false, 1.0f);
        L::text(list, "gold", "gold:purse", ImVec2(px, y + (ne.y - pe.y) * 0.5f), purse, ui::Font::Semibold, ui::size::kBody, c.text);
    }
    y += ne.y + std::round(8 * s);
    progress_line(list, ImVec2(tx, y), room, s, p, 1.0f);
    return h;
}
}  // namespace gdl::gold_hud
