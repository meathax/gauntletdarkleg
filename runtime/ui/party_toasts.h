#pragma once
// In-game multiplayer pop-ups: a player joined, dropped in, left or lost connection, the host
// changed, or a party message. Large cards slide in at the top centre of the screen over the
// game, in the colour of the player's arcade slot (1 yellow, 2 blue, 3 red, 4 green), with the
// player's name, and fade out after a few seconds. Drawn on the foreground list, so they show
// over the game, the pause menu and the host screens alike.
//
// Header-only: the platform feeds it from MultiplayerService notifications and
// gdl_pc_menu_capture (GDL_CAPTURE_TOASTS=1) draws samples for headless pictures.
#include "imgui.h"
#include "menu_theme.h"
#include "ui.h"
#include "ui_gdl.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace gdl::party_toasts {

enum class Kind { Info, Joined, DroppedIn, Left, LostConnection, Host, Warning, Recovered,
                  SaveFailed, SaveRestored, PadLost, PadRestored };

struct Toast {
    Kind kind = Kind::Info;
    std::string name;   // the player's name; empty for party messages
    std::string text;   // full sentence (party messages, and the fallback)
    int player = -1;    // arcade slot 0..3, -1 when unknown
    std::uint64_t start = 0, expires = 0; // milliseconds
};

inline constexpr std::uint64_t kPlayerMs = 5500, kMessageMs = 4500;
inline constexpr std::size_t kMaxShown = 4;

inline ImU32 slot_color(int player, int alpha = 255) {
    switch (player) {
    case 0: return IM_COL32(240, 200, 56, alpha);  // yellow (the game's own order: CS_HUD_TEXT_COLOURS, hero_roster.cpp)
    case 1: return IM_COL32(64, 128, 236, alpha);  // blue
    case 2: return IM_COL32(226, 64, 52, alpha);   // red
    case 3: return IM_COL32(72, 190, 90, alpha);   // green
    default: return IM_COL32(224, 178, 82, alpha); // torch gold
    }
}
inline const char *slot_color_name(int player) {
    static const char *names[] = {"Yellow", "Blue", "Red", "Green"};
    return player >= 0 && player < 4 ? names[player] : "";
}
inline const char *headline(Kind kind) {
    switch (kind) {
    case Kind::Joined: return "PLAYER JOINED";
    case Kind::DroppedIn: return "PLAYER DROPPED IN";
    case Kind::Left: return "PLAYER LEFT";
    case Kind::LostConnection: return "CONNECTION LOST";
    case Kind::Host: return "NEW HOST";
    case Kind::Warning: return "MULTIPLAYER";
    case Kind::Recovered: return "CONNECTION RECOVERED";
    case Kind::SaveFailed: case Kind::SaveRestored: return "SAVE DATA";
    case Kind::PadLost: case Kind::PadRestored: return "CONTROLLER";
    default: return "MULTIPLAYER";
    }
}
inline const char *action(Kind kind) {
    switch (kind) {
    case Kind::Joined: return "joined the party";
    case Kind::DroppedIn: return "dropped into the game";
    case Kind::Left: return "left the party";
    case Kind::LostConnection: return "lost connection";
    case Kind::Host: return "is now the host";
    default: return "";
    }
}
inline bool about_player(const Toast &toast) {
    return !toast.name.empty() && toast.kind != Kind::Info && toast.kind != Kind::Warning &&
           toast.kind != Kind::Recovered;
}
// Headline colour: arrivals green, departures red, everything else gold.
inline ImU32 headline_color(Kind kind, int alpha) {
    switch (kind) {
    case Kind::SaveRestored: case Kind::PadRestored:
    case Kind::Joined: case Kind::DroppedIn: case Kind::Recovered: return IM_COL32(132, 220, 120, alpha);
    case Kind::SaveFailed: case Kind::PadLost:
    case Kind::Left: case Kind::LostConnection: case Kind::Warning: return IM_COL32(240, 104, 84, alpha);
    default: return IM_COL32(244, 190, 78, alpha);
    }
}

inline void push(std::vector<Toast> &toasts, Toast toast, std::uint64_t now) {
    toast.start = now;
    toast.expires = now + (about_player(toast) ? kPlayerMs : kMessageMs);
    toasts.push_back(std::move(toast));
    // Keep the newest few; older cards leave early rather than pile up.
    while (toasts.size() > kMaxShown) toasts.erase(toasts.begin());
}
inline void expire(std::vector<Toast> &toasts, std::uint64_t now) {
    toasts.erase(std::remove_if(toasts.begin(), toasts.end(),
                                [&](const Toast &t) { return now >= t.expires; }),
                 toasts.end());
}

