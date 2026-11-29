#pragma once
// Achievement pop-up: a carved obsidian slab with cut corners, a tier-metal rim and diamond studs that slides in at
// the top-right, clear of GDL's bottom HUD band, the top-centre party pop-ups and the boss bars. A tier medallion
// stamps into its recess with a shockwave and turning light rays, embers rise, a gold shimmer sweeps across, the
// tier and points sit in a pointed tag and an ember line burns down the time left before it slides away.
// Unlocks queue and show one at a time. Drawn on the foreground list (over the game, menus and host screens).
// Header-only; also provides the medallion used by the Achievements screen.
#include "achievements/achievements.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "menu_theme.h"
#include "ui.h"
#include "ui_gdl.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <deque>
#include <string>

namespace gdl::achievement_toasts {

inline ImU32 tier_colour(achievements::Tier tier, int alpha = 255) {
    switch (tier) {
    case achievements::Tier::Quick: return IM_COL32(205, 127, 72, alpha);    // bronze
    case achievements::Tier::Medium: return IM_COL32(196, 204, 214, alpha);  // silver
    case achievements::Tier::Long: return IM_COL32(244, 196, 72, alpha);     // gold
    case achievements::Tier::Epic: return IM_COL32(186, 120, 255, alpha);    // legendary violet
    }
    return IM_COL32(224, 178, 82, alpha);
}

inline ImU32 scaled(ImU32 c, float k, float alpha) {
    auto ch = [&](int shift) { return int(std::clamp(float((c >> shift) & 0xFF) * k, 0.0f, 255.0f)); };
    const int a = int(std::clamp(float((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha, 0.0f, 255.0f));
    return IM_COL32(ch(IM_COL32_R_SHIFT), ch(IM_COL32_G_SHIFT), ch(IM_COL32_B_SHIFT), a);
}

// A round medallion: dark rim, tier-coloured ring and face, and a five-pointed star (a padlock when locked).
inline void medallion(ImDrawList *list, ImVec2 c, float r, achievements::Tier tier, bool unlocked, float alpha = 1.0f,
                      float glow = 0.0f) {
    const ImU32 base = unlocked ? tier_colour(tier) : IM_COL32(110, 104, 112, 255);
    if (glow > 0.0f)
        for (int i = 4; i >= 1; --i)
            list->AddCircleFilled(c, r * (1.0f + 0.16f * float(i) * glow), scaled(base, 1.0f, alpha * 0.07f * glow), 48);
    list->AddCircleFilled(c, r, scaled(IM_COL32(18, 12, 16, 255), 1.0f, alpha), 48);
    list->AddCircleFilled(c, r * 0.9f, scaled(base, 0.55f, alpha), 48);
    list->AddCircleFilled(c, r * 0.78f, scaled(base, 1.0f, alpha), 48);
    list->AddCircleFilled(ImVec2(c.x - r * 0.14f, c.y - r * 0.18f), r * 0.55f, scaled(IM_COL32(255, 255, 255, 255), 1.0f, alpha * 0.16f), 40);
    list->AddCircle(c, r * 0.9f, scaled(base, 1.25f, alpha), 48, std::max(1.0f, r * 0.05f));
    const ImU32 ink = scaled(IM_COL32(40, 24, 18, 255), 1.0f, alpha * 0.92f);
    if (unlocked) {
        ImVec2 pts[10];
        for (int i = 0; i < 10; ++i) {
            const float a = -1.5707963f + float(i) * 0.6283185f, rr = (i & 1) ? r * 0.22f : r * 0.52f;
            pts[i] = ImVec2(c.x + std::cos(a) * rr, c.y + std::sin(a) * rr);
        }
        list->AddConcavePolyFilled(pts, 10, ink);
    } else {
        const float w = r * 0.62f, h = r * 0.46f;
        list->AddRectFilled(ImVec2(c.x - w * 0.5f, c.y - h * 0.15f), ImVec2(c.x + w * 0.5f, c.y + h * 0.85f), ink, r * 0.08f);
        list->PathArcTo(ImVec2(c.x, c.y - h * 0.15f), w * 0.32f, 3.14159265f, 6.2831853f, 16);
        list->PathStroke(ink, std::max(1.5f, r * 0.11f));
    }
}

struct Toast {
    const achievements::Definition *def = nullptr;
    std::uint64_t start = 0;   // ms; 0 = still queued
};
inline constexpr std::uint64_t kShowMs = 6200;

inline void push(std::deque<Toast> &queue, const achievements::Definition *def) { queue.push_back({def, 0}); }
inline bool active(const std::deque<Toast> &queue) { return !queue.empty(); }

namespace detail {
inline float hash01(std::uint32_t n) {
    n = (n ^ 61u) ^ (n >> 16); n *= 9u; n ^= n >> 4; n *= 0x27d4eb2du; n ^= n >> 15;
    return float(n & 0xFFFFFF) / float(0xFFFFFF);
}
inline float ease_out_back(float t) {
    const float c = 1.45f, u = t - 1.0f;
    return 1.0f + (c + 1.0f) * u * u * u + c * u * u;
}
inline void set_alpha(ImDrawList *list, int first, float alpha) {
    const ImU32 a = ImU32(std::clamp(int(255 * alpha), 0, 255)) << IM_COL32_A_SHIFT;
    for (int v = first; v < list->VtxBuffer.Size; ++v) list->VtxBuffer[v].col = (list->VtxBuffer[v].col & ~IM_COL32_A_MASK) | a;
}
// Card outline: a rectangle with cut (chamfered) corners, like a carved slab.
inline void slab_path(ImDrawList *list, ImVec2 a, ImVec2 b, float c) {
    list->PathLineTo(ImVec2(a.x + c, a.y)); list->PathLineTo(ImVec2(b.x - c, a.y));
    list->PathLineTo(ImVec2(b.x, a.y + c)); list->PathLineTo(ImVec2(b.x, b.y - c));
    list->PathLineTo(ImVec2(b.x - c, b.y)); list->PathLineTo(ImVec2(a.x + c, b.y));
    list->PathLineTo(ImVec2(a.x, b.y - c)); list->PathLineTo(ImVec2(a.x, a.y + c));
}
inline void diamond(ImDrawList *list, ImVec2 c, float r, ImU32 fill, ImU32 edge) {
    list->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), fill);
    if (edge) list->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), edge, std::max(1.0f, r * 0.25f));
}
// Text with wide letter spacing (engraved small caps).
inline float spaced_width(ImFont *f, float size, const char *text, float track) {
    float w = 0; char ch[2] = {0, 0};
    for (const char *p = text; *p; ++p) { ch[0] = *p; w += f->CalcTextSizeA(size, FLT_MAX, 0, ch).x + track; }
    return w > 0 ? w - track : 0;
}
inline void spaced_text(ImDrawList *list, ImFont *f, float size, ImVec2 at, ImU32 col, ImU32 shadow, float sh, const char *text, float track) {
    char ch[2] = {0, 0}; float x = at.x;
    for (const char *p = text; *p; ++p) {
        ch[0] = *p;
        list->AddText(f, size, ImVec2(std::round(x + sh), std::round(at.y + sh)), shadow, ch);
        list->AddText(f, size, ImVec2(std::round(x), std::round(at.y)), col, ch);
        x += f->CalcTextSizeA(size, FLT_MAX, 0, ch).x + track;
    }
}
}  // namespace detail

