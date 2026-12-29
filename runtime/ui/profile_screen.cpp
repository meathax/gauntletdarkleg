// The save screens: see profile_screen.h and docs/save_game.md.
#include "profile_screen.h"
#include "../achievements/achievements.h"
#include "hero_roster.h"
#include "layout.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "save_profile.h"
#include "ui.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>

namespace gdl {
namespace theme = menu_theme;
namespace {
// The key grid: ten columns; row 3 ends with Space and Delete, row 4 is Done.
enum class KeyKind { Char, Space, Delete, Done };
struct Key { const char *label; char ch; int row, col, span; KeyKind kind; };
const std::vector<Key> &keys() {
    static const std::vector<Key> list = [] {
        std::vector<Key> k;
        const char *rows[4] = {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ0123", "456789"};
        for (int r = 0; r < 4; ++r)
            for (int c = 0; rows[r][c]; ++c) k.push_back({nullptr, rows[r][c], r, c, 1, KeyKind::Char});
        k.push_back({"Space", ' ', 3, 6, 2, KeyKind::Space});
        k.push_back({"Delete", 0, 3, 8, 2, KeyKind::Delete});
        k.push_back({"Done", 0, 4, 0, 10, KeyKind::Done});
        return k;
    }();
    return list;
}
int done_key() { return int(keys().size()) - 1; }
double now_seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int style_of(SDL_JoystickID id) {
    switch (SDL_GetGamepadTypeForID(id)) {
    case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return 1;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return 2;
    default: return 0;
    }
}
bool inside(const std::array<float, 4> &r, float x, float y) { return x >= r[0] && x < r[2] && y >= r[1] && y < r[3]; }
ImU32 with_alpha(ImU32 c, float a) {
    const unsigned v = unsigned(std::clamp(a, 0.0f, 1.0f) * float((c >> IM_COL32_A_SHIFT) & 0xFF) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | (v << IM_COL32_A_SHIFT);
}
ImU32 hero_colour(int player) {
    const uint32_t rgb = hero_roster::player_colour(std::clamp(player, 0, 3));
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255);
}
std::string ago(uint64_t when) {
    if (!when) return {};
    const uint64_t now = uint64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    const uint64_t d = now > when ? now - when : 0;
    if (d < 120) return "just now";
    if (d < 3600) return std::to_string(d / 60) + " minutes ago";
    if (d < 7200) return "an hour ago";
    if (d < 86400) return std::to_string(d / 3600) + " hours ago";
    if (d < 172800) return "yesterday";
    return std::to_string(d / 86400) + " days ago";
}
const char *heading_of(ProfilePurpose p) {
    switch (p) {
    case ProfilePurpose::NewGame: return "New Profile";
    case ProfilePurpose::Load: return "Load Profile";
    case ProfilePurpose::Online: return "Multiplayer";
    default: return "Join the Game";
    }
}
}  // namespace

std::shared_ptr<ProfileScreen> ProfileScreen::keyboard(int player, ProfilePurpose purpose, std::vector<std::string> busy, bool erasing) {
    auto s = std::make_shared<ProfileScreen>();
    s->erasing_ = erasing && purpose == ProfilePurpose::NewGame;
    s->mode_ = Mode::Keyboard; s->player_ = std::clamp(player, 0, 3); s->purpose_ = purpose; s->busy_ = std::move(busy);
    s->opened_ = now_seconds();
    return s;
}
std::shared_ptr<ProfileScreen> ProfileScreen::list(int player, ProfilePurpose purpose, std::vector<std::string> busy) {
    auto s = std::make_shared<ProfileScreen>();
    s->mode_ = Mode::List; s->player_ = std::clamp(player, 0, 3); s->purpose_ = purpose; s->busy_ = std::move(busy);
    s->opened_ = now_seconds();
    s->refresh_rows();
    // A joining player: their own last hero first when it is free, else New Hero.
    s->row_ = 0;
    for (size_t i = 0; i < s->rows_.size(); ++i) if (!s->rows_[i].add && !s->rows_[i].busy) { s->row_ = int(i); break; }
    return s;
}
std::shared_ptr<ProfileScreen> ProfileScreen::confirm_erase() {
    auto s = std::make_shared<ProfileScreen>();
    s->mode_ = Mode::Confirm; s->purpose_ = ProfilePurpose::NewGame; s->confirm_ = 1;
    s->opened_ = now_seconds();
    return s;
}

void ProfileScreen::finish(ProfileResult::Kind kind, std::string name, bool created) {
    result_.kind = kind; result_.purpose = purpose_; result_.player = player_; result_.name = std::move(name); result_.created = created;
}
void ProfileScreen::cancel() {
    if (mode_ == Mode::Keyboard && came_from_list_) {
        mode_ = Mode::List; error_.clear(); refresh_rows(); play(UiSound::Back); return;
    }
    play(UiSound::Back);
    finish(ProfileResult::Kind::Cancel);
}

// ---- Keyboard.
void ProfileScreen::type_char(char c) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (!profile::name_char(c)) return;
    error_.clear();
    if (text_.size() >= profile::kNameMax) { error_ = "A name has at most 6 characters."; play(UiSound::Back); return; }
    if (c == ' ' && (text_.empty() || text_.back() == ' ')) { play(UiSound::Back); return; }
    if (text_.empty() && !(c >= 'A' && c <= 'Z')) { error_ = "A name starts with a letter."; play(UiSound::Back); return; }
    text_ += c;
    play(UiSound::Move);
    if (text_.size() == profile::kNameMax) key_ = done_key();   // full: Done is next
}
void ProfileScreen::type_text(const std::string &t) { for (const char c : t) type_char(c); }
void ProfileScreen::erase_char() {
    error_.clear();
    if (text_.empty()) { cancel(); return; }
    text_.pop_back();
    play(UiSound::Back);
}
void ProfileScreen::submit() {
    const std::string name = profile::normalize_name(text_);
    error_ = profile::name_error(name);
    if (!error_.empty()) { play(UiSound::Back); return; }
    if (std::find(busy_.begin(), busy_.end(), name) != busy_.end()) { error_ = name + " is already playing."; play(UiSound::Back); return; }
    if (erasing_) {
        // The save is erased once this name is committed (main.cpp makes the hero again on the blank save), so a name held by a
        // hero that is about to be wiped is free: nothing is created here, which would collide with the old hero.
        play(UiSound::Select);
        finish(ProfileResult::Kind::Hero, name, true);
        return;
    }
    if (const auto existing = profile::find(name)) {
        // New Game starts from an empty save: a name there is always new. Anywhere else a saved name is that hero.
        if (purpose_ == ProfilePurpose::NewGame) { error_ = name + " is already a saved profile. Load it, or type another name."; play(UiSound::Back); return; }
        play(UiSound::Select);
        finish(ProfileResult::Kind::Hero, existing->name, false);
        return;
    }
    const auto made = profile::create(name);
    if (!made.ok) { error_ = made.error; play(UiSound::Back); return; }
    achievements::tracker().forget_hero(made.hero.name);
    play(UiSound::Select);
    finish(ProfileResult::Kind::Hero, made.hero.name, true);
}
void ProfileScreen::press_key(int index) {
    if (index < 0 || index >= int(keys().size())) return;
    key_ = index;
    const Key &k = keys()[size_t(index)];
    switch (k.kind) {
    case KeyKind::Char: type_char(k.ch); break;
    case KeyKind::Space: type_char(' '); break;
    case KeyKind::Delete: if (!text_.empty()) erase_char(); else play(UiSound::Back); break;
    case KeyKind::Done: submit(); break;
    }
}
void ProfileScreen::move_key(int dx, int dy) {
    const auto &k = keys();
    const Key &cur = k[size_t(key_)];
    int best = key_;
    if (dx) {
        // Next key along the row, wrapping.
        std::vector<int> row;
        for (int i = 0; i < int(k.size()); ++i) if (k[size_t(i)].row == cur.row) row.push_back(i);
        const auto at = std::find(row.begin(), row.end(), key_) - row.begin();
        best = row[size_t((at + dx + int(row.size())) % int(row.size()))];
    } else if (dy) {
        // The key of the next row under the middle of this one.
        const int rows = 5, target = (cur.row + dy + rows) % rows;
        const float mid = float(cur.col) + float(cur.span) * 0.5f;
        float gap = FLT_MAX;
        for (int i = 0; i < int(k.size()); ++i) {
            const Key &c = k[size_t(i)];
            if (c.row != target) continue;
            const float d = mid < float(c.col) ? float(c.col) - mid : mid > float(c.col + c.span) ? mid - float(c.col + c.span) : 0.0f;
            if (d < gap) { gap = d; best = i; }
        }
    }
    if (best != key_) { key_ = best; play(UiSound::Move); }
}

// ---- List.
void ProfileScreen::refresh_rows() {
    rows_.clear();
    if (purpose_ == ProfilePurpose::Join) rows_.push_back({"New Hero", "Type a new name", "", false, true});
    for (const auto &h : profile::heroes()) {
        Row r; r.name = h.name; r.when = ago(h.used);
        const auto sum = profile::summarize(h.block);
        r.detail = sum.valid && sum.best_class >= 0 ? std::string(hero_roster::class_info(sum.best_class).name) + "  \xC2\xB7  Level " + std::to_string(sum.best_level)
                                                    : std::string("New hero");
        r.busy = std::find(busy_.begin(), busy_.end(), h.name) != busy_.end();
        rows_.push_back(std::move(r));
    }
    row_ = std::clamp(row_, 0, std::max(0, int(rows_.size()) - 1));
}
void ProfileScreen::move_row(int d) {
    if (rows_.empty()) return;
    const int next = std::clamp(row_ + d, 0, int(rows_.size()) - 1);
    if (next != row_) { row_ = next; play(UiSound::Move); }
}
void ProfileScreen::choose_row() {
    if (rows_.empty()) { play(UiSound::Back); return; }
    const Row &r = rows_[size_t(row_)];
    if (r.add) { mode_ = Mode::Keyboard; came_from_list_ = true; text_.clear(); error_.clear(); key_ = 0; play(UiSound::Select); return; }
    if (r.busy) { error_ = r.name + " is already playing."; play(UiSound::Back); return; }
    play(UiSound::Select);
    finish(ProfileResult::Kind::Hero, r.name, false);
}
void ProfileScreen::ask_delete() {
    if (purpose_ != ProfilePurpose::Load || rows_.empty() || rows_[size_t(row_)].add) return;
    deleting_ = true; confirm_ = 1; play(UiSound::Select);
}

bool ProfileScreen::process_event(const SDL_Event &event) {
    if (done()) return true;
    if (now_seconds() - opened_ < 0.15) return true;   // the press that opened the screen
    const bool modal = mode_ == Mode::Confirm || deleting_;
    auto yes_no = [&](bool yes) {
        if (mode_ == Mode::Confirm) {
            if (yes) { play(UiSound::Select); finish(ProfileResult::Kind::Erase); }
            else cancel();
            return;
        }
        deleting_ = false;
        if (yes && !rows_.empty()) {
            if (!profile::remove(rows_[size_t(row_)].name)) {
                error_ = "Could not delete hero. Check the save folder and free space.";
                play(UiSound::Back);
                return;
            }
            error_.clear();
            play(UiSound::Select);
            refresh_rows();
        } else play(UiSound::Back);
    };
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN: {
        gamepad_last_ = false;
        const auto key = event.key.scancode;
        if (modal) {
            if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_A) { if (confirm_ != 0) play(UiSound::Move); confirm_ = 0; }
            else if (key == SDL_SCANCODE_RIGHT || key == SDL_SCANCODE_D) { if (confirm_ != 1) play(UiSound::Move); confirm_ = 1; }
            else if (!event.key.repeat && (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE)) yes_no(confirm_ == 0);
            else if (!event.key.repeat && key == SDL_SCANCODE_ESCAPE) yes_no(false);
            return true;
        }
        if (mode_ == Mode::Keyboard) {
            // Letters and digits by the key's meaning in the player's layout (AZERTY, QWERTZ...), not its US position;
            // SDL's default keycode options give Latin letters and the French number row.
            const SDL_Keycode sym = event.key.key;
            if (sym >= SDLK_A && sym <= SDLK_Z) type_char(char('A' + (sym - SDLK_A)));
            else if (sym >= SDLK_0 && sym <= SDLK_9) type_char(char('0' + (sym - SDLK_0)));
            else if (key >= SDL_SCANCODE_KP_1 && key <= SDL_SCANCODE_KP_9) type_char(char('1' + (key - SDL_SCANCODE_KP_1)));
            else if (key == SDL_SCANCODE_KP_0) type_char('0');
            else if (key == SDL_SCANCODE_SPACE) type_char(' ');
            else if (key == SDL_SCANCODE_BACKSPACE) { if (!text_.empty()) erase_char(); }
            else if (key == SDL_SCANCODE_LEFT) move_key(-1, 0);
            else if (key == SDL_SCANCODE_RIGHT) move_key(1, 0);
            else if (key == SDL_SCANCODE_UP) move_key(0, -1);
            else if (key == SDL_SCANCODE_DOWN) move_key(0, 1);
            else if (!event.key.repeat && (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER)) submit();
            else if (!event.key.repeat && key == SDL_SCANCODE_ESCAPE) cancel();
            return true;
        }
        if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_W) move_row(-1);
        else if (key == SDL_SCANCODE_DOWN || key == SDL_SCANCODE_S) move_row(1);
        else if (key == SDL_SCANCODE_PAGEUP) move_row(-5);
        else if (key == SDL_SCANCODE_PAGEDOWN) move_row(5);
        else if (!event.key.repeat && (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE)) choose_row();
        else if (!event.key.repeat && (key == SDL_SCANCODE_DELETE || key == SDL_SCANCODE_X)) ask_delete();
        else if (!event.key.repeat && (key == SDL_SCANCODE_ESCAPE || key == SDL_SCANCODE_BACKSPACE)) cancel();
        return true;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        gamepad_last_ = true;
        pad_style_ = prompt_style_override() >= 0 ? prompt_style_override() : style_of(event.gbutton.which);
        const auto b = event.gbutton.button;
        if (modal) {
            if (b == SDL_GAMEPAD_BUTTON_DPAD_LEFT) { if (confirm_ != 0) play(UiSound::Move); confirm_ = 0; }
            else if (b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) { if (confirm_ != 1) play(UiSound::Move); confirm_ = 1; }
            else if (b == SDL_GAMEPAD_BUTTON_SOUTH || b == SDL_GAMEPAD_BUTTON_START) yes_no(confirm_ == 0);
            else if (b == SDL_GAMEPAD_BUTTON_EAST) yes_no(false);
            return true;
        }
        if (mode_ == Mode::Keyboard) {
            switch (b) {
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: move_key(-1, 0); break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: move_key(1, 0); break;
            case SDL_GAMEPAD_BUTTON_DPAD_UP: move_key(0, -1); break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move_key(0, 1); break;
            case SDL_GAMEPAD_BUTTON_SOUTH: press_key(key_); break;
            case SDL_GAMEPAD_BUTTON_EAST: erase_char(); break;            // empty: back
            case SDL_GAMEPAD_BUTTON_WEST: if (!text_.empty()) erase_char(); break;
            case SDL_GAMEPAD_BUTTON_NORTH: type_char(' '); break;
            case SDL_GAMEPAD_BUTTON_START: submit(); break;
            case SDL_GAMEPAD_BUTTON_BACK: cancel(); break;
            default: break;
            }
            return true;
        }
        switch (b) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: move_row(-1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move_row(1); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: move_row(-5); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: move_row(5); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: choose_row(); break;
        case SDL_GAMEPAD_BUTTON_WEST: ask_delete(); break;
        case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_BACK: cancel(); break;
        default: break;
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_REMOVED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        stick_held_[0] = stick_held_[1] = false;
        return false;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        const bool vertical = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY, horizontal = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
        if (!vertical && !horizontal) return true;
        auto &held = stick_held_[vertical ? 1 : 0];
        const int v = event.gaxis.value;
        if (std::abs(v) < 8000) { held = false; return true; }
        if (held || std::abs(v) < 16000) return true;
        held = true; gamepad_last_ = true;
        const int d = v < 0 ? -1 : 1;
        if (modal) { if (horizontal) { if (confirm_ != (d < 0 ? 0 : 1)) play(UiSound::Move); confirm_ = d < 0 ? 0 : 1; } }
        else if (mode_ == Mode::Keyboard) move_key(horizontal ? d : 0, vertical ? d : 0);
        else if (vertical) move_row(d);
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        const float x = event.motion.x, y = event.motion.y;
        if (modal) { for (size_t i = 0; i < button_rects_.size(); ++i) if (inside(button_rects_[i], x, y)) confirm_ = int(i); }
        else if (mode_ == Mode::Keyboard) { for (size_t i = 0; i < key_rects_.size(); ++i) if (inside(key_rects_[i], x, y)) key_ = int(i); }
        else for (size_t i = 0; i < row_rects_.size() && i < rows_.size(); ++i) if (inside(row_rects_[i], x, y)) row_ = int(i);   // last frame's boxes: a hero may have been deleted since
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        gamepad_last_ = false;
        if (event.button.button == SDL_BUTTON_RIGHT) { if (modal) yes_no(false); else cancel(); return true; }
        if (event.button.button != SDL_BUTTON_LEFT) return true;
        const float x = event.button.x, y = event.button.y;
        if (modal) { for (size_t i = 0; i < button_rects_.size(); ++i) if (inside(button_rects_[i], x, y)) { confirm_ = int(i); yes_no(i == 0); break; } }
        else if (mode_ == Mode::Keyboard) { for (size_t i = 0; i < key_rects_.size(); ++i) if (inside(key_rects_[i], x, y)) { press_key(int(i)); break; } }
        else for (size_t i = 0; i < row_rects_.size() && i < rows_.size(); ++i) if (inside(row_rects_[i], x, y)) { row_ = int(i); choose_row(); break; }
        return true;
    }
    case SDL_EVENT_MOUSE_WHEEL: if (mode_ == Mode::List && !modal && event.wheel.y != 0) move_row(event.wheel.y > 0 ? -1 : 1); return true;
    case SDL_EVENT_KEY_UP: case SDL_EVENT_TEXT_INPUT: case SDL_EVENT_TEXT_EDITING:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: case SDL_EVENT_MOUSE_BUTTON_UP: return true;
    default: return false;
    }
}

