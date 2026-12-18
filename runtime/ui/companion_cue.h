#pragma once
// A single short acknowledgment from the party. Times are UI-thread SDL ticks.
#include "imgui.h"
#include "ui_gdl.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>

namespace gdl {

struct CompanionCue {
    unsigned seats = 0;
    bool victory = false;
    bool directed_order = false;
    std::uint64_t start = 0;

    void signal(unsigned rally_mask, unsigned victory_mask, std::uint64_t now, bool directed = false) {
        const bool won = (victory_mask & 15u) != 0;
        const unsigned responders = (won ? victory_mask : rally_mask) & 15u;
        if (!responders) return;
        // A changed order replaces the cue immediately. Repeated replies share
        // a fade and cooldown, and a win still takes priority over either call.
        if (seats && now >= start && now - start < 1800 && (victory || (!won && directed_order == directed))) {
            if (won == victory && now - start < 150) seats |= responders;
            return;
        }
        seats = responders;
        victory = won;
        directed_order = !won && directed;
        start = now;
    }
    std::uint64_t duration() const { return victory ? 850 : 1050; }
    bool active(std::uint64_t now) const { return seats && now >= start && now - start < duration(); }

    void draw(ImDrawList *list, ImVec2 pos, ImVec2 size, unsigned opacity, std::uint64_t now) const {
        if (!active(now) || !list || !opacity || size.x < 160 || size.y < 120) return;
        const float age = float(now - start);
        const float fade = std::min({1.0f, age / 90.0f, (float(duration()) - age) / 300.0f});
        const float alpha = fade * float(std::min(opacity, 100u)) * 0.01f;
        if (alpha <= 0.0f) return;
        const float scale = std::clamp(std::min(size.y / 1080.0f, size.x / 640.0f), 0.6f, 3.0f);
        // Just above the arcade HUD. Diamonds use the same seat colours as the split HUD.
        const float cx = std::round(pos.x + size.x * 0.5f), cy = std::round(pos.y + size.y * 0.73f);
        const int count = __builtin_popcount(seats);
        const float spread = 1.0f - std::min(age / 300.0f, 1.0f);
        const float gap = (16.0f + (victory ? 0.0f : 10.0f * spread * spread)) * scale;
        const float markers = gap * (count - 1) + 12.0f * scale;
        float left = cx - markers * 0.5f;
        if (!victory) {
            ImFont *font = ui::font(ui::Font::Semibold);
            if (!font) font = ImGui::GetFont();
            const char *text = directed_order ? "On it" : "Regrouping";
            const float px = std::round(22.0f * scale);
            const ImVec2 ext = font->CalcTextSizeA(px, FLT_MAX, 0.0f, text);
            left -= (ext.x + 10.0f * scale) * 0.5f;
            const float half_width = cx - left + 12.0f * scale;
            list->AddRectFilled({cx - half_width, cy - 17 * scale}, {cx + half_width, cy + 17 * scale},
                                IM_COL32(9, 8, 12, int(172 * alpha)), 8 * scale);
            list->AddText(font, px, {std::round(left + markers + 10 * scale), std::round(cy - ext.y * 0.5f)},
                          IM_COL32(255, 237, 198, int(255 * alpha)), text);
        }
        const ImU32 colours[] = {IM_COL32(246, 206, 70, 0), IM_COL32(92, 140, 236, 0),
                                 IM_COL32(228, 72, 58, 0), IM_COL32(86, 190, 100, 0)};
        float x = left + 6 * scale;
        for (int p = 0; p < 4; ++p) if (seats & (1u << p)) {
            const float r = 6 * scale;
            if (victory) {
                const float t = age / float(duration());
                list->AddCircle({x, cy}, r * (1.2f + 2.6f * t), IM_COL32(255, 214, 112, int(224 * alpha * (1 - t))),
                                24, std::max(1.0f, 2 * scale));
            }
            list->AddQuadFilled({x, cy - r}, {x + r, cy}, {x, cy + r}, {x - r, cy},
                                colours[p] | IM_COL32(0, 0, 0, int(255 * alpha)));
            list->AddQuad({x, cy - r}, {x + r, cy}, {x, cy + r}, {x - r, cy},
                          IM_COL32(255, 237, 198, int(180 * alpha)), std::max(1.0f, scale));
            x += gap;
        }
    }
};

} // namespace gdl