// Where the card goes: the top-right corner. GDL's own HUD is the full-width band across the bottom of the screen
// (player panels + credits panel, the lowest ~21% of the picture), the multiplayer pop-ups take the top centre
// (600 px wide at 1x) and the boss bar runs along the top of the 4:3 picture from its left edge to ~78% of its
// width (measured on the Lich fight: 4:3 x 21..398 of 512, top ~11% of the height), so the card keeps right of all
// of them. In a narrow window (no room beside the boss bar) it drops just below the boss-bar zone, still
// right-aligned and far above the HUD band. The top-left corner is left to the stats overlay.
inline ImRect placement(ImVec2 view_pos, ImVec2 view_size, float s, float h) {
    const float margin = std::round(24 * s), want_w = std::round(600 * s);
    const float frame_w = std::min(view_size.x, view_size.y * 4.0f / 3.0f);
    const float cx = view_pos.x + view_size.x * 0.5f;
    const float guard = std::max(300.0f * s, frame_w * (398.0f / 512.0f - 0.5f)) + std::round(26 * s);
    const float right = view_pos.x + view_size.x - margin;
    float w = std::min(want_w, right - (cx + guard)), y = view_pos.y + margin;
    if (w < std::round(420 * s)) {
        w = std::min(want_w, view_size.x - 2 * margin);
        y = view_pos.y + std::round(view_size.y * 0.13f) + margin;
    }
    return ImRect(ImVec2(std::round(right - w), std::round(y)), ImVec2(std::round(right), std::round(y + h)));
}

