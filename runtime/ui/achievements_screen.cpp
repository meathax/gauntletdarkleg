#include "achievements_screen.h"
#include "achievement_toasts.h"
#include "achievements/achievements.h"
#include "layout.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "ui.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <string>

namespace gdl {
namespace theme = menu_theme;
namespace ach = achievements;

namespace {
constexpr const char *kTabs[] = {"All", "Quick", "Seasoned", "Heroic", "Legendary"};
std::string thousands(uint64_t v) {
    std::string s = std::to_string(v);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return s;
}
std::string date_of(int64_t when) {
    if (when <= 0) return {};
    const std::time_t t = std::time_t(when);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%d %b %Y", &tm);
    return buf;
}
}  // namespace

bool AchievementsScreen::process_event(const SDL_Event &event) {
    auto step = [&](int dir) { tab_ = (tab_ + dir + 5) % 5; target_ = 0; };
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch (SDL_GamepadButton(event.gbutton.button)) {
        case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_START: case SDL_GAMEPAD_BUTTON_BACK: done_ = true; break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: case SDL_GAMEPAD_BUTTON_DPAD_LEFT: step(-1); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: step(1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: target_ -= row_h_; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: target_ += row_h_; break;
        default: break;
        }
        return true;
    }
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY || event.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTY) {
            if (event.gaxis.value > 20000) target_ += row_h_ * 0.25f;
            else if (event.gaxis.value < -20000) target_ -= row_h_ * 0.25f;
        }
        return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
        switch (event.key.scancode) {
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: done_ = true; break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_Q: step(-1); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_E: case SDL_SCANCODE_TAB: step(1); break;
        case SDL_SCANCODE_UP: target_ -= row_h_; break;
        case SDL_SCANCODE_DOWN: target_ += row_h_; break;
        case SDL_SCANCODE_PAGEUP: target_ -= row_h_ * 3; break;
        case SDL_SCANCODE_PAGEDOWN: target_ += row_h_ * 3; break;
        case SDL_SCANCODE_HOME: target_ = 0; break;
        case SDL_SCANCODE_END: target_ = max_scroll_; break;
        default: break;
        }
        return true;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL) { target_ -= event.wheel.y * row_h_ * 0.6f; return true; }
    return event.type == SDL_EVENT_GAMEPAD_BUTTON_UP || event.type == SDL_EVENT_KEY_UP;
}