void ProfileScreen::draw(float ui_scale) {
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
    L::begin(mode_ == Mode::Keyboard ? "profile_keyboard" : mode_ == Mode::List ? "profile_list" : "profile_confirm", display);
    ImDrawList *bg = ImGui::GetBackgroundDrawList(), *list = ImGui::GetForegroundDrawList();
    L::backdrop(bg, display, purpose_ == ProfilePurpose::Join ? 215 : 255);   // as the other full screens: the arcade picture must not read through
    const L::Frame f = L::make_frame(display, s, 120, 48);
    const ImRect head = L::column(f.header, 820, s), body = L::column(f.body, 820, s), foot = L::column(f.footer, 820, s);
    L::region("header", head); L::region("body", body); L::region("footer", foot);
    const float cx = std::round((body.Min.x + body.Max.x) * 0.5f);
    const float t = float(now_seconds() - opened_);
    const float in = std::clamp(t / 0.18f, 0.0f, 1.0f);
    const ImU32 hero = hero_colour(player_);
    std::vector<std::array<float, 4>> keys_hit, rows_hit, buttons_hit;

    // ---- Heading: what this is, and for whom.
    {
        const char *title = mode_ == Mode::Confirm ? "New Profile" : heading_of(purpose_);
        const float px = std::round(38 * s);
        const ImVec2 e = theme::title_font()->CalcTextSizeA(px, FLT_MAX, 0, title);
        float y = head.Min.y + std::round(head.GetHeight() * 0.18f);
        L::title(list, "header", "title", ImVec2(cx - e.x * 0.5f, y), title, px, with_alpha(c.text, in), head.GetWidth());
        y += e.y + std::round(4 * s);
        std::string sub;
        if (mode_ == Mode::Keyboard) sub = purpose_ == ProfilePurpose::Online ? "Enter your name: it is your name online too" : purpose_ == ProfilePurpose::NewGame ? "Enter a profile name" : "Enter your hero's name";
        else if (mode_ == Mode::List) sub = purpose_ == ProfilePurpose::Join ? "Choose your hero" : "Choose a profile";
        if (purpose_ == ProfilePurpose::Join && mode_ != Mode::Confirm) sub = "Player " + std::to_string(player_ + 1) + "  \xC2\xB7  " + sub;
        if (!sub.empty()) {
            const ImVec2 se = ui::text_size(sub.c_str(), ui::Font::Semibold, ui::size::kLead);
            L::text(list, "header", "subtitle", ImVec2(cx - std::min(se.x, head.GetWidth()) * 0.5f, y), sub, ui::Font::Semibold, ui::size::kLead,
                    with_alpha(purpose_ == ProfilePurpose::Join ? hero : c.secondary, in), head.GetWidth());
        }
    }

    float y = body.Min.y + std::round(8 * s);
    if (mode_ == Mode::Keyboard) {
        // ---- The name: six boxes, the caret on the next one.
        const float box = std::round(50 * s), gap = std::round(8 * s), w6 = 6 * box + 5 * gap;
        float x = std::round(cx - w6 * 0.5f);
        const bool blink = std::fmod(now_seconds(), 1.0) < 0.6;
        for (size_t i = 0; i < profile::kNameMax; ++i) {
            const ImVec2 a(x, y), b(x + box, y + box * 1.15f);
            const bool caret = i == text_.size();
            list->AddRectFilled(a, b, with_alpha(IM_COL32(16, 12, 18, 235), in), 5 * s);
            list->AddRect(a, b, with_alpha(caret ? c.accent : IM_COL32(92, 74, 66, 255), in), 5 * s, caret ? std::max(1.5f, 2 * s) : std::max(1.0f, s));
            if (i < text_.size()) {
                const char ch[2] = {text_[i] == ' ' ? '\0' : text_[i], 0};
                if (ch[0]) {
                    const float px = std::round(34 * s);
                    const ImVec2 e = theme::title_font()->CalcTextSizeA(px, FLT_MAX, 0, ch);
                    L::title(list, "body", "name:" + std::to_string(i), ImVec2(x + (box - e.x) * 0.5f, y + (box * 1.15f - e.y) * 0.5f), ch, px, with_alpha(hero, in), box);
                }
            } else if (caret && blink) {
                list->AddRectFilled(ImVec2(x + box * 0.25f, b.y - std::round(10 * s)), ImVec2(x + box * 0.75f, b.y - std::round(7 * s)), with_alpha(c.accent, in));
            }
            x += box + gap;
        }
        y += box * 1.15f + std::round(12 * s);
        // Error, or how long the name is.
        {
            const std::string line = !error_.empty() ? error_ : std::to_string(text_.size()) + " of 6  \xC2\xB7  letters, digits and spaces";
            const ImVec2 e = ui::text_size(line.c_str(), ui::Font::Semibold, ui::size::kLead);
            L::text(list, "body", "hint", ImVec2(cx - std::min(e.x, body.GetWidth()) * 0.5f, y), line, ui::Font::Semibold, ui::size::kLead,
                    with_alpha(error_.empty() ? c.secondary : c.danger, in), body.GetWidth());
            y += e.y + std::round(14 * s);
        }
        // ---- The key grid on a stone panel.
        const float kw = std::round(54 * s), kh = std::round(46 * s), kg = std::round(6 * s);
        const float gw = 10 * kw + 9 * kg, gh = 5 * kh + 4 * kg;
        const ImVec2 pa(std::round(cx - gw * 0.5f) - std::round(16 * s), y - std::round(12 * s));
        const ImVec2 pb(pa.x + gw + std::round(32 * s), y + gh + std::round(12 * s));
        theme::stone_panel(list, pa, pb, 4 * s, true, in);
        theme::frame(list, pa, pb);
        const float gx = std::round(cx - gw * 0.5f);
        const auto &k = keys();
        for (size_t i = 0; i < k.size(); ++i) {
            const Key &key = k[i];
            const float x0 = gx + float(key.col) * (kw + kg), y0 = y + float(key.row) * (kh + kg);
            const float x1 = x0 + float(key.span) * kw + float(key.span - 1) * kg, y1 = y0 + kh;
            keys_hit.push_back({x0, y0, x1, y1});
            const bool on = int(i) == key_;
            const bool done_key_ = key.kind == KeyKind::Done;
            const ImU32 fill = on ? with_alpha(ui::fade(c.accent, 0.30f), in) : done_key_ ? with_alpha(IM_COL32(52, 38, 30, 240), in) : with_alpha(IM_COL32(30, 23, 28, 235), in);
            list->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), fill, 4 * s);
            list->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), with_alpha(on ? c.accent : IM_COL32(84, 66, 58, 255), in), 4 * s, on ? std::max(1.5f, 2 * s) : std::max(1.0f, s));
            if (on) L::focus_bar(list, ImRect(ImVec2(x0, y0), ImVec2(x1, y1)), s, 0.35f * in);
            if (key.kind == KeyKind::Char) {
                const char ch[2] = {key.ch, 0};
                const float px = std::round(26 * s);
                const ImVec2 e = theme::title_font()->CalcTextSizeA(px, FLT_MAX, 0, ch);
                L::title(list, "body", std::string("key:") + ch, ImVec2(x0 + (x1 - x0 - e.x) * 0.5f, y0 + (kh - e.y) * 0.5f), ch, px,
                         with_alpha(on ? c.accent : c.text, in), x1 - x0);
            } else {
                const float px = std::round((done_key_ ? 24 : 20) * s);
                const ImVec2 e = theme::title_font()->CalcTextSizeA(px, FLT_MAX, 0, key.label);
                L::title(list, "body", std::string("key:") + key.label, ImVec2(x0 + (x1 - x0 - e.x) * 0.5f, y0 + (kh - e.y) * 0.5f), key.label, px,
                         with_alpha(on ? c.accent : c.text, in), x1 - x0);
            }
        }
    } else if (mode_ == Mode::List) {
        // ---- Heroes: name, best character and level, when last played.
        const float rh = std::round(62 * s), rw = std::min(body.GetWidth(), std::round(620 * s)), x0 = cx - rw * 0.5f;
        const float room = body.Max.y - y - std::round(30 * s);
        const int visible = std::max(1, int(room / rh));
        if (rows_.empty()) {
            const char *none = "No profiles yet. Choose New Profile to start one.";
            const ImVec2 e = ui::text_size(none, ui::Font::Semibold, ui::size::kLead);
            L::text(list, "body", "empty", ImVec2(cx - std::min(e.x, body.GetWidth()) * 0.5f, y + std::round(40 * s)), none, ui::Font::Semibold,
                    ui::size::kLead, with_alpha(c.secondary, in), body.GetWidth());
        } else {
            const float target = float(std::clamp(row_ - visible / 2, 0, std::max(0, int(rows_.size()) - visible)));
            scroll_ += (target - scroll_) * std::min(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
            const int first = std::max(0, int(std::floor(scroll_)));
            const float shown_h = float(std::min<int>(visible, int(rows_.size()))) * rh;
            const ImVec2 pa(x0 - std::round(14 * s), y - std::round(10 * s)), pb(x0 + rw + std::round(14 * s), y + shown_h + std::round(10 * s));
            theme::stone_panel(list, pa, pb, 4 * s, true, in);
            theme::frame(list, pa, pb);
            list->PushClipRect(ImVec2(pa.x, y), ImVec2(pb.x, y + shown_h), true);
            for (int i = first; i < int(rows_.size()) && i <= first + visible; ++i) {
                const Row &r = rows_[size_t(i)];
                const float ry = y + (float(i) - scroll_) * rh;
                rows_hit.resize(rows_.size(), {0, 0, 0, 0});
                rows_hit[size_t(i)] = {x0, std::max(ry, y), x0 + rw, std::min(ry + rh, y + shown_h)};
                const bool on = i == row_;
                if (on) L::focus_bar(list, ImRect(ImVec2(x0, ry + 2 * s), ImVec2(x0 + rw, ry + rh - 2 * s)), s, in);
                const float tpx = std::round(26 * s);
                const ImU32 ink = r.busy ? with_alpha(c.tertiary, in) : on ? with_alpha(c.accent, in) : with_alpha(r.add ? c.secondary : c.text, in);
                const std::string label = r.add ? "+  New Hero" : r.name;
                const ImVec2 e = theme::title_font()->CalcTextSizeA(tpx, FLT_MAX, 0, label.c_str());
                L::title(list, "body", "row:" + label, ImVec2(x0 + std::round(18 * s), ry + (rh - e.y) * 0.5f), label.c_str(), tpx, ink, rw * 0.45f);
                const std::string detail = r.busy ? std::string("Playing now") : r.detail;
                const ImVec2 de = ui::text_size(detail.c_str(), ui::Font::Semibold, ui::size::kBody);
                // Best character and when last played: a column set against the row's right edge.
                const float right = x0 + rw - std::round(16 * s), dr = rw * 0.46f;
                L::text(list, "body", "detail:" + label, ImVec2(right - std::min(de.x, dr), ry + std::round(r.add ? (rh - de.y) * 0.5f : 12 * s)), detail,
                        ui::Font::Semibold, ui::size::kBody, with_alpha(r.busy ? c.tertiary : on ? c.text : c.secondary, in), dr);
                if (!r.when.empty()) {
                    const std::string when = "Played " + r.when;
                    const ImVec2 we = ui::text_size(when.c_str(), ui::Font::Regular, ui::size::kDetail);
                    L::text(list, "body", "when:" + label, ImVec2(right - std::min(we.x, dr), ry + std::round(33 * s)), when, ui::Font::Regular, ui::size::kDetail,
                            with_alpha(c.tertiary, in), dr);
                }
                if (i + 1 < int(rows_.size())) L::rule(list, x0 + std::round(12 * s), x0 + rw - std::round(12 * s), ry + rh, 0.35f * in);
            }
            list->PopClipRect();
            y += shown_h + std::round(16 * s);
            // More saved games than fit: where the cursor is in the list.
            if (int(rows_.size()) > visible) {
                const std::string at = std::to_string(row_ + 1) + " of " + std::to_string(rows_.size());
                const ImVec2 ae = ui::text_size(at.c_str(), ui::Font::Semibold, ui::size::kDetail);
                L::text(list, "body", "position", ImVec2(cx - ae.x * 0.5f, y), at, ui::Font::Semibold, ui::size::kDetail, with_alpha(c.tertiary, in), body.GetWidth());
                y += ae.y + std::round(8 * s);
            }
        }
        if (!error_.empty()) {
            const ImVec2 e = ui::text_size(error_.c_str(), ui::Font::Regular, ui::size::kBody);
            L::text(list, "body", "error", ImVec2(cx - std::min(e.x, body.GetWidth()) * 0.5f, y), error_, ui::Font::Regular, ui::size::kBody, c.danger, body.GetWidth());
        }
    }

    // ---- The question (New Game over a save, or deleting a hero).
    if (mode_ == Mode::Confirm || deleting_) {
        const float pw = std::min(body.GetWidth(), std::round(600 * s)), ph = std::round(190 * s);
        const ImVec2 a(cx - pw * 0.5f, std::round((display.y - ph) * 0.5f)), b(a.x + pw, a.y + ph);
        list->AddRectFilled(ImVec2(0, 0), display, IM_COL32(0, 0, 0, 120));
        theme::stone_panel(list, a, b, 6 * s, true);
        list->AddRect(a, b, ui::fade(c.accent, 0.55f), 6 * s, std::max(1.0f, s));
        L::region("modal", ImRect(a, b));
        const std::string who = deleting_ && !rows_.empty() ? rows_[size_t(row_)].name : std::string();
        const std::string question = deleting_ ? "Delete " + who + "?" : std::string("Start a new profile?");
        const std::string detail = deleting_ ? who + " and all their progress are lost." : std::string("This erases the saved profiles: every hero and all their progress.");
        const ImVec2 q = ui::text_size(question.c_str(), ui::Font::Semibold, ui::size::kLead);
        L::text(list, "modal", "question", ImVec2(cx - std::min(q.x, pw - 32 * s) * 0.5f, a.y + std::round(26 * s)), question, ui::Font::Semibold, ui::size::kLead, c.text, pw - 32 * s);
        const ImVec2 d = ui::text_size(detail.c_str(), ui::Font::Regular, ui::size::kBody);
        L::text(list, "modal", "detail", ImVec2(cx - std::min(d.x, pw - 32 * s) * 0.5f, a.y + std::round(58 * s)), detail, ui::Font::Regular, ui::size::kBody, c.secondary, pw - 32 * s);
        const float bw = std::min(std::round(220 * s), (pw - std::round(60 * s)) * 0.5f), bh = std::round(42 * s), by = b.y - bh - std::round(24 * s);
        const char *labels[2] = {deleting_ ? "Delete" : "Erase and start", deleting_ ? "Keep" : "Keep my save"};
        for (int i = 0; i < 2; ++i) {
            const float bx = i == 0 ? cx - bw - std::round(10 * s) : cx + std::round(10 * s);
            buttons_hit.push_back({bx, by, bx + bw, by + bh});
            const bool on = confirm_ == i;
            list->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), on ? ui::fade(i == 0 ? c.danger : c.accent, 0.24f) : IM_COL32(40, 32, 44, 255), 4 * s);
            if (on) list->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), i == 0 ? c.danger : c.accent, 4 * s, std::max(1.5f, 2 * s));
            const ImVec2 e = ui::text_size(labels[i], ui::Font::Semibold, ui::size::kBody);
            L::text(list, "modal", std::string("button:") + labels[i], ImVec2(bx + std::round((bw - std::min(e.x, bw - 12 * s)) * 0.5f), by + std::round((bh - e.y) * 0.5f)),
                    labels[i], ui::Font::Semibold, ui::size::kBody, on ? c.text : c.secondary, bw - 12 * s);
        }
    }

    // ---- Prompts.
    L::Device dev = L::current_device();
    L::forced_device(dev);
    std::vector<L::Prompt> prompts;
    if (mode_ == Mode::Confirm || deleting_) {
        prompts = {{theme::Prompt::Confirm, -1, "Enter", nullptr, "Select"}, {theme::Prompt::Back, -1, "Esc", nullptr, "Cancel"}};
    } else if (mode_ == Mode::Keyboard) {
        prompts = {{theme::Prompt::Confirm, -1, "A-Z", nullptr, "Type"}, {theme::Prompt::Alternate, -1, "Backspace", nullptr, "Delete"},
                   {theme::Prompt::Extra, -1, "Space", nullptr, "Space"}, {theme::Prompt::Start, -1, "Enter", nullptr, "Done"},
                   {theme::Prompt::Back, -1, "Esc", nullptr, "Back"}};
    } else {
        prompts = {{theme::Prompt::Confirm, -1, "Enter", nullptr, purpose_ == ProfilePurpose::Load ? "Play" : "Select"}};
        if (purpose_ == ProfilePurpose::Load && !rows_.empty()) prompts.push_back({theme::Prompt::Alternate, -1, "Del", nullptr, "Delete"});
        prompts.push_back({theme::Prompt::Back, -1, "Esc", nullptr, "Back"});
    }
    const float ph = std::round(24 * s);
    const float used = L::prompts(nullptr, ImVec2(), ph, foot.GetWidth(), prompts, dev);
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), foot.Min.y + std::round((foot.GetHeight() - ph) * 0.5f)), ph, foot.GetWidth(), prompts, dev);
    L::end();
    key_rects_ = std::move(keys_hit);
    row_rects_ = std::move(rows_hit);
    button_rects_ = std::move(buttons_hit);
}

}  // namespace gdl
