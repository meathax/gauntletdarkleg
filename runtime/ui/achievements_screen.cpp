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
    if (localtime_s(&tm, &t) != 0) return {};   // a corrupt time stamp: no date, and strftime never sees a zeroed tm
#else
    if (!localtime_r(&t, &tm)) return {};
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%d %b %Y", &tm);
    return buf;
}
}  // namespace

static double now_s() { return ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0; }

void AchievementsScreen::set_tab(int tab) {
    tab = (tab + 5) % 5;
    if (tab == tab_) return;
    tab_ = tab; cursor_ = 0; target_ = 0; follow_ = true; tab_at_ = now_s();
    play(UiSound::Move);
}

void AchievementsScreen::move(int by) {
    if (count_ <= 0) return;
    const int next = std::clamp(cursor_ + by, 0, count_ - 1);
    follow_ = true;
    if (next == cursor_) return;
    cursor_ = next; moved_at_ = now_s();
    play(UiSound::Move);
}

bool AchievementsScreen::process_event(const SDL_Event &event) {
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch (SDL_GamepadButton(event.gbutton.button)) {
        case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_START: case SDL_GAMEPAD_BUTTON_BACK: done_ = true; play(UiSound::Back); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: set_tab(tab_ - 1); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: set_tab(tab_ + 1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: if (cols_ > 1 && cursor_ % cols_) move(-1); else set_tab(tab_ - 1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: if (cols_ > 1 && cursor_ % cols_ == 0 && cursor_ + 1 < count_) move(1); else set_tab(tab_ + 1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: move(-cols_); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move(cols_); break;
        default: break;
        }
        return true;
    }
    if (event.type == SDL_EVENT_GAMEPAD_REMOVED || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        stick_held_[0] = stick_held_[1] = false;
        return false;
    }
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        // The left stick steps like the d-pad (once per push); the right stick scrolls freely.
        bool (&held)[2] = stick_held_;   // per screen: a stick still held when the screen closed must not swallow the next push
        const int v = event.gaxis.value;
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY || event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
            bool &h = held[event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY ? 1 : 0];
            if (std::abs(v) < 8000) h = false;
            else if (!h && std::abs(v) > 16000) {
                h = true;
                if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) move(v < 0 ? -cols_ : cols_);
                else if (cols_ > 1) move(v < 0 ? (cursor_ % cols_ ? -1 : 0) : (cursor_ % cols_ == 0 ? 1 : 0));
            }
        } else if (event.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTY) {
            if (v > 20000) { target_ += row_h_ * 0.25f; follow_ = false; }
            else if (v < -20000) { target_ -= row_h_ * 0.25f; follow_ = false; }
        }
        return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
        switch (event.key.scancode) {
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: done_ = true; play(UiSound::Back); break;
        case SDL_SCANCODE_Q: set_tab(tab_ - 1); break;
        case SDL_SCANCODE_E: case SDL_SCANCODE_TAB: set_tab(tab_ + 1); break;
        case SDL_SCANCODE_LEFT: if (cols_ > 1 && cursor_ % cols_) move(-1); else set_tab(tab_ - 1); break;
        case SDL_SCANCODE_RIGHT: if (cols_ > 1 && cursor_ % cols_ == 0 && cursor_ + 1 < count_) move(1); else set_tab(tab_ + 1); break;
        case SDL_SCANCODE_UP: move(-cols_); break;
        case SDL_SCANCODE_DOWN: move(cols_); break;
        case SDL_SCANCODE_PAGEUP: move(-cols_ * 3); break;
        case SDL_SCANCODE_PAGEDOWN: move(cols_ * 3); break;
        case SDL_SCANCODE_HOME: move(-count_); break;
        case SDL_SCANCODE_END: move(count_); break;
        default: break;
        }
        return true;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL) { target_ -= event.wheel.y * row_h_ * 0.6f; follow_ = false; return true; }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT) { done_ = true; play(UiSound::Back); return true; }
    return event.type == SDL_EVENT_GAMEPAD_BUTTON_UP || event.type == SDL_EVENT_KEY_UP;
}