void AchievementsScreen::draw(float ui_scale) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    namespace L = ui_layout;
    theme::ensure_loaded(pc_menu_host_info().disk_image);
    theme::apply();
    ui::set_dark(true);
    const float s = L::scale_for(display, ui_scale);
    ui::apply_style(s);
    ui::begin_frame(ImGui::GetIO().DeltaTime);
    const auto &c = ui::palette();
    L::begin("achievements", display);
    ImDrawList *list = ImGui::GetForegroundDrawList();
    L::backdrop(ImGui::GetBackgroundDrawList(), display, 232);
    const L::Frame f = L::make_frame(display, s, 136, 40);
    const ImRect head = L::column(f.header, 1120, s), body = L::column(f.body, 1120, s), foot = L::column(f.footer, 1120, s);
    L::region("header", head); L::region("body", body); L::region("footer", foot);
    const ach::Snapshot snap = ach::tracker().snapshot();
    const float cx = std::round((head.Min.x + head.Max.x) * 0.5f);

    // ---- Header: the heading, one line of totals over a gold bar, the tier filter.
    {
        const ImVec2 e = L::heading(list, "header", "title", cx, head.Min.y, "Achievements", std::round(40 * s), head.GetWidth() * 0.6f);
        float y = head.Min.y + e.y + std::round(6 * s);
        const std::string line = std::to_string(snap.unlocked) + " / " + std::to_string(snap.entries.size()) + " unlocked   \xC2\xB7   " +
                                 thousands(snap.points) + " / " + thousands(snap.total_points) + " points";
        const ImVec2 te = ui::text_size(line.c_str(), ui::Font::Semibold, ui::size::kBody);
        L::text(list, "header", "totals", ImVec2(cx - te.x * 0.5f, y), line, ui::Font::Semibold, ui::size::kBody, c.secondary, head.GetWidth());
        y += te.y + std::round(8 * s);
        const float bw = std::min(head.GetWidth(), std::round(440 * s)), bh = std::round(5 * s);
        const ImVec2 ba(std::round(cx - bw * 0.5f), y), bb(ba.x + bw, y + bh);
        list->AddRectFilled(ba, bb, IM_COL32(30, 22, 20, 255), bh * 0.5f);
        list->AddRect(ba - ImVec2(1, 1), bb + ImVec2(1, 1), IM_COL32(90, 68, 44, 200), bh * 0.5f);
        const float frac = snap.total_points ? float(snap.points) / float(snap.total_points) : 0.0f;
        if (frac > 0) list->AddRectFilledMultiColor(ba, ImVec2(ba.x + bw * frac, bb.y), IM_COL32(176, 110, 40, 255), IM_COL32(250, 206, 96, 255),
                                                    IM_COL32(250, 206, 96, 255), IM_COL32(176, 110, 40, 255));
        theme::gem(list, ImVec2(ba.x - std::round(8 * s), ba.y + bh * 0.5f), std::round(4 * s), IM_COL32(222, 172, 74, 220));
        theme::gem(list, ImVec2(bb.x + std::round(8 * s), ba.y + bh * 0.5f), std::round(4 * s), IM_COL32(222, 172, 74, 220));
        y = bb.y + std::round(14 * s);
        if (!snap.tracking) {
            const std::string why = "Not recording: " + (snap.paused_reason.empty() ? std::string("tracking is paused") : snap.paused_reason);
            const ImVec2 we = ui::text_size(why.c_str(), ui::Font::Regular, ui::size::kDetail);
            L::text(list, "header", "paused", ImVec2(cx - we.x * 0.5f, y), why, ui::Font::Regular, ui::size::kDetail, c.danger, head.GetWidth());
            y += we.y + std::round(8 * s);
        }
        // Tier filter: one segmented bar; the open tier lit in its own colour.
        const float th = std::round(36 * s), pad = std::round(18 * s);
        float widths[5], tw = 0;
        for (int i = 0; i < 5; ++i) { widths[i] = ui::text_size(kTabs[i], ui::Font::Semibold, ui::size::kLead).x + 2 * pad; tw += widths[i]; }
        const ImRect seg(ImVec2(std::round(cx - tw * 0.5f) - std::round(4 * s), y), ImVec2(std::round(cx + tw * 0.5f) + std::round(4 * s), y + th));
        list->AddRectFilled(seg.Min, seg.Max, IM_COL32(12, 9, 10, 230), th * 0.5f);
        list->AddRect(seg.Min, seg.Max, ui::fade(c.separator, 0.9f), th * 0.5f, std::max(1.0f, s));
        float x = seg.Min.x + std::round(4 * s);
        for (int i = 0; i < 5; ++i) {
            const ImRect r(ImVec2(x, y + std::round(4 * s)), ImVec2(x + widths[i], y + th - std::round(4 * s)));
            const bool on = tab_ == i;
            const ImU32 col = i ? achievement_toasts::tier_colour(ach::Tier(i - 1)) : IM_COL32(232, 180, 80, 255);
            if (on) {
                list->AddRectFilledMultiColor(r.Min, r.Max, achievement_toasts::scaled(col, 0.42f, 1.0f), achievement_toasts::scaled(col, 0.42f, 1.0f),
                                              achievement_toasts::scaled(col, 0.22f, 1.0f), achievement_toasts::scaled(col, 0.22f, 1.0f));
                list->AddRect(r.Min, r.Max, col, r.GetHeight() * 0.5f, std::max(1.0f, 1.2f * s));
            }
            const ImVec2 e2 = ui::text_size(kTabs[i], ui::Font::Semibold, ui::size::kLead);
            L::text(list, "header", std::string("tab:") + kTabs[i], ImVec2(r.Min.x + pad, r.Min.y + std::round((r.GetHeight() - e2.y) * 0.5f)), kTabs[i],
                    ui::Font::Semibold, ui::size::kLead, on ? IM_COL32(255, 244, 222, 255) : c.secondary, widths[i]);
            if (ImGui::IsMouseHoveringRect(r.Min, r.Max) && ImGui::IsMouseClicked(0)) { tab_ = i; target_ = 0; }
            x += widths[i];
        }
    }

    // ---- Body: two columns of cards, won first (newest first), then the rest.
    std::vector<const ach::Entry *> shown;
    for (const auto &e : snap.entries)
        if (tab_ == 0 || int(e.def->tier) == tab_ - 1) shown.push_back(&e);
    std::stable_sort(shown.begin(), shown.end(), [](const ach::Entry *a, const ach::Entry *b) {
        if (a->unlocked != b->unlocked) return a->unlocked;
        if (a->unlocked) return a->unlocked_at > b->unlocked_at;
        return false;
    });
    const float gap = std::round(14 * s);
    const bool two = body.GetWidth() >= 760 * s;
    const int cols = two ? 2 : 1;
    const float card_w = std::floor((body.GetWidth() - gap * float(cols - 1)) / float(cols)), card_h = std::round(96 * s);
    row_h_ = card_h + gap;
    const int rows = (int(shown.size()) + cols - 1) / cols;
    max_scroll_ = std::max(0.0f, float(rows) * row_h_ - gap - body.GetHeight());
    target_ = std::clamp(target_, 0.0f, max_scroll_);
    scroll_ += (target_ - scroll_) * std::min(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
    if (std::fabs(target_ - scroll_) < 0.5f) scroll_ = target_;
    list->PushClipRect(body.Min, body.Max, true);
    for (size_t i = 0; i < shown.size(); ++i) {
        const ach::Entry &e = *shown[i];
        const ach::Definition &d = *e.def;
        const int col = int(i) % cols, row = int(i) / cols;
        const ImVec2 a(std::round(body.Min.x + col * (card_w + gap)), std::round(body.Min.y + row * row_h_ - scroll_));
        const ImVec2 b(a.x + card_w, a.y + card_h);
        if (a.y < body.Min.y - 0.5f || b.y > body.Max.y + 0.5f) continue;   // only whole cards (the list edge fades)
        const ImU32 tier = achievement_toasts::tier_colour(d.tier);
        theme::stone_panel(list, a, b, 6 * s, e.unlocked, e.unlocked ? 0.97f : 0.9f);
        if (e.unlocked) {
            // Won: the tier's colour glows in from the left and edges the card.
            list->AddRectFilledMultiColor(a, ImVec2(a.x + card_w * 0.45f, b.y), achievement_toasts::scaled(tier, 0.16f, 1.0f), IM_COL32(0, 0, 0, 0),
                                          IM_COL32(0, 0, 0, 0), achievement_toasts::scaled(tier, 0.16f, 1.0f));
            list->AddRect(a, b, achievement_toasts::scaled(tier, 0.9f, 0.8f), 6 * s, std::max(1.0f, 1.4f * s));
        }
        const float r = std::round(30 * s);
        achievement_toasts::medallion(list, ImVec2(a.x + std::round(16 * s) + r, a.y + card_h * 0.5f), r, d.tier, e.unlocked, e.unlocked ? 1.0f : 0.75f,
                                      e.unlocked ? 0.35f : 0.0f);
        const float tx = a.x + 2 * r + std::round(30 * s);
        const std::string id = std::string("card:") + d.key;
        // Points: a gem in the tier's colour and the number, top right.
        const std::string pts = std::to_string(d.points);
        const ImVec2 pe = ui::text_size(pts.c_str(), ui::Font::Semibold, ui::size::kLead);
        const float px_ = b.x - pe.x - std::round(16 * s);
        L::text(list, "body", id + ":pts", ImVec2(px_, a.y + std::round(12 * s)), pts, ui::Font::Semibold, ui::size::kLead, e.unlocked ? tier : c.tertiary, pe.x + 2);
        theme::gem(list, ImVec2(px_ - std::round(10 * s), a.y + std::round(12 * s) + pe.y * 0.5f), std::round(4.5f * s), e.unlocked ? tier : ui::fade(c.tertiary, 0.8f));
        const float room = px_ - tx - std::round(24 * s);
        float y = a.y + std::round(12 * s);
        const ImVec2 te = ui::text_size(d.title, ui::Font::Semibold, ui::size::kLead + 1);
        L::text(list, "body", id + ":title", ImVec2(tx, y), d.title, ui::Font::Semibold, ui::size::kLead + 1, e.unlocked ? c.text : ui::fade(c.text, 0.82f), room);
        y += te.y + std::round(4 * s);
        L::text(list, "body", id + ":desc", ImVec2(tx, y), d.description, ui::Font::Regular, ui::size::kBody, c.secondary, b.x - tx - std::round(16 * s));
        // Bottom line: the date it was won, or progress towards a count. Nothing for a one-off still to win.
        const float by = b.y - std::round(20 * s);
        if (e.unlocked) {
            const std::string when = "Unlocked " + date_of(e.unlocked_at);
            L::text(list, "body", id + ":when", ImVec2(tx, by - std::round(6 * s)), when, ui::Font::Regular, ui::size::kDetail,
                    achievement_toasts::scaled(tier, 1.0f, 0.95f), b.x - tx - std::round(16 * s));
        } else if (d.target > 1) {
            const std::string p = thousands(e.progress) + " / " + thousands(d.target);
            const ImVec2 qe = ui::text_size(p.c_str(), ui::Font::Regular, ui::size::kDetail);
            const float bw = b.x - tx - std::round(28 * s) - qe.x, bh = std::round(5 * s);
            const ImVec2 pa(tx, by), pb(tx + bw, by + bh);
            list->AddRectFilled(pa, pb, IM_COL32(34, 26, 24, 255), bh * 0.5f);
            const float frac = std::clamp(float(e.progress) / float(d.target), 0.0f, 1.0f);
            if (frac > 0) list->AddRectFilled(pa, ImVec2(pa.x + bw * frac, pb.y), achievement_toasts::scaled(tier, 0.85f, 1.0f), bh * 0.5f);
            L::text(list, "body", id + ":prog", ImVec2(b.x - qe.x - std::round(16 * s), by + bh * 0.5f - qe.y * 0.5f), p, ui::Font::Regular, ui::size::kDetail,
                    c.tertiary, qe.x + 2);
        }
    }
    list->PopClipRect();
    // The list continues: its edge fades into the backdrop instead of cutting a card in half.
    if (max_scroll_ - scroll_ > 1.0f)
        list->AddRectFilledMultiColor(ImVec2(body.Min.x, body.Max.y - 40 * s), body.Max, IM_COL32(7, 5, 6, 0), IM_COL32(7, 5, 6, 0), IM_COL32(7, 5, 6, 245), IM_COL32(7, 5, 6, 245));
    if (scroll_ > 1.0f)
        list->AddRectFilledMultiColor(body.Min, ImVec2(body.Max.x, body.Min.y + 24 * s), IM_COL32(7, 5, 6, 235), IM_COL32(7, 5, 6, 235), IM_COL32(7, 5, 6, 0), IM_COL32(7, 5, 6, 0));
    if (max_scroll_ > 0) {   // scroll thumb
        const float h = body.GetHeight(), th = std::max(24 * s, h * h / (h + max_scroll_)), ty = body.Min.y + (h - th) * (scroll_ / max_scroll_);
        list->AddRectFilled(ImVec2(body.Max.x + 6 * s, ty), ImVec2(body.Max.x + 9 * s, ty + th), IM_COL32(150, 112, 62, 200), 2 * s);
    }

    // ---- Footer: the prompts for this screen, centred, on the device in use.
    L::Device dev = ui::gamepad_in_use() ? L::Device::Xbox : L::Device::Keyboard;
    if (int style = prompt_style_override(); style >= 0 && dev != L::Device::Keyboard)
        dev = style == 1 ? L::Device::PlayStation : style == 2 ? L::Device::Nintendo : L::Device::Xbox;
    L::forced_device(dev);
    const std::vector<L::Prompt> prompts = {
        {theme::Prompt::PagePrev, int(theme::Prompt::PageNext), "Q", "E", "Filter"},
        {theme::Prompt::Back, -1, "Esc", nullptr, "Back"},
    };
    const float ph = std::round(24 * s);
    const float used = L::prompts(nullptr, ImVec2(), ph, foot.GetWidth(), prompts, dev);
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), foot.Min.y + std::round((foot.GetHeight() - ph) * 0.5f)), ph, foot.GetWidth(), prompts, dev);
    L::end();
}

}  // namespace gdl