namespace detail {
inline float ease_out_back(float t) {
    const float c1 = 1.4f, c3 = c1 + 1.0f, u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}
inline ImU32 with_alpha(ImU32 color, float alpha) {
    const float a = float((color >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(alpha, 0.0f, 1.0f);
    return (color & ~IM_COL32_A_MASK) | (ImU32(a + 0.5f) << IM_COL32_A_SHIFT);
}
// Text shrunk to fit `width` with an ellipsis.
inline std::string fit(ImFont *font, float size, const std::string &text, float width) {
    if (font->CalcTextSizeA(size, FLT_MAX, 0, text.c_str()).x <= width) return text;
    std::string cut = text;
    while (!cut.empty()) {
        cut.pop_back();
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80) cut.pop_back();
        if (font->CalcTextSizeA(size, FLT_MAX, 0, (cut + "...").c_str()).x <= width) return cut + "...";
    }
    return "...";
}
inline void shadowed(ImDrawList *list, ImFont *font, float size, ImVec2 at, ImU32 color, const std::string &text, float alpha) {
    const float off = std::max(1.0f, std::round(size * 0.06f));
    list->AddText(font, size, ImVec2(std::round(at.x) + off, std::round(at.y) + off),
                  IM_COL32(0, 0, 0, int(200 * alpha)), text.c_str());
    list->AddText(font, size, ImVec2(std::round(at.x), std::round(at.y)), color, text.c_str());
}
} // namespace detail

// `ui_scale` is the menu's scale setting; the cards also grow with the window (1080 lines = 1x).
inline void draw(ImDrawList *list, ImVec2 view_pos, ImVec2 view_size, float ui_scale,
                 const std::vector<Toast> &toasts, std::uint64_t now) {
    if (toasts.empty() || view_size.x < 64 || view_size.y < 64) return;
    using namespace detail;
    const float s = std::clamp(view_size.y / 1080.0f, 0.55f, 3.0f) * std::clamp(ui_scale, 0.75f, 2.0f);
    const float width = std::min(std::round(600 * s), view_size.x - std::round(32 * s));
    const float cx = view_pos.x + view_size.x * 0.5f;
    float y = view_pos.y + std::round(28 * s);
    ImFont *title = menu_theme::gothic_font();
    ImFont *body = ui::font(ui::Font::Semibold);
    ImFont *detail_font = ui::font(ui::Font::Regular);
    for (auto it = toasts.rbegin(); it != toasts.rend(); ++it) { // newest on top
        const Toast &toast = *it;
        if (now >= toast.expires) continue;
        const float age = float(now - std::min(now, toast.start));
        const float left = float(toast.expires - now);
        const float in = std::clamp(age / 320.0f, 0.0f, 1.0f);
        const float out = std::clamp(left / 450.0f, 0.0f, 1.0f);
        const float alpha = std::min(std::clamp(age / 180.0f, 0.0f, 1.0f), out);
        const float slide = (1.0f - ease_out_back(in)) * -60.0f * s + (1.0f - out) * -24.0f * s;
        const bool person = about_player(toast);
        const float height = std::round((person ? 118 : 84) * s);
        const ImVec2 a(std::round(cx - width * 0.5f), std::round(y + slide));
        const ImVec2 b(a.x + width, a.y + height);
        const float r = std::round(10 * s);
        const ImU32 accent = slot_color(person ? toast.player : -1);

        // Slate and pewter match the achievement notification and bottom panel rail.
        for (int i = 3; i >= 1; --i) {
            const float g = float(i) * 4 * s;
            list->AddRectFilled(a + ImVec2(-g * 0.5f, g * 0.2f), b + ImVec2(g * 0.5f, g),
                                IM_COL32(0, 0, 0, int(38 * alpha)), r + g);
        }
        const int first = list->VtxBuffer.Size;
        list->AddRectFilled(a, b, IM_COL32_WHITE, r);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, a, b,
                                                      IM_COL32(49, 54, 67, 255), IM_COL32(15, 17, 25, 255));
        for (int v = first; v < list->VtxBuffer.Size; ++v) {
            ImU32 &colour = list->VtxBuffer[v].col;
            const ImU32 opacity = ImU32(float(colour >> IM_COL32_A_SHIFT) * 0.98f * alpha);
            colour = (colour & ~IM_COL32_A_MASK) | (opacity << IM_COL32_A_SHIFT);
        }
        const float glow_w = std::round(width * 0.45f);
        list->AddRectFilledMultiColor(a + ImVec2(r * 0.5f, 3 * s), ImVec2(a.x + glow_w, b.y - 3 * s),
                                      with_alpha(accent, 0.14f * alpha), IM_COL32(0, 0, 0, 0),
                                      IM_COL32(0, 0, 0, 0), with_alpha(accent, 0.14f * alpha));
        list->AddRect(a, b, IM_COL32(7, 8, 12, int(255 * alpha)), r, std::max(2.0f, 5 * s));
        list->AddRect(a, b, IM_COL32(150, 162, 173, int(230 * alpha)), r, std::max(1.0f, 2 * s));
        list->AddRect(a + ImVec2(3 * s, 3 * s), b - ImVec2(3 * s, 3 * s), IM_COL32(96, 103, 115, int(200 * alpha)),
                      std::max(0.0f, r - 3 * s), std::max(1.0f, s));

        // Badge: the player's slot number in a ring of their colour (a gold gem for party messages).
        const float badge_r = std::round((person ? 38 : 26) * s);
        const ImVec2 badge(a.x + std::round(22 * s) + badge_r, (a.y + b.y) * 0.5f);
        if (person && toast.player >= 0 && toast.player < 4) {
            const float pulse = toast.kind == Kind::Joined || toast.kind == Kind::DroppedIn
                                    ? 0.5f + 0.5f * std::sin(age / 1000.0f * 6.0f) : 0.0f;
            list->AddCircleFilled(badge, badge_r + (5 + 4 * pulse) * s, with_alpha(accent, (0.18f + 0.12f * pulse) * alpha));
            list->AddCircleFilled(badge, badge_r, with_alpha(slot_color(toast.player), alpha));
            list->AddCircleFilled(badge, badge_r - std::round(5 * s), IM_COL32(26, 18, 32, int(245 * alpha)));
            list->AddCircle(badge, badge_r, IM_COL32(255, 236, 200, int(120 * alpha)), 0, std::max(1.0f, 1.5f * s));
            const std::string label = "P" + std::to_string(toast.player + 1);
            const float size = std::round(30 * s);
            const ImVec2 ext = title->CalcTextSizeA(size, FLT_MAX, 0, label.c_str());
            shadowed(list, title, size, badge - ext * 0.5f, with_alpha(slot_color(toast.player), alpha), label, alpha);
        } else {
            menu_theme::gem(list, badge, badge_r * 0.8f, with_alpha(headline_color(toast.kind, 255), alpha));
        }

        const float tx = badge.x + badge_r + std::round(22 * s);
        const float tw = b.x - tx - std::round(20 * s);
        const float head_size = std::round(22 * s);
        shadowed(list, title, head_size, ImVec2(tx, a.y + std::round((person ? 14 : 12) * s)),
                 headline_color(toast.kind, int(255 * alpha)), fit(title, head_size, headline(toast.kind), tw), alpha);
        if (person) {
            const float name_size = std::round(36 * s);
            const std::string name = fit(body, name_size, toast.name, tw);
            const ImVec2 name_at(tx, a.y + std::round(40 * s));
            shadowed(list, body, name_size, name_at, IM_COL32(248, 239, 220, int(255 * alpha)), name, alpha);
            std::string detail = action(toast.kind);
            if (toast.player >= 0 && toast.player < 4)
                detail = "Player " + std::to_string(toast.player + 1) + " (" + slot_color_name(toast.player) + ")  -  " + detail;
            const float detail_size = std::round(17 * s);
            shadowed(list, detail_font, detail_size, ImVec2(tx, a.y + std::round(84 * s)),
                     IM_COL32(196, 182, 160, int(255 * alpha)), fit(detail_font, detail_size, detail, tw), alpha);
        } else {
            const float text_size = std::round(22 * s);
            shadowed(list, body, text_size, ImVec2(tx, a.y + std::round(42 * s)),
                     IM_COL32(248, 239, 220, int(255 * alpha)), fit(body, text_size, toast.text, tw), alpha);
        }

        // Time left, as a thin bar along the bottom edge.
        const float total = float(toast.expires - toast.start);
        const float remain = total > 0 ? std::clamp(left / total, 0.0f, 1.0f) : 0.0f;
        const float bar_y = b.y - std::round(5 * s);
        list->AddRectFilled(ImVec2(a.x + r, bar_y), ImVec2(a.x + r + (width - 2 * r) * remain, bar_y + std::max(1.0f, std::round(2 * s))),
                            with_alpha(accent, 0.75f * alpha));

        y += height + std::round(14 * s);
        y -= (1.0f - out) * (height + 14 * s); // the stack closes up as a card leaves
    }
}

} // namespace gdl::party_toasts