namespace {
ImU32 with_alpha(ImU32 color, float a) {
    const unsigned v = unsigned(std::clamp(a, 0.0f, 1.0f) * float((color >> IM_COL32_A_SHIFT) & 0xFF) + 0.5f);
    return (color & ~IM_COL32_A_MASK) | (v << IM_COL32_A_SHIFT);
}
float ease_out(float t) { t = std::clamp(t, 0.0f, 1.0f); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }
// Title lettering with the title menu's gold grade (light gold over bronze) on its fill.
void gold_title(ImDrawList *list, const char *layer, const std::string &id, ImVec2 at, const char *text, float px, float a, float limit,
                ImU32 top = IM_COL32(255, 238, 190, 255), ImU32 bottom = IM_COL32(226, 160, 62, 255)) {
    namespace L = ui_layout;
    const int first = list->VtxBuffer.Size;
    const ImVec2 e = L::title(list, layer, id, at, text, px, with_alpha(IM_COL32_WHITE, a), limit);
    const int n = list->VtxBuffer.Size - first;
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first + n / 2, list->VtxBuffer.Size, ImVec2(0, at.y + e.y * 0.2f), ImVec2(0, at.y + e.y * 0.95f), top, bottom);
}
}  // namespace

void AchievementsScreen::draw(float ui_scale) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    namespace L = ui_layout;
    theme::ensure_loaded(pc_menu_host_info().disk_image);
    theme::apply();
    ui::set_dark(true);
    const float s = L::menu_scale_for(display, ui_scale);
    ui::apply_style(s);
    ui::begin_frame(ImGui::GetIO().DeltaTime);
    const auto &c = ui::palette();
    const double clock = ImGui::GetTime();
    if (opened_ < 0) opened_ = tab_at_ = clock;
    const float age = float(clock - opened_), tab_age = float(clock - tab_at_);
    L::begin("achievements", display);
    ImDrawList *list = ImGui::GetForegroundDrawList();
    L::backdrop(ImGui::GetBackgroundDrawList(), display, 232);
    const L::Frame f = L::make_frame(display, s, 150, 44);
    const ImRect head = L::column(f.header, 1180, s), body = L::column(f.body, 1180, s), foot = L::column(f.footer, 1180, s);
    L::region("header", head); L::region("body", body); L::region("footer", foot);
    const ach::Snapshot snap = ach::tracker().snapshot();
    const float cx = std::round((head.Min.x + head.Max.x) * 0.5f);
    const float in = ease_out(age / 0.45f);

    // ---- Header: the heading in the title lettering, the totals over a gold bar, the tier filter.
    {
        const ImVec2 e = L::heading(list, "header", "title", cx, head.Min.y + std::round((1.0f - in) * -10.0f * s), "Achievements", std::round(46 * s), head.GetWidth() * 0.6f);
        float y = head.Min.y + e.y + std::round(8 * s);
        const std::string won = std::to_string(snap.unlocked) + " of " + std::to_string(snap.entries.size()) + " won";
        const std::string pts = thousands(snap.points) + " / " + thousands(snap.total_points) + " points";
        const float tpx = ui::size::kLead;
        const ImVec2 we = ui::text_size(won.c_str(), ui::Font::Semibold, tpx), pe = ui::text_size(pts.c_str(), ui::Font::Semibold, tpx);
        const float bw = std::min(head.GetWidth() * 0.5f, std::round(420 * s)), bh = std::round(6 * s), gap = std::round(16 * s);
        const float row_w = we.x + gap + bw + gap + pe.x, x0 = std::round(cx - row_w * 0.5f);
        const float row_h = std::max(we.y, bh);
        L::text(list, "header", "won", ImVec2(x0, y + (row_h - we.y) * 0.5f), won, ui::Font::Semibold, tpx, with_alpha(c.text, in), we.x + 2);
        const ImVec2 ba(x0 + we.x + gap, std::round(y + (row_h - bh) * 0.5f)), bb(ba.x + bw, ba.y + bh);
        list->AddRectFilled(ba, bb, with_alpha(IM_COL32(30, 22, 20, 255), in), bh * 0.5f);
        list->AddRect(ba - ImVec2(1, 1), bb + ImVec2(1, 1), with_alpha(IM_COL32(110, 82, 50, 220), in), bh * 0.5f);
        const float frac = (snap.total_points ? float(snap.points) / float(snap.total_points) : 0.0f) * ease_out((age - 0.15f) / 0.8f);
        if (frac > 0) list->AddRectFilledMultiColor(ba, ImVec2(ba.x + bw * frac, bb.y), IM_COL32(176, 110, 40, 255), IM_COL32(250, 206, 96, 255),
                                                    IM_COL32(250, 206, 96, 255), IM_COL32(176, 110, 40, 255));
        L::text(list, "header", "points", ImVec2(bb.x + gap, y + (row_h - pe.y) * 0.5f), pts, ui::Font::Semibold, tpx, with_alpha(c.accent, in), pe.x + 2);
        y += row_h + std::round(10 * s);
        if (!snap.tracking) {
            const std::string why = "Not recording: " + (snap.paused_reason.empty() ? std::string("tracking is paused") : snap.paused_reason);
            const ImVec2 ye = ui::text_size(why.c_str(), ui::Font::Regular, ui::size::kDetail);
            L::text(list, "header", "paused", ImVec2(cx - ye.x * 0.5f, y), why, ui::Font::Regular, ui::size::kDetail, c.danger, head.GetWidth());
            y += ye.y + std::round(6 * s);
        }
        // Tier filter: the tiers in the title lettering, gems between, the open one gold on a torchlit band.
        const float tab_px = std::round(30 * s), pad = std::round(18 * s), sep = std::round(22 * s);
        ImFont *tf = theme::title_font();
        float widths[5], tw = 0;
        for (int i = 0; i < 5; ++i) { widths[i] = tf->CalcTextSizeA(tab_px, FLT_MAX, 0, kTabs[i]).x + 2 * pad; tw += widths[i] + (i ? sep : 0.0f); }
        const float th = std::round(tab_px * 1.25f);
        float x = std::round(cx - tw * 0.5f);
        for (int i = 0; i < 5; ++i) {
            const ImRect r(ImVec2(x, y), ImVec2(x + widths[i], y + th));
            const bool on = tab_ == i;
            const ImU32 tier = i ? achievement_toasts::tier_colour(ach::Tier(i - 1)) : IM_COL32(232, 180, 80, 255);
            if (on) L::focus_bar(list, r, s, in);
            const ImVec2 e2 = tf->CalcTextSizeA(tab_px, FLT_MAX, 0, kTabs[i]);
            const ImVec2 at(r.Min.x + pad, std::round(r.Min.y + (th - e2.y) * 0.5f));
            if (on) gold_title(list, "header", std::string("tab:") + kTabs[i], at, kTabs[i], tab_px, in, widths[i]);
            else L::title(list, "header", std::string("tab:") + kTabs[i], at, kTabs[i], tab_px, with_alpha(IM_COL32(222, 208, 186, 255), 0.72f * in), widths[i]);
            if (i) theme::gem(list, ImVec2(std::round(r.Min.x + widths[i] * 0.5f), r.Max.y + std::round(5 * s)), std::round(3 * s), with_alpha(tier, (on ? 1.0f : 0.55f) * in));
            if (i < 4) theme::gem(list, ImVec2(r.Max.x + sep * 0.5f, r.Min.y + th * 0.5f), std::round(3.5f * s), with_alpha(IM_COL32(150, 112, 62, 200), in));
            if (ImGui::IsMouseHoveringRect(r.Min, r.Max) && ImGui::IsMouseClicked(0)) set_tab(i);
            x += widths[i] + sep;
        }
        y += th + std::round(12 * s);
        const float rk = ease_out((age - 0.2f) / 0.5f);
        if (rk > 0) L::rule(list, cx - head.GetWidth() * 0.5f * rk, cx + head.GetWidth() * 0.5f * rk, std::min(y, head.Max.y - 2), 0.55f);
    }

    // ---- Body: two columns of cards, won first (newest first), then the rest; a cursor on one card.
    std::vector<const ach::Entry *> shown;
    for (const auto &e : snap.entries)
        if (tab_ == 0 || int(e.def->tier) == tab_ - 1) shown.push_back(&e);
    std::stable_sort(shown.begin(), shown.end(), [](const ach::Entry *a, const ach::Entry *b) {
        if (a->unlocked != b->unlocked) return a->unlocked;
        if (a->unlocked) return a->unlocked_at > b->unlocked_at;
        return false;
    });
    count_ = int(shown.size());
    cursor_ = count_ ? std::clamp(cursor_, 0, count_ - 1) : 0;
    const float gap = std::round(14 * s);
    const bool two = body.GetWidth() >= 760 * s;
    const int cols = two ? 2 : 1;
    cols_ = cols;
    const float card_w = std::floor((body.GetWidth() - gap * float(cols - 1)) / float(cols)), card_h = std::round(100 * s);
    row_h_ = card_h + gap;
    const int rows = (count_ + cols - 1) / cols;
    max_scroll_ = std::max(0.0f, float(rows) * row_h_ - gap - body.GetHeight());
    if (follow_ && count_) {   // keep the cursor's row whole in view
        const float top = float(cursor_ / cols) * row_h_;
        if (top < target_) target_ = top;
        if (top + card_h > target_ + body.GetHeight()) target_ = top + card_h - body.GetHeight();
    }
    target_ = std::clamp(target_, 0.0f, max_scroll_);
    scroll_ += (target_ - scroll_) * std::min(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
    if (std::fabs(target_ - scroll_) < 0.5f) scroll_ = target_;
    if (count_ == 0) {
        const char *none = "Nothing in this tier yet";
        const ImVec2 ne = ui::text_size(none, ui::Font::Regular, ui::size::kLead);
        L::text(list, "body", "empty", ImVec2(cx - ne.x * 0.5f, body.Min.y + std::round(40 * s)), none, ui::Font::Regular, ui::size::kLead, c.tertiary, body.GetWidth());
    }
    list->PushClipRect(body.Min, ImVec2(body.Max.x + 12 * s, body.Max.y), true);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    static ImVec2 last_mouse(-1, -1);
    const bool mouse_moved = mouse.x != last_mouse.x || mouse.y != last_mouse.y;
    last_mouse = mouse;
    for (size_t i = 0; i < shown.size(); ++i) {
        const ach::Entry &e = *shown[i];
        const ach::Definition &d = *e.def;
        const int col = int(i) % cols, row = int(i) / cols;
        // Cards cascade in (row by row) when the screen opens or the tier changes.
        const float k = ease_out((tab_age - 0.05f - 0.045f * float(std::max(0, row - int(scroll_ / row_h_)))) / 0.35f);
        const float dx = std::round((1.0f - k) * (col ? 28.0f : -28.0f) * s);
        const ImVec2 a(std::round(body.Min.x + col * (card_w + gap)) + dx, std::round(body.Min.y + row * row_h_ - scroll_));
        const ImVec2 b(a.x + card_w, a.y + card_h);
        if (a.y < body.Min.y - 0.5f || b.y > body.Max.y + 0.5f) continue;   // only whole cards (the list edge fades)
        if (mouse_moved && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y && cursor_ != int(i)) {
            cursor_ = int(i); moved_at_ = clock; follow_ = false; play(UiSound::Move);
        }
        const bool chosen = int(i) == cursor_;
        const ImU32 tier = achievement_toasts::tier_colour(d.tier);
        theme::stone_panel(list, a, b, 6 * s, e.unlocked || chosen, (e.unlocked ? 0.97f : 0.88f) * k);
        if (e.unlocked) {
            // Won: the tier's colour glows in from the left and edges the card.
            list->AddRectFilledMultiColor(a, ImVec2(a.x + card_w * 0.45f, b.y), achievement_toasts::scaled(tier, 0.16f * k, 1.0f), IM_COL32(0, 0, 0, 0),
                                          IM_COL32(0, 0, 0, 0), achievement_toasts::scaled(tier, 0.16f * k, 1.0f));
            list->AddRect(a, b, with_alpha(achievement_toasts::scaled(tier, 0.9f, 0.8f), k), 6 * s, std::max(1.0f, 1.4f * s));
        }
        if (chosen) {
            // The cursor: the title menu's torchlit band over the card, a gold frame, and a gem at the left edge.
            const float lift = ease_out(float(clock - moved_at_) / 0.18f);
            L::focus_bar(list, ImRect(a, b), s, k);
            list->AddRect(a - ImVec2(1, 1), b + ImVec2(1, 1), with_alpha(c.accent, (0.55f + 0.35f * lift) * k), 6 * s, std::max(1.5f, 2.0f * s));
            theme::gem(list, ImVec2(a.x - std::round(1 * s), a.y + card_h * 0.5f), std::round(6 * s), with_alpha(c.accent, k));
        }
        const float r = std::round(30 * s);
        achievement_toasts::medallion(list, ImVec2(a.x + std::round(18 * s) + r, a.y + card_h * 0.5f), r, d, e.unlocked, (e.unlocked ? 1.0f : 0.75f) * k,
                                      e.unlocked ? 0.35f : 0.0f);
        const float tx = a.x + 2 * r + std::round(34 * s);
        const std::string id = std::string("card:") + d.key;
        // Points: a gem in the tier's colour and the number, top right.
        const std::string pts = std::to_string(d.points);
        const ImVec2 pe = ui::text_size(pts.c_str(), ui::Font::Semibold, ui::size::kLead);
        const float px_ = b.x - pe.x - std::round(16 * s);
        L::text(list, "body", id + ":pts", ImVec2(px_, a.y + std::round(12 * s)), pts, ui::Font::Semibold, ui::size::kLead,
                with_alpha(e.unlocked ? tier : c.tertiary, k), pe.x + 2);
        theme::gem(list, ImVec2(px_ - std::round(10 * s), a.y + std::round(12 * s) + pe.y * 0.5f), std::round(4.5f * s),
                   with_alpha(e.unlocked ? tier : ui::fade(c.tertiary, 0.8f), k));
        const float room = px_ - tx - std::round(24 * s);
        float y = a.y + std::round(10 * s);
        // The name in the title lettering: gold when won or under the cursor, parchment otherwise.
        const float name_px = std::round(26 * s);
        const ImVec2 te = theme::title_font()->CalcTextSizeA(name_px, FLT_MAX, 0, d.title);
        if (e.unlocked || chosen) gold_title(list, "body", id + ":title", ImVec2(tx, y), d.title, name_px, k, room);
        else L::title(list, "body", id + ":title", ImVec2(tx, y), d.title, name_px, with_alpha(IM_COL32(222, 208, 186, 255), 0.78f * k), room);
        y += te.y + std::round(2 * s);
        L::text(list, "body", id + ":desc", ImVec2(tx, y), d.description, ui::Font::Regular, ui::size::kBody, with_alpha(c.secondary, k), b.x - tx - std::round(16 * s));
        // Bottom line: the date it was won, or progress towards a count. Nothing for a one-off still to win.
        const float by = b.y - std::round(18 * s);
        if (e.unlocked) {
            const std::string when = "Won " + date_of(e.unlocked_at);
            L::text(list, "body", id + ":when", ImVec2(tx, by - std::round(6 * s)), when, ui::Font::Regular, ui::size::kDetail,
                    with_alpha(achievement_toasts::scaled(tier, 1.0f, 0.95f), k), b.x - tx - std::round(16 * s));
        } else if (d.target > 1) {
            const std::string p = thousands(e.progress) + " / " + thousands(d.target);
            const ImVec2 qe = ui::text_size(p.c_str(), ui::Font::Regular, ui::size::kDetail);
            const float bw = b.x - tx - std::round(28 * s) - qe.x, bh = std::round(5 * s);
            const ImVec2 pa(tx, by), pb(tx + bw, by + bh);
            list->AddRectFilled(pa, pb, with_alpha(IM_COL32(34, 26, 24, 255), k), bh * 0.5f);
            const float frac = std::clamp(float(e.progress) / float(d.target), 0.0f, 1.0f);
            if (frac > 0) list->AddRectFilled(pa, ImVec2(pa.x + bw * frac, pb.y), with_alpha(achievement_toasts::scaled(tier, 0.85f, 1.0f), k), bh * 0.5f);
            L::text(list, "body", id + ":prog", ImVec2(b.x - qe.x - std::round(16 * s), by + bh * 0.5f - qe.y * 0.5f), p, ui::Font::Regular, ui::size::kDetail,
                    with_alpha(c.tertiary, k), qe.x + 2);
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

    // ---- Footer: the prompts for this screen, centred, on the device used last (on any screen).
    const L::Device dev = L::current_device();
    const std::vector<L::Prompt> prompts = {
        {theme::Prompt::PagePrev, int(theme::Prompt::PageNext), "Q", "E", "Tier"},
        {theme::Prompt::Back, -1, "Esc", nullptr, "Back"},
    };
    const float ph = std::round(24 * s);
    const float used = L::prompts(nullptr, ImVec2(), ph, foot.GetWidth(), prompts, dev);
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), foot.Min.y + std::round((foot.GetHeight() - ph) * 0.5f)), ph, foot.GetWidth(), prompts, dev);
    L::end();
}

}  // namespace gdl