// `ui_scale` is the menu scale setting; the card grows with the window (1080 lines = 1x).
inline void draw(ImDrawList *list, ImVec2 view_pos, ImVec2 view_size, float ui_scale, std::deque<Toast> &queue,
                 std::uint64_t now) {
    using namespace detail;
    while (!queue.empty() && queue.front().start && now >= queue.front().start + kShowMs) queue.pop_front();
    if (queue.empty() || view_size.x < 64 || view_size.y < 64) return;
    Toast &t = queue.front();
    if (!t.start) t.start = now;
    const auto *d = t.def;
    const float s = std::clamp(view_size.y / 1080.0f, 0.55f, 3.0f) * std::clamp(ui_scale, 0.75f, 2.0f);
    const float age = float(now - t.start), left = float(t.start + kShowMs - std::min(now, t.start + kShowMs));
    const float in = std::clamp(age / 520.0f, 0.0f, 1.0f), out = std::clamp(left / 520.0f, 0.0f, 1.0f);
    const float alpha = std::min(std::clamp(age / 160.0f, 0.0f, 1.0f), out);
    // Fonts and text layout first: the card is as tall as its (wrapped) description needs.
    ImFont *gothic = menu_theme::gothic_font(), *body = ui::font(ui::Font::Regular);
    const float width = placement(view_pos, view_size, s, 0).GetWidth();
    const float cut = std::round(16 * s), mr = std::round(44 * s);
    const float tx = std::round(cut + 10 * s + mr * 2.72f + 14 * s), text_w = width - tx - cut - std::round(6 * s);   // relative to a.x
    const float hsz = std::round(24 * s), tsz0 = std::round(46 * s), dsz = std::round(22 * s), dline = std::round(dsz * 1.1f);
    std::string lines[3];
    int line_count = 0;
    {
        // Word-wrap the description to three lines; the last is shortened with an ellipsis if it still runs over.
        const std::string text = d->description ? d->description : "";
        auto fits = [&](const std::string &t) { return body->CalcTextSizeA(dsz, FLT_MAX, 0, t.c_str()).x <= text_w; };
        size_t at = 0;
        while (at < text.size() && line_count < 3) {
            size_t best = std::string::npos, end = at;
            for (;;) {
                const size_t sp = text.find(' ', end);
                const size_t stop = sp == std::string::npos ? text.size() : sp;
                if (!fits(text.substr(at, stop - at))) break;
                best = stop;
                if (stop == text.size()) break;
                end = stop + 1;
            }
            if (best == std::string::npos || (line_count == 2 && best != text.size())) {
                std::string rest = text.substr(at);
                if (!fits(rest)) {
                    while (rest.size() > 3 && !fits(rest + "â¦")) rest.pop_back();
                    while (!rest.empty() && (rest.back() == ' ' || rest.back() == ',')) rest.pop_back();
                    rest += "â¦";
                }
                lines[line_count++] = rest;
                break;
            }
            lines[line_count++] = text.substr(at, best - at);
            at = best + 1;
        }
    }
    const float height = std::round(16 * s + hsz + 10 * s + tsz0 * 1.05f + float(std::max(1, line_count)) * dline + 16 * s);
    const ImRect place = placement(view_pos, view_size, s, height);
    const float slide = (1.0f - ease_out_back(in)) * (width * 0.55f) + (1.0f - out) * (1.0f - out) * (width * 0.6f);
    const ImVec2 a(std::round(place.Min.x + slide), place.Min.y), b(a.x + width, a.y + height);
    const float mid = (a.y + b.y) * 0.5f;
    const ImU32 tier = tier_colour(d->tier);
    const float land = std::clamp(1.0f - std::fabs(age - 620.0f) / 420.0f, 0.0f, 1.0f);   // arrival flash
    const float breathe = 0.5f + 0.5f * std::sin(age * 0.0042f);

    // Drop shadow and a tier-coloured aura that flares as the card lands.
    for (int i = 4; i >= 1; --i) {
        const float g = float(i) * 3.5f * s;
        slab_path(list, ImVec2(a.x - g * 0.4f, a.y + g * 0.5f), ImVec2(b.x + g * 0.4f, b.y + g * 1.2f), cut + g);
        list->PathFillConvex(IM_COL32(0, 0, 0, int(40 * alpha)));
    }
    for (int i = 5; i >= 1; --i) {
        const float g = float(i) * 2.6f * s;
        slab_path(list, ImVec2(a.x - g, a.y - g), ImVec2(b.x + g, b.y + g), cut + g * 0.6f);
        list->PathStroke(scaled(tier, 1.0f, alpha * (0.05f + 0.10f * land + 0.025f * breathe) * float(6 - i) / 5.0f), 2.6f * s, ImDrawFlags_Closed);
    }

    // Obsidian body: warm black at the top to near-black, with a blood-red ember glow behind the medallion.
    {
        const int first = list->VtxBuffer.Size;
        slab_path(list, a, b, cut);
        list->PathFillConvex(IM_COL32_WHITE);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, a, ImVec2(a.x, b.y),
                                                      IM_COL32(40, 22, 28, 255), IM_COL32(9, 6, 9, 255));
        set_alpha(list, first, 0.98f * alpha);
    }
    const ImVec2 mc(std::round(a.x + cut + std::round(10 * s) + mr), std::round(mid));
    list->PushClipRect(a + ImVec2(2 * s, 2 * s), b - ImVec2(2 * s, 2 * s), true);
    list->AddRectFilledMultiColor(a, ImVec2(a.x + width * 0.55f, b.y), IM_COL32(120, 16, 22, int(70 * alpha)), IM_COL32(0, 0, 0, 0),
                                  IM_COL32(0, 0, 0, 0), IM_COL32(120, 16, 22, int(70 * alpha)));
    for (int i = 6; i >= 1; --i)
        list->AddCircleFilled(mc, mr * (1.0f + 0.32f * float(i)), scaled(tier, 1.0f, alpha * (0.035f + 0.03f * land)), 48);
    // Slowly turning holy-light rays behind the medallion, brightest on arrival.
    {
        const float rot = age * 0.00035f, ray_len = height * 1.25f;
        const float ray_a = alpha * (0.07f + 0.20f * land + 0.03f * breathe);
        for (int i = 0; i < 14; ++i) {
            const float ang = rot + float(i) * 0.4487989f, hw = 0.075f;
            list->AddTriangleFilled(mc, ImVec2(mc.x + std::cos(ang - hw) * ray_len, mc.y + std::sin(ang - hw) * ray_len),
                                    ImVec2(mc.x + std::cos(ang + hw) * ray_len, mc.y + std::sin(ang + hw) * ray_len),
                                    scaled(tier, 1.1f, ray_a * ((i & 1) ? 0.55f : 1.0f)));
        }
    }
    // Faint carved tracery: a row of pointed gothic arches along the lower edge.
    {
        const float arch_w = std::round(26 * s), arch_h = std::round(22 * s), base = b.y - std::round(5 * s);
        const ImU32 ink = IM_COL32(255, 220, 190, int(12 * alpha));
        for (float x = a.x + width * 0.42f; x + arch_w < b.x - cut; x += arch_w) {
            list->PathLineTo(ImVec2(x, base));
            list->PathBezierQuadraticCurveTo(ImVec2(x, base - arch_h * 0.7f), ImVec2(x + arch_w * 0.5f, base - arch_h), 8);
            list->PathBezierQuadraticCurveTo(ImVec2(x + arch_w, base - arch_h * 0.7f), ImVec2(x + arch_w, base), 8);
            list->PathStroke(ink, std::max(1.0f, s));
        }
    }
    // Gold shimmer sweeping diagonally across once the card has settled.
    const float sweep = (age - 760.0f) / 1000.0f;
    if (sweep > 0.0f && sweep < 1.0f) {
        const float x = a.x - height + (width + 2 * height) * sweep, skew = height * 0.45f;
        for (int k = 0; k < 6; ++k) {
            const float w1 = float(k + 1) * 9 * s, f = 1.0f - float(k) / 6.0f;
            const ImU32 c = IM_COL32(255, 226, 160, int(40 * f * alpha));
            list->AddQuadFilled(ImVec2(x - w1 + skew, a.y), ImVec2(x + w1 + skew, a.y), ImVec2(x + w1 - skew, b.y), ImVec2(x - w1 - skew, b.y), c);
        }
    }
    // Time-left ember line along the bottom edge.
    {
        const float frac = std::clamp(left / float(kShowMs), 0.0f, 1.0f), y = b.y - std::round(4 * s);
        const float x0 = a.x + cut, x1 = x0 + (width - 2 * cut) * frac;
        list->AddRectFilledMultiColor(ImVec2(x0, y - s), ImVec2(x1, y + s), scaled(tier, 0.6f, alpha * 0.2f), scaled(tier, 1.0f, alpha * 0.85f),
                                      scaled(tier, 1.0f, alpha * 0.85f), scaled(tier, 0.6f, alpha * 0.2f));
        list->AddCircleFilled(ImVec2(x1, y), 2.2f * s, scaled(IM_COL32(255, 232, 180, 255), 1.0f, alpha), 10);
    }
    list->PopClipRect();

    // Frame: black bevel, tier-metal rim, inner pewter line, diamond studs on the cut corners, a spiked crest.
    slab_path(list, a, b, cut);
    list->PathStroke(IM_COL32(0, 0, 0, int(230 * alpha)), std::max(2.0f, 3.5f * s), ImDrawFlags_Closed);
    slab_path(list, a, b, cut);
    list->PathStroke(scaled(tier, 1.0f, alpha * 0.95f), std::max(1.0f, 1.8f * s), ImDrawFlags_Closed);
    slab_path(list, a + ImVec2(5 * s, 5 * s), b - ImVec2(5 * s, 5 * s), std::max(1.0f, cut - 3 * s));
    list->PathStroke(scaled(IM_COL32(150, 132, 128, 255), 1.0f, alpha * 0.45f), std::max(1.0f, s), ImDrawFlags_Closed);
    {
        const float o = cut * 0.5f, dr = std::round(5 * s);
        const ImU32 fill = scaled(tier, 1.0f, alpha), edge = IM_COL32(0, 0, 0, int(200 * alpha));
        diamond(list, ImVec2(a.x + o, a.y + o), dr, fill, edge); diamond(list, ImVec2(b.x - o, a.y + o), dr, fill, edge);
        diamond(list, ImVec2(a.x + o, b.y - o), dr, fill, edge); diamond(list, ImVec2(b.x - o, b.y - o), dr, fill, edge);
        const float cx = std::round((a.x + b.x) * 0.5f);
        list->AddTriangleFilled(ImVec2(cx - 10 * s, a.y + s), ImVec2(cx, a.y - 10 * s), ImVec2(cx + 10 * s, a.y + s), edge);
        list->AddTriangleFilled(ImVec2(cx - 6.5f * s, a.y), ImVec2(cx, a.y - 7 * s), ImVec2(cx + 6.5f * s, a.y), fill);
        diamond(list, ImVec2(cx, a.y + 2 * s), std::round(3.5f * s), fill, edge);
    }

    // Medallion set in a dark recess; it stamps down from larger, with a shockwave ring on impact.
    const float stamp = age < 620.0f ? 1.0f + 0.55f * std::pow(1.0f - std::clamp((age - 120.0f) / 500.0f, 0.0f, 1.0f), 2.0f) : 1.0f;
    list->AddCircleFilled(mc, mr * 1.16f, IM_COL32(4, 2, 4, int(235 * alpha)), 48);
    list->AddCircle(mc, mr * 1.16f, scaled(tier, 0.7f, alpha * 0.9f), 48, std::max(1.0f, 1.4f * s));
    for (int i = 0; i < 12; ++i) {   // runic ticks around the recess
        const float ang = float(i) * 0.5235988f - age * 0.0002f;
        const ImVec2 p0(mc.x + std::cos(ang) * mr * 1.24f, mc.y + std::sin(ang) * mr * 1.24f);
        const ImVec2 p1(mc.x + std::cos(ang) * mr * 1.36f, mc.y + std::sin(ang) * mr * 1.36f);
        list->AddLine(p0, p1, scaled(tier, 1.0f, alpha * 0.55f), std::max(1.0f, 1.3f * s));
    }
    if (age > 560.0f && age < 1300.0f) {
        const float k = (age - 560.0f) / 740.0f;
        list->AddCircle(mc, mr * (1.1f + 2.2f * k), scaled(tier, 1.2f, alpha * (1.0f - k) * 0.8f), 64, std::max(1.0f, 3.0f * s * (1.0f - k)));
    }
    medallion(list, mc, mr * stamp, d->tier, true, alpha * std::clamp((age - 80.0f) / 240.0f, 0.0f, 1.0f), 0.35f + 0.65f * land);

    // Embers drifting up out of the card for the first few seconds.
    if (age < 4200.0f) {
        for (std::uint32_t i = 0; i < 18; ++i) {
            const float delay = hash01(i * 3 + 1) * 1400.0f + 300.0f, life = 1400.0f + hash01(i * 3 + 2) * 1300.0f;
            const float e = (age - delay) / life;
            if (e <= 0.0f || e >= 1.0f) continue;
            const float x0 = a.x + width * (0.04f + 0.92f * hash01(i * 7 + 5));
            const float x = x0 + std::sin(e * 6.0f + float(i)) * 8.0f * s, y = b.y - e * (height * 1.15f + 40 * s);
            const float fade = std::sin(e * 3.14159f) * alpha, rr = (1.2f + 1.6f * hash01(i * 11 + 3)) * s;
            const ImU32 hot = (i % 3) ? IM_COL32(255, 150, 60, 255) : tier;
            list->AddCircleFilled(ImVec2(x, y), rr * 2.6f, scaled(hot, 1.0f, fade * 0.18f), 12);
            list->AddCircleFilled(ImVec2(x, y), rr, scaled(IM_COL32(255, 228, 170, 255), 1.0f, fade * 0.9f), 8);
        }
    }

    // Text: header row (gothic, tier colour) with the tier and points tag at its right, a rule, the title in
    // Grenze Gotisch, then the description in the menu's serif, wrapped to up to three lines.
    auto shadowed = [&](ImFont *f, float size, ImVec2 at, ImU32 col, const std::string &text) {
        list->AddText(f, size, ImVec2(std::round(at.x + s), std::round(at.y + s * 1.5f)), IM_COL32(0, 0, 0, int(230 * alpha)), text.c_str());
        list->AddText(f, size, ImVec2(std::round(at.x), std::round(at.y)), col, text.c_str());
        if (f == gothic) list->AddText(f, size, ImVec2(at.x + std::max(0.5f, 0.6f * s), at.y), col, text.c_str());   // faux bold
    };
    const float x0 = a.x + tx, x1 = x0 + text_w, hy = a.y + std::round(14 * s);
    // tier and points tag: "Heroic  25" in a pointed tag
    const std::string pts = std::to_string(d->points), tn = achievements::tier_name(d->tier);
    const float csz = std::round(21 * s), psz = std::round(27 * s);
    const float tn_w = gothic->CalcTextSizeA(csz, FLT_MAX, 0, tn.c_str()).x, pt_w = gothic->CalcTextSizeA(psz, FLT_MAX, 0, pts.c_str()).x;
    const float chip_h = std::round(32 * s), tip = std::round(chip_h * 0.5f), chip_w = std::round(tn_w + pt_w + 12 * s + tip * 1.8f);
    const ImVec2 ca(std::round(x1 - chip_w), std::round(hy + hsz * 0.55f - chip_h * 0.5f)), cb(ca.x + chip_w, ca.y + chip_h);
    auto chip = [&]() {
        list->PathLineTo(ImVec2(ca.x, ca.y + tip)); list->PathLineTo(ImVec2(ca.x + tip * 0.6f, ca.y));
        list->PathLineTo(ImVec2(cb.x - tip * 0.6f, ca.y)); list->PathLineTo(ImVec2(cb.x, ca.y + tip));
        list->PathLineTo(ImVec2(cb.x - tip * 0.6f, cb.y)); list->PathLineTo(ImVec2(ca.x + tip * 0.6f, cb.y));
    };
    {
        const int first = list->VtxBuffer.Size;
        chip(); list->PathFillConvex(IM_COL32_WHITE);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, ca, ImVec2(ca.x, cb.y), scaled(tier, 0.45f, 1.0f), scaled(tier, 0.14f, 1.0f));
        set_alpha(list, first, 0.96f * alpha);
        chip(); list->PathStroke(scaled(tier, 1.05f, alpha), std::max(1.0f, 1.5f * s), ImDrawFlags_Closed);
        shadowed(gothic, csz, ImVec2(ca.x + tip * 0.9f, ca.y + (chip_h - csz) * 0.5f - s), scaled(IM_COL32(236, 222, 200, 255), 1.0f, alpha * 0.92f), tn);
        shadowed(gothic, psz, ImVec2(cb.x - tip * 0.9f - pt_w, ca.y + (chip_h - psz) * 0.5f - s), scaled(IM_COL32(255, 246, 224, 255), 1.0f, alpha), pts);
    }
    // header
    shadowed(gothic, hsz, ImVec2(x0, hy), scaled(tier, 1.1f, alpha), "Achievement Unlocked");
    {
        const float ry = std::round(hy + hsz + 6 * s), th = std::max(1.0f, std::round(s)), gx = std::round(x0 + text_w * 0.5f);
        const ImU32 on = scaled(tier, 0.9f, alpha * 0.75f), off = scaled(tier, 0.9f, 0.0f);
        list->AddRectFilledMultiColor(ImVec2(x0, ry), ImVec2(gx - 6 * s, ry + th), off, on, on, off);
        list->AddRectFilledMultiColor(ImVec2(gx + 6 * s, ry), ImVec2(x1, ry + th), on, off, off, on);
        diamond(list, ImVec2(gx, ry + th * 0.5f), std::round(3.5f * s), on, 0);
    }
    // title: shrinks to fit (down to 65%) before it is shortened, baseline kept
    const float tw = gothic->CalcTextSizeA(tsz0, FLT_MAX, 0, d->title ? d->title : "").x;
    const float tsz = std::round(tw > text_w ? std::max(tsz0 * 0.65f, tsz0 * text_w / tw) : tsz0);
    const float ty = a.y + std::round(16 * s + hsz + 8 * s) + (tsz0 - tsz) * 0.75f;
    std::string tt = d->title ? d->title : "";
    while (tt.size() > 3 && gothic->CalcTextSizeA(tsz, FLT_MAX, 0, tt.c_str()).x > text_w) tt = tt.substr(0, tt.size() - 4) + "...";
    if (land > 0.0f)
        for (int i = 0; i < 4; ++i) {
            const ImVec2 o(std::cos(float(i) * 1.5708f) * 2 * s, std::sin(float(i) * 1.5708f) * 2 * s);
            list->AddText(gothic, tsz, ImVec2(std::round(x0 + o.x), std::round(ty + o.y)), scaled(tier, 1.0f, alpha * 0.22f * land), tt.c_str());
        }
    shadowed(gothic, tsz, ImVec2(x0, ty), scaled(IM_COL32(252, 238, 212, 255), 1.0f, alpha), tt);
    // description
    const float dy = a.y + std::round(16 * s + hsz + 10 * s + tsz0 * 1.05f);
    for (int i = 0; i < line_count; ++i)
        shadowed(body, dsz, ImVec2(x0, dy + float(i) * dline), scaled(IM_COL32(214, 200, 186, 255), 1.0f, alpha * 0.97f), lines[i]);
    // More unlocks waiting: a small "+N" tag hanging under the card.
    if (queue.size() > 1) {
        const std::string more = "+" + std::to_string(queue.size() - 1);
        const float msz = std::round(21 * s);
        ImFont *head = gothic;
        const ImVec2 me = head->CalcTextSizeA(msz, FLT_MAX, 0, more.c_str());
        const ImVec2 mp(std::round(b.x - cut - me.x - 4 * s), std::round(b.y + 6 * s));
        list->AddRectFilled(mp - ImVec2(6 * s, 2 * s), mp + me + ImVec2(6 * s, 2 * s), IM_COL32(10, 6, 9, int(220 * alpha)), 3 * s);
        list->AddRect(mp - ImVec2(6 * s, 2 * s), mp + me + ImVec2(6 * s, 2 * s), scaled(tier, 0.8f, alpha * 0.8f), 3 * s, std::max(1.0f, s));
        list->AddText(head, msz, mp, scaled(tier, 1.0f, alpha), more.c_str());
    }
}

}  // namespace gdl::achievement_toasts
