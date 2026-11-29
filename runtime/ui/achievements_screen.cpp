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
    const L::Frame f = L::make_frame(display, s, 150, 48);
    const ImRect head = L::column(f.header, 1100, s), body = L::column(f.body, 1100, s), foot = L::column(f.footer, 1100, s);
    L::region("header", head); L::region("body", body); L::region("footer", foot);
    const ach::Snapshot snap = ach::tracker().snapshot();
    const float cx = std::round((head.Min.x + head.Max.x) * 0.5f);

    // ---- header: title, totals, overall bar, tier tabs ----
    {
        const float px = std::round(36 * s);
        const ImVec2 e = theme::title_font()->CalcTextSizeA(px, FLT_MAX, 0, "Achievements");
        L::title(list, "header", "title", ImVec2(cx - e.x * 0.5f, head.Min.y), "Achievements", px, c.text, head.GetWidth());
        const std::string line = std::to_string(snap.unlocked) + " of " + std::to_string(snap.entries.size()) + " unlocked   \xC2\xB7   " +
                                 std::to_string(snap.points) + " / " + std::to_string(snap.total_points) + " points";
        const ImVec2 te = ui::text_size(line.c_str(), ui::Font::Semibold, ui::size::kBody);
        float y = head.Min.y + e.y + std::round(6 * s);
        L::text(list, "header", "totals", ImVec2(cx - te.x * 0.5f, y), line, ui::Font::Semibold, ui::size::kBody, c.secondary, head.GetWidth());
        y += te.y + std::round(8 * s);
        const float bw = std::min(head.GetWidth(), std::round(520 * s)), bh = std::round(8 * s);
        const ImVec2 ba(std::round(cx - bw * 0.5f), y), bb(ba.x + bw, y + bh);
        list->AddRectFilled(ba, bb, IM_COL32(40, 30, 36, 255), bh * 0.5f);
        const float frac = snap.total_points ? float(snap.points) / float(snap.total_points) : 0.0f;
        if (frac > 0) list->AddRectFilledMultiColor(ba, ImVec2(ba.x + bw * frac, bb.y), IM_COL32(205, 127, 72, 255), IM_COL32(244, 196, 72, 255),
                                                    IM_COL32(244, 196, 72, 255), IM_COL32(205, 127, 72, 255));
        y = bb.y + std::round(14 * s);
        if (!snap.tracking) {
            const std::string why = "Not recording: " + (snap.paused_reason.empty() ? std::string("tracking is paused") : snap.paused_reason);
            const ImVec2 we = ui::text_size(why.c_str(), ui::Font::Regular, ui::size::kDetail);
            L::text(list, "header", "paused", ImVec2(cx - we.x * 0.5f, y), why, ui::Font::Regular, ui::size::kDetail, c.tertiary, head.GetWidth());
            y += we.y + std::round(6 * s);
        }
        float tw = 0;
        const float pad = std::round(16 * s), th = std::round(32 * s), gap = std::round(8 * s);
        float widths[5];
        for (int i = 0; i < 5; ++i) { widths[i] = ui::text_size(kTabs[i], ui::Font::Semibold, ui::size::kBody).x + 2 * pad; tw += widths[i] + (i ? gap : 0); }
        float x = std::round(cx - tw * 0.5f);
        for (int i = 0; i < 5; ++i) {
            const ImRect r(ImVec2(x, y), ImVec2(x + widths[i], y + th));
            const bool on = tab_ == i;
            const ImU32 col = i ? achievement_toasts::tier_colour(ach::Tier(i - 1)) : IM_COL32(224, 178, 82, 255);
            list->AddRectFilled(r.Min, r.Max, on ? achievement_toasts::scaled(col, 0.35f, 1.0f) : IM_COL32(28, 20, 25, 230), th * 0.5f);
            list->AddRect(r.Min, r.Max, on ? col : IM_COL32(70, 56, 62, 255), th * 0.5f, std::max(1.0f, s));
            const ImVec2 e2 = ui::text_size(kTabs[i], ui::Font::Semibold, ui::size::kBody);
            L::text(list, "header", std::string("tab:") + kTabs[i], ImVec2(x + pad, y + std::round((th - e2.y) * 0.5f)), kTabs[i], ui::Font::Semibold,
                    ui::size::kBody, on ? c.text : c.secondary, widths[i]);
            if (ImGui::IsMouseHoveringRect(r.Min, r.Max) && ImGui::IsMouseClicked(0)) { tab_ = i; target_ = 0; }
            x += widths[i] + gap;
        }
    }

    // ---- body: two columns of cards ----
    std::vector<const ach::Entry *> shown;
    for (const auto &e : snap.entries)
        if (tab_ == 0 || int(e.def->tier) == tab_ - 1) shown.push_back(&e);
    std::stable_sort(shown.begin(), shown.end(), [](const ach::Entry *a, const ach::Entry *b) {
        if (a->unlocked != b->unlocked) return a->unlocked;   // unlocked first, newest first
        if (a->unlocked) return a->unlocked_at > b->unlocked_at;
        return false;
    });
    const float gap = std::round(14 * s);
    const bool two = body.GetWidth() >= 760 * s;
    const int cols = two ? 2 : 1;
    const float card_w = std::floor((body.GetWidth() - gap * float(cols - 1)) / float(cols)), card_h = std::round(112 * s);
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
        if (b.y < body.Min.y || a.y > body.Max.y) continue;
        const ImU32 tier = achievement_toasts::tier_colour(d.tier);
        list->AddRectFilled(a, b, e.unlocked ? IM_COL32(34, 25, 30, 240) : IM_COL32(22, 17, 21, 235), 8 * s);
        list->AddRect(a, b, e.unlocked ? achievement_toasts::scaled(tier, 1.0f, 0.8f) : IM_COL32(60, 50, 56, 255), 8 * s, std::max(1.0f, s * (e.unlocked ? 1.6f : 1.0f)));
        const float r = std::round(34 * s);
        achievement_toasts::medallion(list, ImVec2(a.x + std::round(16 * s) + r, a.y + card_h * 0.5f), r, d.tier, e.unlocked, e.unlocked ? 1.0f : 0.8f,
                                      e.unlocked ? 0.35f : 0.0f);
        const float tx = a.x + 2 * r + std::round(30 * s), room = b.x - tx - std::round(70 * s);
        const std::string id = std::string("card:") + d.key;
        float y = a.y + std::round(12 * s);
        const ImVec2 te = ui::text_size(d.title, ui::Font::Semibold, ui::size::kLead);
        L::text(list, "body", id + ":title", ImVec2(tx, y), d.title, ui::Font::Semibold, ui::size::kLead, e.unlocked ? c.text : c.secondary, room);
        y += te.y + std::round(3 * s);
        L::text(list, "body", id + ":desc", ImVec2(tx, y), d.description, ui::Font::Regular, ui::size::kDetail, c.secondary, room + std::round(60 * s));
        // points
        const std::string pts = std::to_string(d.points);
        const ImVec2 pe = ui::text_size(pts.c_str(), ui::Font::Semibold, ui::size::kLead);
        L::text(list, "body", id + ":pts", ImVec2(b.x - pe.x - std::round(16 * s), a.y + std::round(12 * s)), pts, ui::Font::Semibold, ui::size::kLead,
                e.unlocked ? tier : c.tertiary, pe.x + 2);
        // progress or unlock date
        const float by = b.y - std::round(22 * s);
        if (e.unlocked) {
            const std::string when = std::string(ach::tier_name(d.tier)) + "  \xC2\xB7  Unlocked " + date_of(e.unlocked_at);
            L::text(list, "body", id + ":when", ImVec2(tx, by - std::round(6 * s)), when, ui::Font::Regular, ui::size::kDetail, achievement_toasts::scaled(tier, 1.0f, 0.95f), room + std::round(60 * s));
        } else if (d.target > 1) {
            const float bw = b.x - tx - std::round(16 * s), bh = std::round(7 * s);
            const ImVec2 pa(tx, by), pb(tx + bw, by + bh);
            list->AddRectFilled(pa, pb, IM_COL32(46, 36, 42, 255), bh * 0.5f);
            const float frac = std::clamp(float(e.progress) / float(d.target), 0.0f, 1.0f);
            if (frac > 0) list->AddRectFilled(pa, ImVec2(pa.x + bw * frac, pb.y), achievement_toasts::scaled(tier, 0.85f, 1.0f), bh * 0.5f);
            const std::string p = thousands(e.progress) + " / " + thousands(d.target);
            const ImVec2 qe = ui::text_size(p.c_str(), ui::Font::Regular, ui::size::kDetail);
            L::text(list, "body", id + ":prog", ImVec2(pb.x - qe.x, by - qe.y - std::round(3 * s)), p, ui::Font::Regular, ui::size::kDetail, c.tertiary, qe.x + 2);
        } else {
            L::text(list, "body", id + ":tier", ImVec2(tx, by - std::round(6 * s)), ach::tier_name(d.tier), ui::Font::Regular, ui::size::kDetail, c.tertiary, room);
        }
    }
    list->PopClipRect();
    if (max_scroll_ > 0) {   // scroll thumb
        const float h = body.GetHeight(), th = std::max(24 * s, h * h / (h + max_scroll_)), ty = body.Min.y + (h - th) * (scroll_ / max_scroll_);
        list->AddRectFilled(ImVec2(body.Max.x + 6 * s, ty), ImVec2(body.Max.x + 10 * s, ty + th), IM_COL32(120, 100, 90, 200), 2 * s);
    }

    // ---- footer prompts ----
    L::Device dev = L::Device::Xbox;
    L::forced_device(dev);
    std::vector<L::Prompt> prompts = {{theme::Prompt::Back, -1, "Esc", nullptr, "Back"}};
    const float ph = std::round(24 * s);
    const float used = L::prompts(nullptr, ImVec2(), ph, foot.GetWidth(), prompts, dev);
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), foot.Min.y + std::round((foot.GetHeight() - ph) * 0.5f)), ph, foot.GetWidth(), prompts, dev);
    {
        const char *hint = dev == L::Device::Keyboard ? "Left / Right: filter     Up / Down: scroll" : "LB / RB: filter     D-pad: scroll";
        const ImVec2 he = ui::text_size(hint, ui::Font::Regular, ui::size::kDetail);
        L::text(list, "footer", "hint", ImVec2(foot.Max.x - he.x, foot.Min.y + std::round((foot.GetHeight() - he.y) * 0.5f)), hint, ui::Font::Regular,
                ui::size::kDetail, c.tertiary, he.x + 2);
    }
    L::end();
}

}  // namespace gdl
