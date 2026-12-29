// The multiplayer screen. Two views:
//   * Browser (not in a lobby): Online / Local network tabs, Quick Play, Host, Join by address and
//     the list of public lobbies with search and a "hide full" filter.
//   * Lobby (in a lobby): the four player slots, Start game for the host, Leave.
// Small dialogs name a new lobby, type an address, change the player name and confirm leaving.
// Pad / keyboard focus is our own (rows of controls); the mouse works everywhere.
#include "multiplayer_screen.h"

#include "layout.h"
#include "menu_theme.h"
#include "party_toasts.h"
#include "pc_menu.h"
#include "user_data_path.h"
#include "ui.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace gdl {
namespace {

namespace L = ui_layout;
namespace theme = menu_theme;
using Action = MultiplayerScreenActionType;

constexpr std::size_t kRecentAddresses = 5;
constexpr unsigned kSlots = 4;

std::string lower(std::string text) {
    for (auto &c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string trim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
}

std::string default_lobby_name(const std::string &player_name) {
    const std::string base = trim(player_name);
    return (base.empty() ? std::string("Player") : base) + "'s game";
}

void ensure_sdl_text_input(bool active) {
    SDL_Window *win = SDL_GetKeyboardFocus();
    if (!win) return;
    if (active && !SDL_TextInputActive(win)) SDL_StartTextInput(win);
}

enum class OskKeyKind { Char, Shift, Space, Clear, Delete, Done };
struct OskKey {
    OskKeyKind kind;
    char lower_ch;
    char upper_ch;
    const char *label;
    int row;
    int col;
    int span;
};

const std::vector<OskKey> &osk_keys() {
    static const std::vector<OskKey> k = [] {
        std::vector<OskKey> v;
        const char *row0 = "1234567890";
        for (int c = 0; c < 10; ++c) v.push_back({OskKeyKind::Char, row0[c], row0[c], nullptr, 0, c, 1});
        const char *row1 = "qwertyuiop";
        for (int c = 0; c < 10; ++c)
            v.push_back({OskKeyKind::Char, row1[c], char(row1[c] - 'a' + 'A'), nullptr, 1, c, 1});
        const char *row2 = "asdfghjkl";
        for (int c = 0; c < 9; ++c)
            v.push_back({OskKeyKind::Char, row2[c], char(row2[c] - 'a' + 'A'), nullptr, 2, c, 1});
        v.push_back({OskKeyKind::Char, '-', '-', nullptr, 2, 9, 1});
        v.push_back({OskKeyKind::Shift, 0, 0, "a/A", 3, 0, 1});
        const char *row3 = "zxcvbnm";
        for (int c = 0; c < 7; ++c)
            v.push_back({OskKeyKind::Char, row3[c], char(row3[c] - 'a' + 'A'), nullptr, 3, c + 1, 1});
        v.push_back({OskKeyKind::Char, '.', '.', nullptr, 3, 8, 1});
        v.push_back({OskKeyKind::Char, ':', ':', nullptr, 3, 9, 1});
        v.push_back({OskKeyKind::Space, ' ', ' ', "Space", 4, 0, 3});
        v.push_back({OskKeyKind::Char, '\'', '\'', nullptr, 4, 3, 1});
        v.push_back({OskKeyKind::Char, '_', '_', nullptr, 4, 4, 1});
        v.push_back({OskKeyKind::Clear, 0, 0, "Clear", 4, 5, 1});
        v.push_back({OskKeyKind::Delete, 0, 0, "Delete", 4, 6, 2});
        v.push_back({OskKeyKind::Done, 0, 0, "Done", 4, 8, 2});
        return v;
    }();
    return k;
}

// The game's player colours: 1 yellow, 2 blue, 3 red, 4 green (party_toasts.h has the same four). A seat has no hero
// class: every player chooses one in the game.
ImU32 slot_color(unsigned player, float alpha = 1.0f) {
    static const ImVec4 colors[kSlots] = {
        {0.95f, 0.78f, 0.25f, 1}, {0.27f, 0.50f, 0.92f, 1},
        {0.86f, 0.24f, 0.20f, 1}, {0.32f, 0.76f, 0.36f, 1}};
    ImVec4 c = colors[player % kSlots];
    c.w = alpha;
    return ImGui::GetColorU32(c);
}

std::filesystem::path prefs_path() {
    std::filesystem::path root;
    // env_path reads the wide environment on Windows: a non-ASCII profile folder survives (getenv is the ANSI form).
    if (auto data = env_path("GDL_DATA_ROOT"); !data.empty()) root = std::move(data);
    else root = user_data_path();   // Windows: %LOCALAPPDATA%\GauntletDL, as before; Linux / macOS: the per-user data folder
    return root.empty() ? root : root / "multiplayer.ini";
}

void ring(ImDrawList *list, const ImRect &r, float rounding) {
    const auto &c = ui::palette();
    const float w = std::max(1.5f, ui::px(2));
    list->AddRect(r.Min - ImVec2(w * 1.5f, w * 1.5f), r.Max + ImVec2(w * 1.5f, w * 1.5f),
                  ui::fade(c.accent, 0.22f), rounding + w * 1.5f, w * 2);
    list->AddRect(r.Min - ImVec2(w * 0.5f, w * 0.5f), r.Max + ImVec2(w * 0.5f, w * 0.5f), c.accent,
                  rounding + w * 0.5f, w);
}

void text_at(ImDrawList *list, ImVec2 at, const std::string &value, ui::Font font, float size, ImU32 color,
             float limit = 0) {
    ui::push_font(font, size);
    const std::string shown = limit > 0 ? ui::fit_end(value, font, size, limit) : value;
    list->AddText(ImVec2(std::round(at.x), std::round(at.y)), color, shown.c_str());
    ui::pop_font();
}

float text_width(const std::string &value, ui::Font font, float size) {
    return ui::text_size(value.c_str(), font, size).x;
}

// Signal bars for a round trip: 3 good, 2 fair, 1 poor, 0 unknown.
void ping_bars(ImDrawList *list, ImVec2 at, float h, int ping_ms) {
    const auto &c = ui::palette();
    const int bars = ping_ms < 0 ? 0 : ping_ms < 80 ? 3 : ping_ms <= 150 ? 2 : 1;
    const ImU32 on = bars == 3 ? c.success : bars == 2 ? c.accent : c.danger;
    const float bw = std::max(2.0f, std::round(h * 0.22f)), gap = std::max(1.0f, std::round(h * 0.14f));
    for (int i = 0; i < 3; ++i) {
        const float bh = h * (0.45f + 0.275f * float(i));
        const ImVec2 a(at.x + float(i) * (bw + gap), at.y + h - bh);
        list->AddRectFilled(a, ImVec2(a.x + bw, at.y + h), i < bars ? on : ui::fade(c.tertiary, 0.35f), 1);
    }
}

} // namespace

bool multiplayer_room_joinable(const MultiplayerRoom &room) {
    return room.compatible && (room.max == 0 || room.members < room.max);
}

bool multiplayer_room_before(const MultiplayerRoom &a, const MultiplayerRoom &b) {
    const bool ja = multiplayer_room_joinable(a), jb = multiplayer_room_joinable(b);
    if (ja != jb) return ja;
    const bool pa = a.ping_ms >= 0, pb = b.ping_ms >= 0;
    if (pa != pb) return pa;
    if (pa && a.ping_ms != b.ping_ms) return a.ping_ms < b.ping_ms;
    if (a.members != b.members) return a.members > b.members;
    if (lower(a.name) != lower(b.name)) return lower(a.name) < lower(b.name);
    return a.id < b.id;
}

const MultiplayerRoom *multiplayer_quick_play_pick(const std::vector<MultiplayerRoom> &rooms, bool lan) {
    const MultiplayerRoom *best = nullptr;
    auto better = [](const MultiplayerRoom &a, const MultiplayerRoom &b) {
        if (a.in_progress != b.in_progress) return !a.in_progress;
        if (a.members != b.members) return a.members > b.members;
        return multiplayer_room_before(a, b); // then the closest host
    };
    for (const auto &room : rooms) {
        if (room.lan != lan || !multiplayer_room_joinable(room)) continue;
        if (!best || better(room, *best)) best = &room;
    }
    return best;
}

MultiplayerScreen::MultiplayerScreen(SnapshotCallback snapshot, ActionCallback action)
    : snapshot_(std::move(snapshot)), action_(std::move(action)) {
    load_prefs();
    refresh();
}

// ---- State ---------------------------------------------------------------------------------

void MultiplayerScreen::refresh() {
    if (snapshot_) state_ = snapshot_();
    if (!initialized_) {
        initialized_ = true;
        if (!state_.eos_available && state_.lan_available) lan_ = true;
        if (!state_.lan_available && state_.eos_available) lan_ = false;
        if (!name_locked_ && !saved_name_.empty() && saved_name_ != state_.player_name) {
            dispatch(Action::SetPlayerName, saved_name_);
            if (snapshot_) state_ = snapshot_();
        }
    }
    if (state_.rooms.size() != last_room_count_) {
        list_updated_ms_ = SDL_GetTicks();
        last_room_count_ = state_.rooms.size();
    }
}

bool MultiplayerScreen::can_launch() const {
    return state_.hosting && !state_.in_game && !state_.members.empty();
}

void MultiplayerScreen::dispatch(Action type, std::string value) {
    if (action_) action_(MultiplayerScreenAction{type, std::move(value)});
    if (type == Action::SearchLan || type == Action::SearchEos) last_search_ms_ = SDL_GetTicks();
}

void MultiplayerScreen::close() {
    if (done_) return;
    done_ = true;
    dispatch(Action::Close);
}

void MultiplayerScreen::search() {
    if (in_room()) return;
    dispatch(lan_ ? Action::SearchLan : Action::SearchEos);
    list_updated_ms_ = SDL_GetTicks();
}

void MultiplayerScreen::select_network(bool lan) {
    if (in_room() || (lan ? !state_.lan_available : !state_.eos_available)) return;
    if (lan_ == lan) return;
    lan_ = lan;
    save_prefs();
    search();
}

void MultiplayerScreen::quick_play() {
    if (in_room() || state_.busy) return;
    if (const auto *room = multiplayer_quick_play_pick(state_.rooms, lan_)) {
        dispatch(Action::Join, room->id);
        return;
    }
    hosted_name_ = lan_ ? std::string{} : default_lobby_name(state_.player_name);
    dispatch(lan_ ? Action::HostLan : Action::HostEos, hosted_name_);
}

void MultiplayerScreen::host() {
    if (in_room() || state_.busy) return;
    std::string name = trim(edit_text_);
    if (name.empty()) name = default_lobby_name(state_.player_name);
    hosted_name_ = host_lan_ ? std::string{} : name;
    lan_ = host_lan_;
    save_prefs();
    dispatch(host_lan_ ? Action::HostLan : Action::HostEos, host_lan_ ? std::string{} : name);
    dialog_ = Dialog::None;
}

void MultiplayerScreen::request_leave() {
    // A host leaving with friends in the room ends their session: ask first.
    unsigned others = 0;
    for (const auto &m : state_.members) others += m.local ? 0 : 1;
    if (state_.hosting && others > 0) {
        open_dialog(Dialog::ConfirmLeave);
        return;
    }
    const bool was_in_game = state_.in_game;
    dispatch(Action::Leave);
    hosted_name_.clear();
    if (was_in_game) done_ = true; // the game returns to the title; nothing more to show here
    else search();
}

void MultiplayerScreen::open_dialog(Dialog dialog) {
    if (dialog_ == Dialog::None) dialog_focus_ = focus_;
    dialog_ = dialog;
    dialog_fresh_ = true;
    focus_ = 0;
    last_rows_.clear();
    const bool pad = L::gamepad_last();
    switch (dialog) {
    case Dialog::Host:
        edit_text_ = default_lobby_name(state_.player_name);
        host_lan_ = lan_;
        want_text_focus_ = !pad && !host_lan_;
        break;
    case Dialog::JoinAddress:
        edit_text_.clear();
        want_text_focus_ = !pad;
        break;
    case Dialog::Name:
        edit_text_ = state_.player_name;
        want_text_focus_ = !pad;
        break;
    default:
        want_text_focus_ = false;
        break;
    }
}

std::vector<MultiplayerRoom> MultiplayerScreen::visible_rooms() const {
    std::vector<MultiplayerRoom> rooms;
    const auto query = lower(trim(filter_));
    for (const auto &room : state_.rooms) {
        if (room.lan != lan_) continue;
        if (hide_full_ && !multiplayer_room_joinable(room)) continue;
        if (!query.empty() && lower(room.name).find(query) == std::string::npos) continue;
        rooms.push_back(room);
    }
    std::sort(rooms.begin(), rooms.end(), multiplayer_room_before);
    return rooms;
}

std::string MultiplayerScreen::current_room_name() const {
    for (const auto &room : state_.rooms)
        if (room.id == state_.current_room_id && !room.name.empty()) return room.name;
    if (!hosted_name_.empty() && state_.hosting) return hosted_name_;
    for (const auto &m : state_.members)
        if (m.owner && !m.name.empty()) return m.name + "'s game";
    return "Lobby";
}

// ---- Preferences: player name, last network and recent addresses ---------------------------

void MultiplayerScreen::load_prefs() {
    const auto path = prefs_path();
    if (path.empty()) return;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        if (key == "name" && !value.empty()) saved_name_ = value.substr(0, 63);
        else if (key == "network") lan_ = value == "lan";
        else if (key == "recent" && !value.empty() && recent_addresses_.size() < kRecentAddresses)
            recent_addresses_.push_back(value.substr(0, 127));
    }
}

void MultiplayerScreen::save_prefs() const {
    const auto path = prefs_path();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto temp = path;   // a path, not path.string(): the prefs folder may hold non-ANSI characters
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "name=" << (saved_name_.empty() ? state_.player_name : saved_name_) << '\n';
        out << "network=" << (lan_ ? "lan" : "online") << '\n';
        for (const auto &a : recent_addresses_) out << "recent=" << a << '\n';
        if (!out) return;
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) std::filesystem::remove(temp, ec);   // never leave the staging file behind
}

void MultiplayerScreen::remember_address(const std::string &address) {
    recent_addresses_.erase(std::remove(recent_addresses_.begin(), recent_addresses_.end(), address),
                            recent_addresses_.end());
    recent_addresses_.insert(recent_addresses_.begin(), address);
    if (recent_addresses_.size() > kRecentAddresses) recent_addresses_.resize(kRecentAddresses);
    save_prefs();
}

// ---- Focus ---------------------------------------------------------------------------------

int MultiplayerScreen::nav(int row) {
    rows_.push_back(row);
    return int(rows_.size()) - 1;
}

void MultiplayerScreen::track_hover(int id) {
    if (!nav_live_) return;
    const auto &io = ImGui::GetIO();
    if (ImGui::IsItemHovered() && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || ImGui::IsMouseClicked(0)))
        focus_ = id;
}

void MultiplayerScreen::apply_move() {
    const Move move = move_;
    move_ = Move::None;
    const int count = int(last_rows_.size());
    if (count == 0) return;
    focus_ = std::clamp(focus_, 0, count - 1);
    if (move == Move::None) return;
    const int row = last_rows_[focus_];
    // Position along the current row.
    int col = 0;
    for (int i = focus_ - 1; i >= 0 && last_rows_[i] == row; --i) ++col;
    auto row_start = [&](int r) {
        for (int i = 0; i < count; ++i) if (last_rows_[i] == r) return i;
        return -1;
    };
    switch (move) {
    case Move::Left:
        if (focus_ > 0 && last_rows_[focus_ - 1] == row) --focus_;
        break;
    case Move::Right:
        if (focus_ + 1 < count && last_rows_[focus_ + 1] == row) ++focus_;
        break;
    case Move::Next: focus_ = (focus_ + 1) % count; break;
    case Move::Prev: focus_ = (focus_ - 1 + count) % count; break;
    case Move::Up:
    case Move::Down: {
        // Nearest row above / below that has controls; keep the column where it can.
        int target = -1;
        for (int i = 0; i < count; ++i) {
            const int r = last_rows_[i];
            if (move == Move::Up ? r < row : r > row) {
                if (target < 0 || (move == Move::Up ? r > target : r < target)) target = r;
            }
        }
        if (target < 0) break;
        const int start = row_start(target);
        int end = start;
        while (end + 1 < count && last_rows_[end + 1] == target) ++end;
        focus_ = std::min(start + col, end);
        break;
    }
    default: break;
    }
    scroll_to_focus_ = true;
    ui::request_frames(2);
}

// ---- On-screen keyboard --------------------------------------------------------------------

void MultiplayerScreen::open_osk(OskTarget target, const std::string &title, const std::string &initial, std::size_t max_len) {
    osk_open_ = true;
    osk_target_ = target;
    osk_title_ = title;
    osk_text_ = initial.substr(0, max_len);
    if (initial.size() > max_len && (static_cast<unsigned char>(initial[max_len]) & 0xC0u) == 0x80u) {
        // The cut fell inside a UTF-8 character: drop its leading part too.
        while (!osk_text_.empty() && (static_cast<unsigned char>(osk_text_.back()) & 0xC0u) == 0x80u) osk_text_.pop_back();
        if (!osk_text_.empty()) osk_text_.pop_back();
    }
    osk_max_ = max_len;
    osk_key_ = 10; // 'Q' / 'q'
    osk_upper_ = osk_text_.empty();
    osk_rects_.clear();
    if (ImGui::GetCurrentContext()) ImGui::ClearActiveID();
    ensure_sdl_text_input(true);
    ui::request_frames(2);
}

void MultiplayerScreen::close_osk(bool accept) {
    if (accept) {
        if (osk_target_ == OskTarget::DialogEdit) edit_text_ = osk_text_;
        else if (osk_target_ == OskTarget::BrowserSearch) filter_ = osk_text_;
    }
    osk_open_ = false;
    osk_target_ = OskTarget::None;
    osk_rects_.clear();
    ui::request_frames(2);
}

void MultiplayerScreen::osk_append(const std::string &utf8) {
    // Whole UTF-8 characters only: a multi-byte character that does not fit is left out, never cut in half.
    for (std::size_t i = 0; i < utf8.size();) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        std::size_t n = 1;
        while (c >= 0xC0u && i + n < utf8.size() && n < 4 && (static_cast<unsigned char>(utf8[i + n]) & 0xC0u) == 0x80u) ++n;
        if (c < 0x20u || c == 0x7Fu) { ++i; continue; }
        if (osk_text_.size() + n > osk_max_) break;
        osk_text_.append(utf8, i, n);
        i += n;
    }
    ui::request_frames(2);
}

void MultiplayerScreen::osk_backspace() {
    if (osk_text_.empty()) return;
    while (!osk_text_.empty() && (static_cast<unsigned char>(osk_text_.back()) & 0xC0u) == 0x80u)
        osk_text_.pop_back();
    if (!osk_text_.empty()) osk_text_.pop_back();
    ui::request_frames(2);
}

void MultiplayerScreen::osk_move(int dx, int dy) {
    const auto &keys = osk_keys();
    if (keys.empty()) return;
    osk_key_ = std::clamp(osk_key_, 0, int(keys.size()) - 1);
    const OskKey &cur = keys[size_t(osk_key_)];
    int best = osk_key_;
    if (dx) {
        std::vector<int> row;
        for (int i = 0; i < int(keys.size()); ++i)
            if (keys[size_t(i)].row == cur.row) row.push_back(i);
        const auto at = std::find(row.begin(), row.end(), osk_key_) - row.begin();
        best = row[size_t((at + dx + int(row.size())) % int(row.size()))];
    } else if (dy) {
        const int rows = 5, target = (cur.row + dy + rows) % rows;
        const float mid = float(cur.col) + float(cur.span) * 0.5f;
        float gap = FLT_MAX;
        for (int i = 0; i < int(keys.size()); ++i) {
            const OskKey &k = keys[size_t(i)];
            if (k.row != target) continue;
            const float d = mid < float(k.col) ? float(k.col) - mid : mid > float(k.col + k.span) ? mid - float(k.col + k.span) : 0.0f;
            if (d < gap) { gap = d; best = i; }
        }
    }
    osk_key_ = best;
    ui::request_frames(2);
}

void MultiplayerScreen::osk_press(int index) {
    const auto &keys = osk_keys();
    if (index < 0 || index >= int(keys.size())) return;
    osk_key_ = index;
    const OskKey &k = keys[size_t(index)];
    switch (k.kind) {
    case OskKeyKind::Char:
        if (osk_text_.size() < osk_max_) {
            osk_text_.push_back(osk_upper_ ? k.upper_ch : k.lower_ch);
            if (osk_upper_ && k.upper_ch >= 'A' && k.upper_ch <= 'Z' && osk_text_.size() == 1)
                osk_upper_ = false; // auto-lowercase after initial capital
        }
        break;
    case OskKeyKind::Shift:
        osk_upper_ = !osk_upper_;
        break;
    case OskKeyKind::Space:
        if (osk_text_.size() < osk_max_) osk_text_.push_back(' ');
        break;
    case OskKeyKind::Clear:
        osk_text_.clear();
        osk_upper_ = true;
        break;
    case OskKeyKind::Delete:
        osk_backspace();
        break;
    case OskKeyKind::Done:
        close_osk(true);
        break;
    }
    ui::request_frames(2);
}

bool MultiplayerScreen::process_osk_event(const SDL_Event &event) {
    switch (event.type) {
    case SDL_EVENT_TEXT_INPUT:
        if (event.text.text) osk_append(event.text.text);
        return true;
    case SDL_EVENT_KEY_DOWN: {
        const auto key = event.key.scancode;
        const bool ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0;
        if (ctrl && key == SDL_SCANCODE_V) {
            if (char *clip = SDL_GetClipboardText()) {
                osk_append(clip);
                SDL_free(clip);
            }
            return true;
        }
        if (key == SDL_SCANCODE_BACKSPACE) { osk_backspace(); return true; }
        if (key == SDL_SCANCODE_LEFT) { osk_move(-1, 0); return true; }
        if (key == SDL_SCANCODE_RIGHT) { osk_move(1, 0); return true; }
        if (key == SDL_SCANCODE_UP) { osk_move(0, -1); return true; }
        if (key == SDL_SCANCODE_DOWN) { osk_move(0, 1); return true; }
        if (!event.key.repeat && (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER)) {
            close_osk(true);
            return true;
        }
        if (!event.key.repeat && key == SDL_SCANCODE_ESCAPE) {
            close_osk(false);
            return true;
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        show_focus_ = true;
        switch (static_cast<SDL_GamepadButton>(event.gbutton.button)) {
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: osk_move(-1, 0); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: osk_move(1, 0); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: osk_move(0, -1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: osk_move(0, 1); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: osk_press(osk_key_); break;
        case SDL_GAMEPAD_BUTTON_EAST: close_osk(false); break;
        case SDL_GAMEPAD_BUTTON_WEST: osk_backspace(); break;
        case SDL_GAMEPAD_BUTTON_NORTH:
            if (osk_text_.size() < osk_max_) { osk_text_.push_back(' '); ui::request_frames(2); }
            break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
            osk_upper_ = !osk_upper_;
            ui::request_frames(2);
            break;
        case SDL_GAMEPAD_BUTTON_START: close_osk(true); break;
        default: break;
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        const int v = event.gaxis.value;
        auto edge = [&](bool now, bool &was, int dx, int dy) { if (now && !was) osk_move(dx, dy); was = now; };
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
            edge(v < -16000, axis_up_, 0, -1);
            edge(v > 16000, axis_down_, 0, 1);
        } else if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
            edge(v < -16000, axis_left_, -1, 0);
            edge(v > 16000, axis_right_, 1, 0);
        }
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        const float x = event.motion.x, y = event.motion.y;
        for (std::size_t i = 0; i < osk_rects_.size(); ++i) {
            const auto &r = osk_rects_[i];
            if (x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1) { osk_key_ = int(i); break; }
        }
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        if (event.button.button == SDL_BUTTON_RIGHT) { close_osk(false); return true; }
        if (event.button.button != SDL_BUTTON_LEFT) return true;
        const float x = event.button.x, y = event.button.y;
        for (std::size_t i = 0; i < osk_rects_.size(); ++i) {
            const auto &r = osk_rects_[i];
            if (x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1) { osk_press(int(i)); return true; }
        }
        return true;
    }
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_EDITING:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        return true;
    default:
        return false;
    }
}

// ---- Input ---------------------------------------------------------------------------------

bool MultiplayerScreen::process_event(const SDL_Event &event) {
    if (osk_open_) return process_osk_event(event);
    const bool typing = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
    auto back = [&] {
        if (dialog_ != Dialog::None) { dialog_ = Dialog::None; focus_ = dialog_focus_; last_rows_.clear(); }
        else if (in_room()) {
            if (state_.in_game) done_ = true;
            else request_leave();
        }
        else close();
    };
    if (event.type == SDL_EVENT_KEY_DOWN) {
        const auto key = event.key.scancode;
        const bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
        if (typing) {
            // Enter confirms the dialog; Up/Down/Tab/Esc cleanly leave the text field; everything else types.
            if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER) {
                release_text_ = true;
                if (dialog_ != Dialog::None && dialog_ != Dialog::ConfirmLeave) activate_ = -2;
                return true;
            }
            if (key == SDL_SCANCODE_ESCAPE) {
                if (!event.key.repeat) release_text_ = true;
                return true;
            }
            if (key == SDL_SCANCODE_UP) { release_text_ = true; move_ = Move::Up; show_focus_ = true; return true; }
            if (key == SDL_SCANCODE_DOWN) { release_text_ = true; move_ = Move::Down; show_focus_ = true; return true; }
            if (key == SDL_SCANCODE_TAB) { release_text_ = true; move_ = shift ? Move::Prev : Move::Next; show_focus_ = true; return true; }
            return false;
        }
        if (key != SDL_SCANCODE_ESCAPE && key != SDL_SCANCODE_F5) show_focus_ = true;
        switch (key) {
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: if (!event.key.repeat) back(); return true;
        case SDL_SCANCODE_UP: move_ = Move::Up; return true;
        case SDL_SCANCODE_DOWN: move_ = Move::Down; return true;
        case SDL_SCANCODE_LEFT: move_ = Move::Left; return true;
        case SDL_SCANCODE_RIGHT: move_ = Move::Right; return true;
        case SDL_SCANCODE_TAB: move_ = shift ? Move::Prev : Move::Next; return true;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
        case SDL_SCANCODE_SPACE:
            if (!event.key.repeat) { activate_ = focus_; activate_from_pad_ = false; }
            return true;
        case SDL_SCANCODE_F5:
            if (dialog_ == Dialog::None) search();
            return true;
        default: return false;
        }
    }
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        refresh();
        show_focus_ = true;
        if (typing) {
            switch (static_cast<SDL_GamepadButton>(event.gbutton.button)) {
            case SDL_GAMEPAD_BUTTON_DPAD_UP: release_text_ = true; move_ = Move::Up; break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: release_text_ = true; move_ = Move::Down; break;
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: release_text_ = true; move_ = Move::Left; break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: release_text_ = true; move_ = Move::Right; break;
            case SDL_GAMEPAD_BUTTON_EAST: release_text_ = true; break;
            case SDL_GAMEPAD_BUTTON_SOUTH:
                release_text_ = true;
                activate_ = focus_;
                activate_from_pad_ = true;
                break;
            case SDL_GAMEPAD_BUTTON_START:
                release_text_ = true;
                if (dialog_ != Dialog::None) activate_ = -2;
                break;
            default: break;
            }
            return true;
        }
        switch (static_cast<SDL_GamepadButton>(event.gbutton.button)) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: move_ = Move::Up; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move_ = Move::Down; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: move_ = Move::Left; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: move_ = Move::Right; break;
        case SDL_GAMEPAD_BUTTON_SOUTH: activate_ = focus_; activate_from_pad_ = true; break;
        case SDL_GAMEPAD_BUTTON_EAST: back(); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
            if (dialog_ == Dialog::None) select_network(false);
            else if (dialog_ == Dialog::Host && state_.eos_available) host_lan_ = false;
            break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
            if (dialog_ == Dialog::None) select_network(true);
            else if (dialog_ == Dialog::Host && state_.lan_available) host_lan_ = true;
            break;
        case SDL_GAMEPAD_BUTTON_WEST:
            if (dialog_ == Dialog::None && !in_room()) quick_play();
            break;
        case SDL_GAMEPAD_BUTTON_NORTH:
            if (dialog_ == Dialog::None && !in_room()) search();
            break;
        case SDL_GAMEPAD_BUTTON_START:
            if (dialog_ != Dialog::None) activate_ = -2;
            else if (in_room()) { if (can_launch()) dispatch(Action::Launch); }
            else open_dialog(Dialog::Host);
            break;
        default: break;
        }
        return true;
    }
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        const int v = event.gaxis.value;
        auto edge = [&](bool now, bool &was, Move m) { if (now && !was) move_ = m; was = now; };
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
            edge(v < -16000, axis_up_, Move::Up);
            edge(v > 16000, axis_down_, Move::Down);
        } else if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
            edge(v < -16000, axis_left_, Move::Left);
            edge(v > 16000, axis_right_, Move::Right);
        }
        if (move_ != Move::None) show_focus_ = true;
        return true;
    }
    return event.type == SDL_EVENT_GAMEPAD_BUTTON_UP || event.type == SDL_EVENT_GAMEPAD_ADDED ||
           event.type == SDL_EVENT_GAMEPAD_REMOVED;
}

// ---- Drawing -------------------------------------------------------------------------------

void MultiplayerScreen::draw(float ui_scale) {
    refresh();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;

    theme::ensure_loaded(pc_menu_host_info().disk_image);
    theme::apply();
    ui::set_dark(true);
    const float scale = L::scale_for(display, ui_scale);
    ui::apply_style(scale);
    ui::begin_frame(ImGui::GetIO().DeltaTime);

    if (!initial_search_) {
        initial_search_ = true;
        if (!in_room()) search();
    }
    // Online browser: re-query every 10 s. LAN discovery already repeats every second.
    if (!lan_ && state_.eos_available && !in_room() && !state_.busy && dialog_ == Dialog::None &&
        !ImGui::IsAnyItemActive() && SDL_GetTicks() - last_search_ms_ >= 10000)
        search();

    if (in_room() != was_in_room_) {
        was_in_room_ = in_room();
        last_rows_.clear();
        lobby_focused_ = false;
        browser_focused_ = false;
        if (osk_open_) close_osk(false);
        // A dialog that was up belongs to the other view: "Host" or "Join by address" when a join went through,
        // "Close the lobby?" when the lobby ended by itself.
        if (!dialog_fresh_) dialog_ = Dialog::None;
    }

    if (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0) show_focus_ = false;
    // Focus moves use the layout drawn last frame; the controls register again as they draw.
    if (!osk_open_) apply_move();
    rows_.clear();

    L::begin("multiplayer", display);
    L::backdrop(ImGui::GetBackgroundDrawList(), display, 255);

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##gdl_multiplayer", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    // With a dialog or OSK open the screen underneath draws but takes no focus.
    const Dialog drawn_dialog = dialog_;
    const bool modal = dialog_ != Dialog::None;
    const bool suppress_under = modal || osk_open_;
    if (suppress_under) ImGui::BeginDisabled();
    std::vector<int> saved_rows;
    if (suppress_under) { saved_rows.swap(rows_); nav_live_ = false; }
    if (in_room()) draw_lobby(scale);
    else draw_browser(scale);
    if (suppress_under) { rows_.swap(saved_rows); ImGui::EndDisabled(); nav_live_ = true; }
    ImGui::End();
    ImGui::PopStyleVar();

    if (modal) {
        if (osk_open_) { ImGui::BeginDisabled(); nav_live_ = false; }
        draw_dialog(scale);
        if (osk_open_) { ImGui::EndDisabled(); nav_live_ = true; }
    }
    if (osk_open_) draw_osk(scale);
    if (ImGui::GetIO().WantTextInput || osk_open_) ensure_sdl_text_input(true);

    // When a dialog opened or closed this frame the controls registered belong to two layouts:
    // drop them and let the next frame register the screen now shown.
    if (dialog_ != drawn_dialog) last_rows_.clear();
    else if (!osk_open_) {
        last_rows_ = rows_;
        if (!last_rows_.empty()) focus_ = std::clamp(focus_, 0, int(last_rows_.size()) - 1);
        if (default_focus_ >= 0 && default_focus_ < int(last_rows_.size())) focus_ = default_focus_;
        default_focus_ = -1;
    }
    activate_ = -1;
    activate_from_pad_ = false;
    scroll_to_focus_ = false;
    L::end();
}

void MultiplayerScreen::draw_browser(float scale) {
    const auto &c = ui::palette();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList *list = ImGui::GetWindowDrawList();
    const L::Frame frame = L::make_frame(display, scale, 64, 44);
    const ImRect header = L::column(frame.header, 1180, scale);
    const ImRect body = L::column(frame.body, 1180, scale);
    const ImRect footer = L::column(frame.footer, 1180, scale);
    L::region("header", header);
    L::region("body", body);
    L::region("footer", footer);
    const bool show = show_focus_;
    const bool idle = !state_.busy;
    const float cx = std::round(header.GetCenter().x);

    // ---- Header: the heading, and below it only what is happening right now (searching, an error).
    {
        const ImVec2 e = L::heading(list, "header", "title", cx, header.Min.y, "Multiplayer", std::round(36 * scale), header.GetWidth() * 0.5f);
        if (!state_.status.empty() || state_.busy) {
            const std::string status = state_.status.empty() ? std::string(lan_ ? "Looking for games on your network" : "Searching for lobbies") : state_.status;
            const float sw = text_width(status, ui::Font::Regular, ui::size::kDetail) + (state_.busy ? ui::px(20) : 0);
            const float sy = header.Min.y + e.y + ui::px(4);
            if (state_.busy) ui::spinner(ImVec2(cx - sw * 0.5f + ui::px(6), sy + ui::px(8)), ui::px(5), c.accent);
            L::text(list, "header", "status", ImVec2(cx - sw * 0.5f + (state_.busy ? ui::px(20) : 0), sy), status, ui::Font::Regular,
                    ui::size::kDetail, state_.busy ? c.accent : c.secondary, header.GetWidth() * 0.6f);
        }
    }

    // ---- Network switch (left) and who you play as (right).
    float y = body.Min.y + ui::px(4);
    const float bar_h = ui::px(40);
    {
        const char *labels[2] = {"Online", "Local network"};
        const bool available[2] = {state_.eos_available, state_.lan_available};
        float tw[2];
        for (int i = 0; i < 2; ++i) tw[i] = text_width(labels[i], ui::Font::Semibold, ui::size::kLead) + ui::px(44);
        const ImRect seg(ImVec2(body.Min.x, y), ImVec2(body.Min.x + tw[0] + tw[1] + ui::px(8), y + bar_h));
        list->AddRectFilled(seg.Min, seg.Max, IM_COL32(12, 9, 10, 230), bar_h * 0.5f);
        list->AddRect(seg.Min, seg.Max, ui::fade(c.separator, 0.9f), bar_h * 0.5f, std::max(1.0f, ui::px(1)));
        float x = seg.Min.x + ui::px(4);
        for (int i = 0; i < 2; ++i) {
            const bool lan = i == 1, selected = lan_ == lan;
            const ImRect r(ImVec2(x, seg.Min.y + ui::px(4)), ImVec2(x + tw[i], seg.Max.y - ui::px(4)));
            ImGui::SetCursorScreenPos(r.Min);
            ImGui::PushID(labels[i]);
            const int id = nav(1);
            const bool pressed = ImGui::InvisibleButton("##net", r.GetSize());
            track_hover(id);
            ImGui::PopID();
            const bool hot = ImGui::IsItemHovered() || (focused(id) && show);
            if (selected) {
                list->AddRectFilledMultiColor(r.Min + ImVec2(r.GetHeight() * 0.3f, 0), r.Max - ImVec2(r.GetHeight() * 0.3f, 0),
                                              IM_COL32(120, 82, 34, 255), IM_COL32(120, 82, 34, 255), IM_COL32(74, 46, 18, 255), IM_COL32(74, 46, 18, 255));
                list->AddRectFilled(r.Min, ImVec2(r.Min.x + r.GetHeight() * 0.6f, r.Max.y), IM_COL32(97, 64, 26, 255), r.GetHeight() * 0.5f, ImDrawFlags_RoundCornersLeft);
                list->AddRectFilled(ImVec2(r.Max.x - r.GetHeight() * 0.6f, r.Min.y), r.Max, IM_COL32(97, 64, 26, 255), r.GetHeight() * 0.5f, ImDrawFlags_RoundCornersRight);
                list->AddRect(r.Min, r.Max, ui::fade(c.accent, 0.85f), r.GetHeight() * 0.5f, std::max(1.0f, ui::px(1.2f)));
            } else if (hot) list->AddRectFilled(r.Min, r.Max, IM_COL32(255, 220, 160, 18), r.GetHeight() * 0.5f);
            const float lw = text_width(labels[i], ui::Font::Semibold, ui::size::kLead);
            L::text(list, "body", std::string("network:") + labels[i], ImVec2(r.GetCenter().x - lw * 0.5f, r.Min.y + std::round((r.GetHeight() - ui::px(16)) * 0.5f)),
                    labels[i], ui::Font::Semibold, ui::size::kLead,
                    !available[i] ? ui::fade(c.tertiary, 0.6f) : selected ? IM_COL32(255, 238, 200, 255) : c.secondary);
            if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
            if ((pressed || activated(id)) && available[i] && idle) select_network(lan);
            x += tw[i];
        }
        // Playing as: the name in gold, a quill to change it.
        const std::string name = state_.player_name.empty() ? "Player" : state_.player_name;
        const float nw = text_width(name, ui::Font::Semibold, ui::size::kLead);
        const float lw = text_width("Playing as", ui::Font::Regular, ui::size::kDetail);
        const bool chip_live = !name_locked_ || hero_change_;   // locked name: the chip changes hero instead
        const float w = lw + nw + ui::px(!chip_live ? 40 : 62);
        const ImRect chip(ImVec2(body.Max.x - w, y), ImVec2(body.Max.x, y + bar_h));
        int id = -1;
        bool pressed = false;
        if (chip_live) {
            ImGui::SetCursorScreenPos(chip.Min);
            id = nav(1);
            pressed = ImGui::InvisibleButton("##name-chip", chip.GetSize());
            track_hover(id);
        }
        const bool hot = chip_live && (ImGui::IsItemHovered() || (focused(id) && show));
        list->AddRectFilled(chip.Min, chip.Max, hot ? IM_COL32(48, 34, 28, 235) : IM_COL32(12, 9, 10, 210), bar_h * 0.5f);
        list->AddRect(chip.Min, chip.Max, ui::fade(hot ? c.accent : c.separator, 0.9f), bar_h * 0.5f, std::max(1.0f, ui::px(1)));
        const float ty = chip.Min.y + std::round((bar_h - ui::px(16)) * 0.5f);
        text_at(list, ImVec2(chip.Min.x + ui::px(18), ty + ui::px(2)), "Playing as", ui::Font::Regular, ui::size::kDetail, c.tertiary);
        text_at(list, ImVec2(chip.Min.x + ui::px(26) + lw, ty), name, ui::Font::Semibold, ui::size::kLead, c.accent);
        if (chip_live) {   // a small quill
            const ImVec2 q(chip.Max.x - ui::px(24), chip.GetCenter().y);
            const float s = ui::px(7);
            list->AddLine(q + ImVec2(-s, s), q + ImVec2(s * 0.8f, -s * 0.8f), hot ? c.accent : c.secondary, std::max(1.0f, ui::px(1.6f)));
            list->AddTriangleFilled(q + ImVec2(-s, s), q + ImVec2(-s * 0.55f, s * 0.2f), q + ImVec2(-s * 0.2f, s * 0.55f), hot ? c.accent : c.secondary);
        }
        if (chip_live && focused(id) && show) ring(list, chip, bar_h * 0.5f);
        L::item("body", "player-name", chip);
        if (chip_live && (pressed || activated(id))) {
            if (name_locked_) dispatch(Action::ChangeHero);
            else open_dialog(Dialog::Name);
        }
        y += bar_h + ui::px(18);
    }

    // ---- What to do: Quick Play (the obvious choice, in gold), Host, Join by address (LAN).
    int quick_id = -1;
    {
        struct Card { const char *title; int kind; };
        std::vector<Card> cards = {{"Quick Play", 0}, {"Host a lobby", 1}};
        if (lan_) cards.push_back({"Join by address", 2});
        const float h = ui::px(62), gap = ui::px(14);
        const float w = (body.GetWidth() - gap * float(cards.size() - 1)) / float(cards.size());
        for (std::size_t i = 0; i < cards.size(); ++i) {
            const auto &card = cards[i];
            const ImRect r(ImVec2(std::round(body.Min.x + float(i) * (w + gap)), y), ImVec2(std::round(body.Min.x + float(i) * (w + gap) + w), y + h));
            ImGui::SetCursorScreenPos(r.Min);
            ImGui::PushID(int(i));
            const int id = nav(2);
            if (card.kind == 0) quick_id = id;
            const bool pressed = ImGui::InvisibleButton("##card", r.GetSize());
            track_hover(id);
            const bool hot = ImGui::IsItemHovered() || (focused(id) && show);
            const bool enabled = idle;
            const float t = ui::animate(ImGui::GetItemID() + 1, hot ? 1.0f : 0.0f, 18.0f);
            if (card.kind == 0) {
                const ImU32 top = ui::mix(IM_COL32(112, 74, 28, 255), IM_COL32(150, 100, 36, 255), t);
                const ImU32 bottom = ui::mix(IM_COL32(52, 30, 12, 255), IM_COL32(76, 46, 16, 255), t);
                list->AddRectFilled(r.Min, r.Max, bottom, ui::px(6));
                list->AddRectFilledMultiColor(r.Min + ImVec2(ui::px(2), ui::px(2)), r.Max - ImVec2(ui::px(2), ui::px(2)), top, top, bottom, bottom);
                list->AddRect(r.Min, r.Max, ui::fade(c.accent, 0.75f + 0.25f * t), ui::px(6), std::max(1.0f, ui::px(1.5f)));
            } else {
                theme::stone_panel(list, r.Min, r.Max, ui::px(6), true, 0.95f);
                if (hot) list->AddRect(r.Min, r.Max, ui::fade(c.accent, 0.35f + 0.4f * t), ui::px(6), std::max(1.0f, ui::px(1.2f)));
            }
            // Icon: a play triangle, a banner plus, or an arrow; then the title in the game's lettering.
            const ImVec2 ic(r.Min.x + ui::px(32), r.GetCenter().y);
            const ImU32 ink = card.kind == 0 ? IM_COL32(255, 236, 196, 255) : c.accent;
            const float s = ui::px(10);
            if (card.kind == 0) {
                list->AddTriangleFilled(ic + ImVec2(-s * 0.7f, -s), ic + ImVec2(-s * 0.7f, s), ic + ImVec2(s, 0), ink);
            } else if (card.kind == 1) {
                list->AddLine(ic - ImVec2(s, 0), ic + ImVec2(s, 0), ink, ui::px(2.5f));
                list->AddLine(ic - ImVec2(0, s), ic + ImVec2(0, s), ink, ui::px(2.5f));
            } else {
                list->AddLine(ic - ImVec2(s, 0), ic + ImVec2(s * 0.8f, 0), ink, ui::px(2.5f));
                list->AddTriangleFilled(ic + ImVec2(s * 0.3f, -s * 0.7f), ic + ImVec2(s * 0.3f, s * 0.7f), ic + ImVec2(s * 1.2f, 0), ink);
            }
            const float tpx = std::round(23 * scale);
            const ImVec2 te = theme::title_font()->CalcTextSizeA(tpx, FLT_MAX, 0, card.title);
            L::title(list, "body", std::string("card:") + card.title, ImVec2(r.Min.x + ui::px(58), std::round(r.GetCenter().y - te.y * 0.5f)), card.title, tpx,
                     card.kind == 0 ? IM_COL32(255, 240, 210, 255) : hot ? c.text : ui::fade(c.text, 0.88f), r.Max.x - r.Min.x - ui::px(70));
            if (!enabled) list->AddRectFilled(r.Min, r.Max, IM_COL32(8, 6, 6, 130), ui::px(6));
            if (focused(id) && show) ring(list, r, ui::px(6));
            ImGui::PopID();
            if ((pressed || activated(id)) && enabled) {
                if (card.kind == 0) quick_play();
                else if (card.kind == 1) open_dialog(Dialog::Host);
                else open_dialog(Dialog::JoinAddress);
            }
        }
        y += h + ui::px(22);
    }
    if (!browser_focused_ && quick_id >= 0) { default_focus_ = quick_id; browser_focused_ = true; }

    // ---- The lobby list: heading with a count, search, the full filter and refresh on the right.
    const auto rooms = visible_rooms();
    {
        unsigned total = 0;
        for (const auto &room : state_.rooms) total += room.lan == lan_ ? 1 : 0;
        const char *heading = lan_ ? "Games on your network" : "Public lobbies";
        const float hpx = std::round(22 * scale);
        const ImVec2 he = theme::title_font()->CalcTextSizeA(hpx, FLT_MAX, 0, heading);
        L::title(list, "body", "heading", ImVec2(body.Min.x, y + std::round((ui::px(36) - he.y) * 0.5f)), heading, hpx, c.text);
        const std::string count = std::to_string(rooms.size()) + (rooms.size() == total ? "" : " of " + std::to_string(total));
        const float cw = text_width(count, ui::Font::Semibold, ui::size::kDetail) + ui::px(16);
        const ImRect badge(ImVec2(body.Min.x + he.x + ui::px(12), y + ui::px(8)), ImVec2(body.Min.x + he.x + ui::px(12) + cw, y + ui::px(28)));
        list->AddRectFilled(badge.Min, badge.Max, ui::fade(c.accent, 0.16f), badge.GetHeight() * 0.5f);
        list->AddRect(badge.Min, badge.Max, ui::fade(c.accent, 0.45f), badge.GetHeight() * 0.5f);
        text_at(list, badge.Min + ImVec2(ui::px(8), ui::px(3)), count, ui::Font::Semibold, ui::size::kDetail, c.accent);

        // Toolbar on the right: compute positions right-to-left, then register & draw left-to-right
        // so D-pad / arrow navigation matches visual order (Search -> Hide full -> Refresh).
        const float rh = 36, refresh_w = 36;
        const char *full_label = "Hide full";
        const float full_w = text_width(full_label, ui::Font::Semibold, ui::size::kBody) + ui::px(46);
        const ImRect rr(ImVec2(body.Max.x - ui::px(refresh_w), y), ImVec2(body.Max.x, y + ui::px(rh)));
        const ImRect tr(ImVec2(rr.Min.x - ui::px(10) - full_w, y), ImVec2(rr.Min.x - ui::px(10), y + ui::px(rh)));
        const float search_right = tr.Min.x - ui::px(10);
        const float search_w = std::max(120.0f, std::min(300.0f, (search_right - body.Min.x) / scale - he.x / scale - cw / scale - 40.0f));
        const ImRect sr(ImVec2(search_right - ui::px(search_w), y), ImVec2(search_right, y + ui::px(rh)));
        {
            ImGui::SetCursorScreenPos(sr.Min);
            const int id = nav(3);
            std::array<char, 96> buffer{};
            std::snprintf(buffer.data(), buffer.size(), "%s", filter_.c_str());
            const ImGuiID field = ImGui::GetCurrentWindow()->GetID("##lobby-search");
            if (activated(id)) {
                if (activate_from_pad_) open_osk(OskTarget::BrowserSearch, "Search lobbies", filter_, 95);
                else { ImGui::SetKeyboardFocusHere(); ensure_sdl_text_input(true); }
            }
            if (release_text_ && ImGui::GetActiveID() == field) { ImGui::ClearActiveID(); release_text_ = false; }
            if (ui::search_box("##lobby-search", buffer.data(), buffer.size(), "Search", search_w)) filter_ = buffer.data();
            if (ImGui::IsMouseHoveringRect(sr.Min, sr.Max) && (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0)) focus_ = id;
            if (focused(id) && show && ImGui::GetActiveID() != field) ring(list, sr, ui::px(10));
            L::item("body", "lobby-search", sr);
        }
        {
            ImGui::SetCursorScreenPos(tr.Min);
            const int id = nav(3);
            const bool pressed = ImGui::InvisibleButton("##full", tr.GetSize());
            track_hover(id);
            const bool hot = ImGui::IsItemHovered() || (focused(id) && show);
            list->AddRectFilled(tr.Min, tr.Max, hot ? IM_COL32(48, 34, 28, 235) : IM_COL32(12, 9, 10, 210), tr.GetHeight() * 0.5f);
            list->AddRect(tr.Min, tr.Max, ui::fade(hide_full_ || hot ? c.accent : c.separator, 0.9f), tr.GetHeight() * 0.5f, std::max(1.0f, ui::px(1)));
            // A check box: a gem when on.
            const ImVec2 bc(tr.Min.x + ui::px(18), tr.GetCenter().y);
            list->AddRect(bc - ImVec2(ui::px(6), ui::px(6)), bc + ImVec2(ui::px(6), ui::px(6)), hide_full_ ? c.accent : c.tertiary, ui::px(2), std::max(1.0f, ui::px(1.3f)));
            if (hide_full_) theme::gem(list, bc, ui::px(4.5f), c.accent);
            text_at(list, ImVec2(tr.Min.x + ui::px(32), tr.Min.y + std::round((tr.GetHeight() - ui::px(15)) * 0.5f)), full_label, ui::Font::Semibold, ui::size::kBody,
                    hide_full_ ? c.text : c.secondary);
            if (focused(id) && show) ring(list, tr, tr.GetHeight() * 0.5f);
            L::item("body", "filter:full", tr);
            if (pressed || activated(id)) hide_full_ = !hide_full_;
        }
        {
            ImGui::SetCursorScreenPos(rr.Min);
            const int rid = nav(3);
            const bool pressed = ImGui::InvisibleButton("##refresh", rr.GetSize());
            track_hover(rid);
            const bool hot = ImGui::IsItemHovered() || (focused(rid) && show);
            list->AddRectFilled(rr.Min, rr.Max, hot ? IM_COL32(48, 34, 28, 235) : IM_COL32(12, 9, 10, 210), rr.GetHeight() * 0.5f);
            list->AddRect(rr.Min, rr.Max, ui::fade(hot ? c.accent : c.separator, 0.9f), rr.GetHeight() * 0.5f, std::max(1.0f, ui::px(1)));
            // Circular arrow, turning while a search runs.
            const ImVec2 cc = rr.GetCenter();
            const float rad = ui::px(8), spin = state_.busy ? float(ImGui::GetTime()) * 6.0f : 0.0f;
            list->PathArcTo(cc, rad, spin + 0.6f, spin + 5.4f, 18);
            list->PathStroke(hot || state_.busy ? c.accent : c.secondary, std::max(1.0f, ui::px(1.8f)));
            const ImVec2 tip(cc.x + rad * std::cos(spin + 0.6f), cc.y + rad * std::sin(spin + 0.6f));
            list->AddTriangleFilled(tip + ImVec2(ui::px(-4), ui::px(-1)), tip + ImVec2(ui::px(4), ui::px(-1)), tip + ImVec2(0, ui::px(5)),
                                    hot || state_.busy ? c.accent : c.secondary);
            if (focused(rid) && show) ring(list, rr, rr.GetHeight() * 0.5f);
            L::item("body", "button:Refresh", rr);
            if ((pressed || activated(rid)) && idle) search();
        }
        y += ui::px(48);
    }
    // The table: a framed obsidian panel, quiet column titles, one row per lobby.
    const ImRect area(ImVec2(body.Min.x, y), ImVec2(body.Max.x, body.Max.y));
    theme::stone_panel(list, area.Min, area.Max, ui::px(6), false, 0.92f);
    theme::frame(list, area.Min, area.Max);
    const float col_ping = area.Max.x - ui::px(500), col_players = area.Max.x - ui::px(390), col_status = area.Max.x - ui::px(232);
    const ImU32 head_ink = ui::fade(c.tertiary, 0.95f);
    text_at(list, ImVec2(area.Min.x + ui::px(26), area.Min.y + ui::px(14)), "LOBBY", ui::Font::Semibold, ui::size::kSmall, head_ink);
    text_at(list, ImVec2(col_ping, area.Min.y + ui::px(14)), "PING", ui::Font::Semibold, ui::size::kSmall, head_ink);
    text_at(list, ImVec2(col_players, area.Min.y + ui::px(14)), "HEROES", ui::Font::Semibold, ui::size::kSmall, head_ink);
    text_at(list, ImVec2(col_status, area.Min.y + ui::px(14)), "STATUS", ui::Font::Semibold, ui::size::kSmall, head_ink);
    L::rule(list, area.Min.x + ui::px(20), area.Max.x - ui::px(20), area.Min.y + ui::px(38), 0.3f);

    const ImRect inner(ImVec2(area.Min.x + ui::px(12), area.Min.y + ui::px(46)), ImVec2(area.Max.x - ui::px(12), area.Max.y - ui::px(12)));
    ImGui::SetCursorScreenPos(inner.Min);
    ImGui::BeginChild("##lobbies", inner.GetSize(), ImGuiChildFlags_None, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav);
    ImDrawList *rl = ImGui::GetWindowDrawList();
    if (rooms.empty()) {
        const ImVec2 center = inner.GetCenter();
        std::string title, detail;
        if (state_.busy) { title = lan_ ? "Looking for games..." : "Searching for lobbies..."; }
        else if (!filter_.empty() || hide_full_) { title = "No lobbies match"; detail = "Clear the search or show full lobbies."; }
        else if (lan_ && !state_.lan_available) { title = "Local network unavailable"; detail = "Check your network connection."; }
        else if (!lan_ && !state_.eos_available) { title = "Online play unavailable"; detail = "Try Local network instead."; }
        else { title = lan_ ? "No games on your network yet" : "No public lobbies right now";
               detail = "Host one and others will see it here."; }
        if (state_.busy) ui::spinner(ImVec2(center.x, center.y - ui::px(44)), ui::px(12), c.accent);
        const float tpx = std::round(24 * scale);
        const ImVec2 te = theme::title_font()->CalcTextSizeA(tpx, FLT_MAX, 0, title.c_str());
        L::title(rl, "body", "empty", ImVec2(center.x - te.x * 0.5f, center.y - te.y), title.c_str(), tpx, c.text);
        if (!detail.empty()) {
            const float dw = text_width(detail, ui::Font::Regular, ui::size::kBody);
            text_at(rl, ImVec2(center.x - dw * 0.5f, center.y + ui::px(8)), detail, ui::Font::Regular, ui::size::kBody, c.secondary);
        }
    }
    const float row_h = ui::px(50);
    for (std::size_t i = 0; i < rooms.size(); ++i) {
        const auto &room = rooms[i];
        ImGui::PushID(room.id.c_str());
        L::Hideable hide;   // a row cut by the table's edge is hidden whole (the edge fades)
        hide.begin();
        const int id = nav(10 + int(i));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImRect r(at, ImVec2(at.x + ImGui::GetContentRegionAvail().x, at.y + row_h));
        const bool pressed = ImGui::InvisibleButton("##row", r.GetSize());
        track_hover(id);
        if (focused(id) && scroll_to_focus_) ImGui::SetScrollHereY(0.5f);
        const bool joinable = multiplayer_room_joinable(room);
        const bool hot = ImGui::IsItemHovered() || (focused(id) && show);
        if (i % 2) rl->AddRectFilled(r.Min, r.Max, IM_COL32(255, 230, 190, 7), ui::px(4));
        if (hot) L::focus_bar(rl, r, scale, 0.9f);
        const ImU32 ink = joinable ? c.text : c.tertiary;
        const std::string name = room.name.empty() ? "Unnamed lobby" : room.name;
        const float name_room = col_ping - r.Min.x - ui::px(30);
        if (room.compatible) {
            text_at(rl, ImVec2(r.Min.x + ui::px(16), r.GetCenter().y - ui::px(9)), name, ui::Font::Semibold, ui::size::kLead, ink, name_room);
        } else {   // only a lobby that cannot be joined says why
            text_at(rl, ImVec2(r.Min.x + ui::px(16), r.Min.y + ui::px(7)), name, ui::Font::Semibold, ui::size::kLead, ink, name_room);
            text_at(rl, ImVec2(r.Min.x + ui::px(16), r.Min.y + ui::px(28)), "Different game version", ui::Font::Regular, ui::size::kDetail, c.danger, name_room);
        }
        // Ping to the host: bars, and the milliseconds once measured.
        ping_bars(rl, ImVec2(col_ping, r.GetCenter().y - ui::px(9)), ui::px(18), room.ping_ms);
        if (room.ping_ms >= 0)
            text_at(rl, ImVec2(col_ping + ui::px(24), r.GetCenter().y - ui::px(8)), std::to_string(room.ping_ms) + " ms", ui::Font::Regular,
                    ui::size::kDetail, c.secondary);
        // One gem per seat, in the hero's colour when taken.
        const unsigned max = room.max == 0 ? kSlots : room.max;
        for (unsigned s = 0; s < std::min(max, 8u); ++s) {
            const ImVec2 pc(col_players + ui::px(8) + float(s) * ui::px(22), r.GetCenter().y);
            if (s < room.members) theme::gem(rl, pc, ui::px(7.5f), slot_color(s, joinable ? 1.0f : 0.5f));
            else {
                const ImVec2 p[4] = {pc + ImVec2(0, -ui::px(7)), pc + ImVec2(ui::px(5.6f), 0), pc + ImVec2(0, ui::px(7)), pc + ImVec2(-ui::px(5.6f), 0)};
                rl->AddPolyline(p, 4, ui::fade(c.tertiary, 0.6f), std::max(1.0f, ui::px(1.2f)), ImDrawFlags_Closed);
            }
        }
        // Status, in words and colour.
        const char *state_text = !room.compatible ? "Incompatible" : !joinable ? "Full" : room.in_progress ? "In game" : "Open";
        const ImU32 pill = !room.compatible ? c.danger : !joinable ? c.tertiary : room.in_progress ? c.accent : c.success;
        rl->AddCircleFilled(ImVec2(col_status + ui::px(5), r.GetCenter().y), ui::px(3.5f), pill);
        text_at(rl, ImVec2(col_status + ui::px(16), r.GetCenter().y - ui::px(8)), state_text, ui::Font::Semibold, ui::size::kBody, pill);
        // Join: shown on the row under the cursor (the whole row is the button).
        if (joinable && hot) {
            const char *join = room.in_progress ? "Drop in" : "Join";
            const float jw = text_width(join, ui::Font::Semibold, ui::size::kBody) + ui::px(36);
            const ImRect jr(ImVec2(r.Max.x - jw - ui::px(10), r.GetCenter().y - ui::px(15)), ImVec2(r.Max.x - ui::px(10), r.GetCenter().y + ui::px(15)));
            rl->AddRectFilledMultiColor(jr.Min, jr.Max, IM_COL32(150, 100, 36, 255), IM_COL32(150, 100, 36, 255), IM_COL32(92, 56, 20, 255), IM_COL32(92, 56, 20, 255));
            rl->AddRect(jr.Min, jr.Max, c.accent, ui::px(3), std::max(1.0f, ui::px(1.2f)));
            text_at(rl, jr.Min + ImVec2(ui::px(18), std::round((jr.GetHeight() - ui::px(15)) * 0.5f)), join, ui::Font::Semibold, ui::size::kBody,
                    IM_COL32(255, 240, 210, 255));
        }
        L::item("body", "room:" + room.id, r);
        hide.end(r.Min.y, r.Max.y, "room:" + room.id);
        ImGui::PopID();
        if ((pressed || activated(id)) && joinable && idle) dispatch(Action::Join, room.id);
    }
    {   // More rows below / above: the edge fades instead of cutting a row.
        const float sy = ImGui::GetScrollY(), smax = ImGui::GetScrollMaxY(), band = ui::px(28);
        const ImU32 shade = IM_COL32(14, 10, 12, 240), clear = IM_COL32(14, 10, 12, 0);
        if (smax - sy > 1.0f) rl->AddRectFilledMultiColor(ImVec2(inner.Min.x, inner.Max.y - band), inner.Max, clear, clear, shade, shade);
        if (sy > 1.0f) rl->AddRectFilledMultiColor(inner.Min, ImVec2(inner.Max.x, inner.Min.y + band), shade, shade, clear, clear);
    }
    ImGui::EndChild();

    // ---- Footer: the prompts, centred; each is also a mouse target (Back closes).
    L::Device device = L::current_device();
    L::forced_device(device);
    std::vector<L::Prompt> prompts = {
        {theme::Prompt::Confirm, -1, "Enter", nullptr, "Select"},
        {theme::Prompt::PagePrev, int(theme::Prompt::PageNext), "", nullptr, "Online / LAN"},
        {theme::Prompt::Alternate, -1, "", nullptr, "Quick Play"},
        {theme::Prompt::Extra, -1, "F5", nullptr, "Refresh"},
        {theme::Prompt::Start, -1, "", nullptr, "Host"},
        {theme::Prompt::Back, -1, "Esc", nullptr, "Back"},
    };
    if (device == L::Device::Keyboard) prompts.insert(prompts.end() - 1, {theme::Prompt::Extra, -1, "F1", nullptr, "Options"});
    if (device == L::Device::Keyboard)
        prompts.erase(std::remove_if(prompts.begin(), prompts.end(), [](const L::Prompt &p) { return p.key && !*p.key; }), prompts.end());
    const float ph = ui::px(24);
    const float used = L::prompts(nullptr, ImVec2(), ph, footer.GetWidth(), prompts, device);
    std::vector<ImRect> prompt_rects;
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), footer.Min.y + std::round((footer.GetHeight() - ph) * 0.5f)), ph, footer.GetWidth(), prompts,
               device, false, &prompt_rects);
    const int clicked = L::prompt_clicks(prompt_rects);
    if (clicked >= 0 && clicked < int(prompts.size()) && dialog_ == Dialog::None) {
        const auto &pr = prompts[size_t(clicked)];
        const auto p = pr.glyph;
        if (p == theme::Prompt::Back) close();
        else if (pr.key && std::strcmp(pr.key, "F1") == 0) {
            SDL_Event ev{};
            ev.type = SDL_EVENT_KEY_DOWN;
            ev.key.down = true;
            ev.key.scancode = SDL_SCANCODE_F1;
            ev.key.key = SDLK_F1;
            SDL_PushEvent(&ev);
        } else if (p == theme::Prompt::Extra && idle) search();
        else if (p == theme::Prompt::Alternate && idle) quick_play();
        else if (p == theme::Prompt::Start && idle) open_dialog(Dialog::Host);
        else if (p == theme::Prompt::PagePrev && idle) select_network(!lan_);
    }
}

void MultiplayerScreen::draw_lobby(float scale) {
    const auto &c = ui::palette();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList *list = ImGui::GetWindowDrawList();
    const L::Frame frame = L::make_frame(display, scale, 78, 58);
    const ImRect header = L::column(frame.header, 1180, scale);
    const ImRect body = L::column(frame.body, 1180, scale);
    const ImRect footer = L::column(frame.footer, 1180, scale);
    L::region("header", header);
    L::region("body", body);
    L::region("footer", footer);
    const bool show = show_focus_;

    bool lan_room = lan_;
    for (const auto &room : state_.rooms)
        if (room.id == state_.current_room_id) lan_room = room.lan;
    const std::string room_name = current_room_name();
    // Heading: the lobby's name; one quiet line under it says where it is and what is happening.
    const float hcx = std::round(header.GetCenter().x);
    const ImVec2 he = L::heading(list, "header", "title", hcx, header.Min.y, room_name.c_str(), std::round(36 * scale), header.GetWidth() * 0.6f);
    {
        std::string where = lan_room ? "Local network  \xC2\xB7  Drop-in / drop-out" : "Online  \xC2\xB7  Public  \xC2\xB7  Drop-in / drop-out";
        if (lan_room && state_.hosting && !state_.local_address.empty()) where += "  \xC2\xB7  " + state_.local_address;
        if (state_.in_game) where += "  \xC2\xB7  Game in progress";
        const std::string status = state_.status.empty() ? where : where + "  \xC2\xB7  " + state_.status;
        const float sw = text_width(status, ui::Font::Regular, ui::size::kBody) + (state_.busy ? ui::px(20) : 0);
        const float sy = header.Min.y + he.y + ui::px(6);
        if (state_.busy) ui::spinner(ImVec2(hcx - sw * 0.5f + ui::px(6), sy + ui::px(9)), ui::px(5), c.accent);
        L::text(list, "header", "status", ImVec2(hcx - sw * 0.5f + (state_.busy ? ui::px(20) : 0), sy), status, ui::Font::Regular, ui::size::kBody,
                c.secondary, header.GetWidth() * 0.8f);
    }

    // Four player slots.
    const MultiplayerMember *by_slot[kSlots] = {};
    std::vector<const MultiplayerMember *> extra;
    for (const auto &m : state_.members) {
        if (m.player < kSlots && !by_slot[m.player]) by_slot[m.player] = &m;
        else extra.push_back(&m);
    }
    for (auto *m : extra)
        for (auto &slot : by_slot)
            if (!slot) { slot = m; break; }
    unsigned filled = 0;
    for (auto *m : by_slot) filled += m ? 1 : 0;

    const bool narrow = body.GetWidth() < ui::px(760);
    const float gap = ui::px(18);
    const int cols = narrow ? 2 : 4;
    const float card_w = (body.GetWidth() - gap * float(cols - 1)) / float(cols);
    const bool lan_address_row = lan_room && state_.hosting && !state_.local_address.empty();
    const float room_h = body.GetHeight() - ui::px(24) - (lan_address_row ? ui::px(60) : 0.0f);
    const float card_h = narrow ? std::clamp((room_h - gap) * 0.5f, ui::px(130), ui::px(220))
                                : std::clamp(room_h, ui::px(220), ui::px(380));
    const float top = body.Min.y + std::round(std::max(ui::px(12), (room_h - (narrow ? card_h * 2 + gap : card_h)) * 0.4f));
    const float t = float(ImGui::GetTime());
    ImFont *lettering = theme::title_font();
    for (unsigned s = 0; s < kSlots; ++s) {
        const int col = int(s) % cols, row = int(s) / cols;
        const ImRect r(ImVec2(std::round(body.Min.x + float(col) * (card_w + gap)), top + float(row) * (card_h + gap)),
                       ImVec2(std::round(body.Min.x + float(col) * (card_w + gap) + card_w), top + float(row) * (card_h + gap) + card_h));
        const MultiplayerMember *m = by_slot[s];
        const float rounding = ui::px(6);
        // Seat label in the hero's colour at the top of every card.
        const std::string seat = "Player " + std::to_string(s + 1);
        if (m) {
            theme::stone_panel(list, r.Min, r.Max, rounding, true, 0.96f);
            // The hero's colour: a lit band along the top and a glow falling from it.
            list->AddRectFilled(r.Min + ImVec2(ui::px(2), ui::px(2)), ImVec2(r.Max.x - ui::px(2), r.Min.y + ui::px(6)), slot_color(s, 0.95f), rounding,
                                ImDrawFlags_RoundCornersTop);
            list->AddRectFilledMultiColor(ImVec2(r.Min.x + ui::px(2), r.Min.y + ui::px(6)), ImVec2(r.Max.x - ui::px(2), r.Min.y + card_h * 0.45f),
                                          slot_color(s, 0.22f), slot_color(s, 0.22f), slot_color(s, 0.0f), slot_color(s, 0.0f));
            if (m->local) theme::frame(list, r.Min, r.Max);
            else list->AddRect(r.Min, r.Max, ui::fade(slot_color(s), 0.45f), rounding, std::max(1.0f, ui::px(1)));
            text_at(list, r.Min + ImVec2(ui::px(16), ui::px(16)), seat, ui::Font::Semibold, ui::size::kDetail, slot_color(s));
            if (!m->local && m->ping_ms >= 0) {
                const std::string ms = std::to_string(m->ping_ms) + " ms";
                const float mw = text_width(ms, ui::Font::Regular, ui::size::kSmall);
                ping_bars(list, ImVec2(r.Max.x - ui::px(32), r.Min.y + ui::px(14)), ui::px(16), m->ping_ms);
                text_at(list, ImVec2(r.Max.x - ui::px(40) - mw, r.Min.y + ui::px(16)), ms, ui::Font::Regular, ui::size::kSmall, c.secondary);
            }
            // Emblem: a large gem in the hero's colour with the player's initial.
            const float av = narrow ? ui::px(24) : std::clamp(card_h * 0.16f, ui::px(32), ui::px(52));
            const ImVec2 ac(narrow ? r.Min.x + ui::px(18) + av : r.GetCenter().x, r.Min.y + (narrow ? ui::px(44) + av : card_h * 0.40f));
            list->AddCircleFilled(ac, av * 1.9f, slot_color(s, 0.07f), 40);
            const ImVec2 dia[4] = {ac + ImVec2(0, -av * 1.15f), ac + ImVec2(av * 0.95f, 0), ac + ImVec2(0, av * 1.15f), ac + ImVec2(-av * 0.95f, 0)};
            list->AddConvexPolyFilled(dia, 4, IM_COL32(16, 12, 12, 245));
            list->AddPolyline(dia, 4, slot_color(s), std::max(1.5f, ui::px(2.2f)), ImDrawFlags_Closed);
            const ImVec2 inner[4] = {ac + ImVec2(0, -av * 0.92f), ac + ImVec2(av * 0.76f, 0), ac + ImVec2(0, av * 0.92f), ac + ImVec2(-av * 0.76f, 0)};
            list->AddPolyline(inner, 4, slot_color(s, 0.4f), std::max(1.0f, ui::px(1)), ImDrawFlags_Closed);
            const std::string name = m->name.empty() ? "Player" : m->name;
            // The first character, whole: a multi-byte UTF-8 name must not be cut inside its first letter.
            size_t initial_len = 1;
            while (initial_len < name.size() && (static_cast<unsigned char>(name[initial_len]) & 0xC0) == 0x80) ++initial_len;
            std::string initial = name.substr(0, initial_len);
            if (initial_len == 1) initial[0] = char(std::toupper(static_cast<unsigned char>(initial[0])));
            const float ipx = std::round(av * 1.05f);
            const ImVec2 ie = lettering->CalcTextSizeA(ipx, FLT_MAX, 0, initial.c_str());
            L::title(list, "body", "cardline1:initial-" + m->id, ImVec2(ac.x - ie.x * 0.5f, ac.y - ie.y * 0.52f), initial.c_str(), ipx, IM_COL32(250, 238, 214, 255));
            // Name in the game's lettering, the hero under it, then Host / You.
            // Player names are typed by players: the UI font shows every character exactly (the lettering has no '_').
            const float npx = ui::size::kHeading - 6;
            const float name_y = narrow ? r.Min.y + ui::px(40) : ac.y + av * 1.15f + ui::px(18);
            const float name_x = narrow ? ac.x + av + ui::px(16) : r.Min.x + ui::px(12);
            const float name_w = r.Max.x - name_x - ui::px(12);
            const std::string shown = ui::fit_end(name, ui::Font::Semibold, npx, name_w);
            ImVec2 ne = ui::text_size(shown.c_str(), ui::Font::Semibold, npx);
            L::text(list, "body", "cardtitle:name-" + m->id, ImVec2(narrow ? name_x : r.GetCenter().x - ne.x * 0.5f, name_y), shown, ui::Font::Semibold, npx, c.text, name_w);
            const char *colour = party_toasts::slot_color_name(int(s));
            const float hw = text_width(colour, ui::Font::Regular, ui::size::kDetail);
            text_at(list, ImVec2(narrow ? name_x : r.GetCenter().x - hw * 0.5f, name_y + ne.y + ui::px(2)), colour, ui::Font::Regular, ui::size::kDetail, c.tertiary);
            std::vector<std::pair<std::string, ImU32>> badges;
            if (m->owner) badges.push_back({"Host", c.accent});
            if (m->local) badges.push_back({"You", slot_color(s)});
            float bw_total = 0;
            for (const auto &b : badges) bw_total += text_width(b.first, ui::Font::Semibold, ui::size::kSmall) + ui::px(20) + ui::px(8);
            float bx = narrow ? name_x : r.GetCenter().x - (bw_total - ui::px(8)) * 0.5f;
            const float by = name_y + ne.y + ui::px(26);
            for (const auto &b : badges) {
                const float bw = text_width(b.first, ui::Font::Semibold, ui::size::kSmall) + ui::px(20);
                list->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + ui::px(20)), ui::fade(b.second, 0.14f), ui::px(3));
                list->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + ui::px(20)), ui::fade(b.second, 0.6f), ui::px(3));
                text_at(list, ImVec2(bx + ui::px(10), by + ui::px(3)), b.first, ui::Font::Semibold, ui::size::kSmall, b.second);
                bx += bw + ui::px(8);
            }
            L::item("body", "card:member-" + m->id, r);
        } else {
            // Open seat: a dark recess with a slowly breathing outline.
            const float pulse = 0.30f + 0.25f * (0.5f + 0.5f * std::sin(t * 2.0f + float(s)));
            theme::stone_panel(list, r.Min, r.Max, rounding, false, 0.7f);
            list->AddRect(r.Min, r.Max, ui::fade(slot_color(s), pulse * 0.6f), rounding, std::max(1.0f, ui::px(1)));
            text_at(list, r.Min + ImVec2(ui::px(16), ui::px(16)), seat, ui::Font::Semibold, ui::size::kDetail, slot_color(s, 0.55f));
            const ImVec2 cc(r.GetCenter().x, r.Min.y + card_h * 0.40f);
            const float av = narrow ? ui::px(20) : std::clamp(card_h * 0.13f, ui::px(26), ui::px(42));
            const ImVec2 dia[4] = {cc + ImVec2(0, -av * 1.15f), cc + ImVec2(av * 0.95f, 0), cc + ImVec2(0, av * 1.15f), cc + ImVec2(-av * 0.95f, 0)};
            list->AddPolyline(dia, 4, ui::fade(c.tertiary, pulse + 0.1f), std::max(1.0f, ui::px(1.5f)), ImDrawFlags_Closed);
            const char *open = state_.in_game ? "Can drop in" : "Open seat";
            const float opx = std::round(20 * scale);
            const ImVec2 oe = lettering->CalcTextSizeA(opx, FLT_MAX, 0, open);
            L::title(list, "body", "open:" + std::to_string(s), ImVec2(r.GetCenter().x - oe.x * 0.5f, cc.y + av * 1.15f + ui::px(18)), open, opx,
                     ui::fade(c.secondary, 0.8f));
            ui::request_frames(1);
        }
    }

    // LAN host: the address to give friends, with a copy button.
    float y = top + float(narrow ? 2 : 1) * (card_h + gap);
    if (lan_address_row) {
        const std::string line = "Friends can join by address: " + state_.local_address;
        const float lw = text_width(line, ui::Font::Semibold, ui::size::kBody);
        const float bw = 154;
        const float total = lw + ui::px(16) + ui::px(bw);
        const float x0 = std::round(hcx - total * 0.5f);
        text_at(list, ImVec2(x0, y + ui::px(10)), line, ui::Font::Semibold, ui::size::kBody, c.secondary);
        ImGui::SetCursorScreenPos(ImVec2(x0 + lw + ui::px(16), y));
        const int id = nav(5);
        const bool pressed = ui::button("Copy address", ui::Kind::Secondary, bw, true, 36);
        track_hover(id);
        const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
        L::item("body", "button:Copy address", r);
        if (pressed || activated(id)) ImGui::SetClipboardText(state_.local_address.c_str());
    }
    (void)y;

    // Footer: Leave (left) and Start game / Back to game (right).
    // Compute positions right-to-left, then register & draw left-to-right so D-pad / arrow
    // navigation matches visual order (Close/Leave <- -> Back to game/Start game).
    const float bh = 44;
    const float button_y = footer.Min.y + std::round((footer.GetHeight() - ui::px(bh)) * 0.5f);
    const bool has_back = state_.in_game;
    const bool has_start = !state_.in_game && state_.hosting;
    const float primary_w = has_back ? 190.0f : has_start ? 210.0f : 0.0f;
    const std::string waiting = "Waiting for the host to start";
    const float waiting_w = (!has_back && !has_start) ? text_width(waiting, ui::Font::Semibold, ui::size::kBody) + ui::px(40) : 0.0f;
    const float primary_x = footer.Max.x - (primary_w > 0.0f ? ui::px(primary_w) : waiting_w);
    const float leave_x = primary_x - ui::px(12) - ui::px(150);

    ImGui::SetCursorScreenPos(ImVec2(leave_x, button_y));
    const int leave_id = nav(6);
    const bool leave = ui::button(state_.hosting ? "Close lobby##leave" : "Leave lobby##leave", ui::Kind::Secondary, 150, true, bh);
    track_hover(leave_id);
    const ImRect lr(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (focused(leave_id) && show) ring(list, lr, lr.GetHeight() * 0.5f);
    L::item("footer", "button:Leave", lr);
    if (leave || activated(leave_id)) request_leave();

    int primary_id = -1;
    if (has_back) {
        ImGui::SetCursorScreenPos(ImVec2(primary_x, button_y));
        primary_id = nav(6);
        const bool pressed = ui::button("Back to game", ui::Kind::Primary, primary_w, true, bh);
        track_hover(primary_id);
        const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(primary_id) && show) ring(list, r, r.GetHeight() * 0.5f);
        L::item("footer", "button:Back to game", r);
        if (pressed || activated(primary_id)) { done_ = true; }
    } else if (has_start) {
        ImGui::SetCursorScreenPos(ImVec2(primary_x, button_y));
        primary_id = nav(6);
        const std::string label = "Start game  (" + std::to_string(filled) + "/" + std::to_string(kSlots) + ")##start";
        const bool pressed = ui::button(label.c_str(), ui::Kind::Primary, primary_w, can_launch() && !state_.busy, bh);
        track_hover(primary_id);
        const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(primary_id) && show) ring(list, r, r.GetHeight() * 0.5f);
        L::item("footer", "button:Start game", r);
        if ((pressed || activated(primary_id)) && can_launch() && !state_.busy) dispatch(Action::Launch);
    } else {
        ui::spinner(ImVec2(primary_x + ui::px(10), footer.GetCenter().y), ui::px(7), c.accent);
        text_at(list, ImVec2(primary_x + ui::px(26), footer.GetCenter().y - ui::px(9)), waiting, ui::Font::Semibold, ui::size::kBody, c.accent);
    }
    // Default focus on the main action when the lobby first opens.
    if (!lobby_focused_) { default_focus_ = primary_id >= 0 ? primary_id : leave_id; lobby_focused_ = true; }

    L::Device device = L::current_device();
    L::forced_device(device);
    std::vector<L::Prompt> prompts = {{theme::Prompt::Confirm, -1, "Enter", nullptr, "Select"}};
    if (can_launch()) prompts.push_back({theme::Prompt::Start, -1, "", nullptr, "Start game"});
    prompts.push_back({theme::Prompt::Back, -1, "Esc", nullptr,
                       state_.in_game ? "Back to game" : state_.hosting ? "Close lobby" : "Leave"});
    if (device == L::Device::Keyboard) prompts.insert(prompts.end() - 1, {theme::Prompt::Extra, -1, "F1", nullptr, "Options"});
    if (device == L::Device::Keyboard)
        prompts.erase(std::remove_if(prompts.begin(), prompts.end(), [](const L::Prompt &p) { return p.key && !*p.key; }), prompts.end());
    const float ph = ui::px(24);
    std::vector<ImRect> prompt_rects;
    L::prompts(list, ImVec2(footer.Min.x, footer.Min.y + std::round((footer.GetHeight() - ph) * 0.5f)), ph,
               std::max(0.0f, leave_x - footer.Min.x - ui::px(12)), prompts, device, false, &prompt_rects);
    const int clicked = L::prompt_clicks(prompt_rects);
    if (clicked >= 0 && clicked < int(prompts.size()) && dialog_ == Dialog::None) {
        const auto &pr = prompts[size_t(clicked)];
        const auto p = pr.glyph;
        if (p == theme::Prompt::Back) {
            if (state_.in_game) done_ = true;
            else request_leave();
        } else if (pr.key && std::strcmp(pr.key, "F1") == 0) {
            SDL_Event ev{};
            ev.type = SDL_EVENT_KEY_DOWN;
            ev.key.down = true;
            ev.key.scancode = SDL_SCANCODE_F1;
            ev.key.key = SDLK_F1;
            SDL_PushEvent(&ev);
        } else if (p == theme::Prompt::Start && can_launch() && !state_.busy) {
            dispatch(Action::Launch);
        }
    }
}

void MultiplayerScreen::draw_dialog(float scale) {
    (void)scale;
    const auto &c = ui::palette();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const bool show = show_focus_;

    // A full-window catcher: dims the screen and closes the dialog on a click outside it.
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(display);
    ImGui::Begin("##mp_dialog_block", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(0, 0), display, IM_COL32(4, 2, 6, 170));
    ImGui::SetCursorScreenPos(ImVec2(0, 0));
    const bool outside = ImGui::InvisibleButton("##outside", display);
    ImGui::End();

    const float w = std::min(display.x - ui::px(32), ui::px(520));
    float h = ui::px(220);
    if (dialog_ == Dialog::Host) h = ui::px(286);
    if (dialog_ == Dialog::JoinAddress) h = ui::px(recent_addresses_.empty() ? 210 : 280);
    if (dialog_ == Dialog::ConfirmLeave) h = ui::px(190);
    const ImVec2 pos(std::round((display.x - w) * 0.5f), std::round((display.y - h) * 0.5f));
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(ImVec2(w, h));
    if (!osk_open_) ImGui::SetNextWindowFocus();
    ImGui::Begin("##mp_dialog", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav);
    ImDrawList *list = ImGui::GetWindowDrawList();
    const ImRect box(pos, pos + ImVec2(w, h));
    list->AddRectFilled(box.Min + ImVec2(0, ui::px(8)), box.Max + ImVec2(0, ui::px(8)), IM_COL32(0, 0, 0, 140), ui::px(8));
    theme::stone_panel(list, box.Min, box.Max, ui::px(6), true, 1.0f);
    theme::frame(list, box.Min, box.Max);
    const float pad = ui::px(24);
    const float inner_w = (w - pad * 2) / ui::scale();

    auto close_dialog = [&] { dialog_ = Dialog::None; focus_ = dialog_focus_; };
    auto field = [&](const char *id_text, const char *hint, const char *osk_title, int row, std::size_t max) {
        const float osk_btn_w = 56.0f;
        const float gap_w = 8.0f;
        const float field_w = std::max(120.0f, inner_w - osk_btn_w - gap_w);
        const int id = nav(row);
        std::array<char, 128> buffer{};
        std::snprintf(buffer.data(), std::min(buffer.size(), max + 1), "%s", edit_text_.c_str());
        const ImGuiID gid = ImGui::GetCurrentWindow()->GetID(id_text);
        if (want_text_focus_) {
            ImGui::SetKeyboardFocusHere();
            ensure_sdl_text_input(true);
            want_text_focus_ = false;
            focus_ = id;
        } else if (activated(id)) {
            if (activate_from_pad_) {
                open_osk(OskTarget::DialogEdit, osk_title, edit_text_, max);
            } else {
                ImGui::SetKeyboardFocusHere();
                ensure_sdl_text_input(true);
                focus_ = id;
            }
        }
        if (release_text_ && ImGui::GetActiveID() == gid) { ImGui::ClearActiveID(); release_text_ = false; }
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ui::text_field(id_text, buffer.data(), std::min(buffer.size(), max + 1), hint, field_w)) edit_text_ = buffer.data();
        const ImRect r(at, at + ImVec2(ui::px(field_w), ui::px(36)));
        if (nav_live_ && ImGui::IsMouseHoveringRect(r.Min, r.Max) &&
            (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0 || ImGui::IsMouseClicked(0)))
            focus_ = id;
        if (focused(id) && show && ImGui::GetActiveID() != gid) ring(list, r, ui::px(10));

        // On-screen keyboard button right beside the field (also reachable via D-pad / mouse).
        ImGui::SetCursorScreenPos(ImVec2(r.Max.x + ui::px(gap_w), at.y));
        const int kid = nav(row);
        ImGui::PushID(id_text);
        const bool kpressed = ui::button("ABC##osk", ui::Kind::Secondary, osk_btn_w, true, 36);
        track_hover(kid);
        const ImRect kr(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(kid) && show) ring(list, kr, kr.GetHeight() * 0.5f);
        ImGui::PopID();
        if (kpressed || activated(kid)) open_osk(OskTarget::DialogEdit, osk_title, edit_text_, max);
        return id;
    };
    struct Btn { const char *label; ui::Kind kind; bool enabled; };
    auto buttons = [&](std::vector<Btn> items, int row) {
        // Right-aligned row; returns the index pressed or -1.
        int result = -1;
        float total = 0;
        for (const auto &b : items) total += std::max(ui::px(120), ui::text_size(b.label, ui::Font::Semibold, ui::size::kBody).x + ui::px(40)) + ui::px(10);
        ImGui::SetCursorScreenPos(ImVec2(box.Max.x - pad - total + ui::px(10), box.Max.y - pad - ui::px(40)));
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i) ImGui::SameLine(0, ui::px(10));
            const int id = nav(row);
            const bool pressed = ui::button(items[i].label, items[i].kind, 120, items[i].enabled, 40);
            track_hover(id);
            const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
            if ((pressed || activated(id)) && items[i].enabled) result = int(i);
        }
        return result;
    };
    auto heading = [&](const char *title, const std::string &detail) {
        L::title(list, "modal", "dialog-title", box.Min + ImVec2(pad, pad - ui::px(4)), title, std::round(26 * ui::scale()), IM_COL32(244, 214, 150, 255),
                 w - pad * 2);

        if (!detail.empty())
            text_at(list, box.Min + ImVec2(pad, pad + ui::px(34)), detail, ui::Font::Regular, ui::size::kBody, c.secondary, w - pad * 2);
    };
    const bool confirm = activate_ == -2; // Enter / Start in the field

    switch (dialog_) {
    case Dialog::Host: {
        heading("Host a lobby", host_lan_ ? "Local drop-in / drop-out game listed under your player name."
                                          : "Public drop-in / drop-out lobby. Name it so players can spot it.");
        ImGui::SetCursorScreenPos(box.Min + ImVec2(pad, pad + ui::px(70)));
        field("##lobby-name", "Lobby name", "Lobby name", 0, 63);
        // Network choice.
        ImGui::SetCursorScreenPos(box.Min + ImVec2(pad, pad + ui::px(124)));
        const float half = (inner_w - 8) * 0.5f;
        auto choice = [&](const char *label, bool lan, bool available) {
            const int id = nav(1);
            ImGui::PushID(label);
            const bool pressed = ui::button(label, host_lan_ == lan ? ui::Kind::Primary : ui::Kind::Ghost, half, available, 38);
            track_hover(id);
            const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
            ImGui::PopID();
            if ((pressed || activated(id)) && available) host_lan_ = lan;
        };
        choice("Online (public)", false, state_.eos_available);
        ImGui::SameLine(0, ui::px(8));
        choice("Local network", true, state_.lan_available);
        const int pressed = buttons({{"Cancel", ui::Kind::Secondary, true}, {"Create lobby", ui::Kind::Primary, !state_.busy}}, 2);
        if (dialog_fresh_ && (L::gamepad_last() || host_lan_)) default_focus_ = int(rows_.size()) - 1;
        if (pressed == 0) close_dialog();
        else if (pressed == 1 || confirm) host();
        break;
    }
    case Dialog::JoinAddress: {
        heading("Join by address", "Your friend's IP address, e.g. 192.168.1.20");
        ImGui::SetCursorScreenPos(box.Min + ImVec2(pad, pad + ui::px(70)));
        field("##join-address", "IP address or host:port", "Server address", 0, 127);
        if (!recent_addresses_.empty()) {
            text_at(list, box.Min + ImVec2(pad, pad + ui::px(118)), "Recent", ui::Font::Semibold, ui::size::kSmall, c.tertiary);
            float rx = box.Min.x + pad;
            const float ry = box.Min.y + pad + ui::px(138);
            const float rmax = box.Max.x - pad;
            for (std::size_t i = 0; i < recent_addresses_.size(); ++i) {
                const float est_w = text_width(recent_addresses_[i], ui::Font::Semibold, ui::size::kBody) + ui::px(32);
                if (i > 0 && rx + est_w > rmax) break;
                ImGui::SetCursorScreenPos(ImVec2(rx, ry));
                const int id = nav(1);
                ImGui::PushID(int(i));
                const bool pressed = ui::button(recent_addresses_[i].c_str(), ui::Kind::Secondary, 0, true, 32);
                track_hover(id);
                const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
                ImGui::PopID();
                if (pressed || activated(id)) edit_text_ = recent_addresses_[i];
                rx = r.Max.x + ui::px(8);
            }
        }
        const std::string address = trim(edit_text_);
        const int pressed = buttons({{"Cancel", ui::Kind::Secondary, true}, {"Join", ui::Kind::Primary, !address.empty() && !state_.busy}}, 2);
        if (pressed == 0) close_dialog();
        else if ((pressed == 1 || confirm) && !address.empty() && !state_.busy) {
            remember_address(address);
            lan_ = true;
            dispatch(Action::JoinEndpoint, address);
            close_dialog();
        }
        break;
    }
    case Dialog::Name: {
        heading("Your name", "Shown to everyone in your lobby.");
        ImGui::SetCursorScreenPos(box.Min + ImVec2(pad, pad + ui::px(70)));
        field("##player-name", "Player name", "Your name", 0, 63);
        const std::string name = trim(edit_text_);
        const int pressed = buttons({{"Cancel", ui::Kind::Secondary, true}, {"Save", ui::Kind::Primary, !name.empty()}}, 1);
        if (pressed == 0) close_dialog();
        else if ((pressed == 1 || confirm) && !name.empty()) {
            saved_name_ = name;
            dispatch(Action::SetPlayerName, name);
            save_prefs();
            close_dialog();
        }
        break;
    }
    case Dialog::ConfirmLeave: {
        unsigned others = 0;
        for (const auto &m : state_.members) others += m.local ? 0 : 1;
        heading("Close the lobby?", std::to_string(others) + (others == 1 ? " player" : " players") +
                                       " will be disconnected.");
        const int pressed = buttons({{"Stay", ui::Kind::Secondary, true}, {"Close lobby", ui::Kind::Primary, true}}, 0);
        if (dialog_fresh_) default_focus_ = int(rows_.size()) - 2;
        if (pressed == 0) close_dialog();
        else if (pressed == 1) {
            const bool was_in_game = state_.in_game;
            dispatch(Action::Leave);
            hosted_name_.clear();
            close_dialog();
            if (was_in_game) done_ = true;
            else search();
        }
        break;
    }
    case Dialog::None: break;
    }
    ImGui::End();
    dialog_fresh_ = false;
    if (outside && !osk_open_ && dialog_ != Dialog::None) close_dialog();
    if (release_text_) release_text_ = false;
}

void MultiplayerScreen::draw_osk(float scale) {
    const auto &c = ui::palette();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList *list = ImGui::GetForegroundDrawList();
    list->AddRectFilled(ImVec2(0, 0), display, IM_COL32(4, 2, 6, 195));

    const float kw = std::round(54 * scale), kh = std::round(44 * scale), kg = std::round(6 * scale);
    const float gw = 10 * kw + 9 * kg, gh = 5 * kh + 4 * kg;
    const float pad = std::round(24 * scale);
    const float panel_w = std::min(display.x - std::round(32 * scale), gw + pad * 2);
    const float header_h = std::round(118 * scale);
    const float footer_h = std::round(40 * scale);
    const float panel_h = header_h + gh + footer_h + pad * 2;
    const ImVec2 pos(std::round((display.x - panel_w) * 0.5f), std::round((display.y - panel_h) * 0.5f));
    const ImRect box(pos, pos + ImVec2(panel_w, panel_h));

    list->AddRectFilled(box.Min + ImVec2(0, ui::px(8)), box.Max + ImVec2(0, ui::px(8)), IM_COL32(0, 0, 0, 160), ui::px(8));
    theme::stone_panel(list, box.Min, box.Max, ui::px(6), true, 1.0f);
    theme::frame(list, box.Min, box.Max);

    const float cx = std::round(box.GetCenter().x);
    float y = box.Min.y + pad;
    const float tpx = std::round(26 * scale);
    const ImVec2 te = theme::title_font()->CalcTextSizeA(tpx, FLT_MAX, 0, osk_title_.c_str());
    L::title(list, "modal", "osk-title", ImVec2(std::round(cx - te.x * 0.5f), y), osk_title_.c_str(), tpx,
             IM_COL32(244, 214, 150, 255), panel_w - pad * 2);
    y += te.y + std::round(12 * scale);

    // Live text preview box with blinking caret.
    const ImRect tb(ImVec2(box.Min.x + pad, y), ImVec2(box.Max.x - pad, y + std::round(44 * scale)));
    list->AddRectFilled(tb.Min, tb.Max, IM_COL32(14, 10, 14, 240), ui::px(6));
    list->AddRect(tb.Min, tb.Max, ui::fade(c.accent, 0.85f), ui::px(6), std::max(1.5f, ui::px(1.6f)));
    const float tx = tb.Min.x + std::round(14 * scale);
    const float text_max_w = tb.GetWidth() - std::round(32 * scale);
    const std::string shown = ui::fit_end(osk_text_, ui::Font::Semibold, ui::size::kLead, text_max_w);
    const ImVec2 se = ui::text_size(shown.c_str(), ui::Font::Semibold, ui::size::kLead);
    const float ty = tb.Min.y + std::round((tb.GetHeight() - se.y) * 0.5f);
    text_at(list, ImVec2(tx, ty), shown, ui::Font::Semibold, ui::size::kLead, c.text);
    if (std::fmod(ImGui::GetTime(), 1.0) < 0.6) {
        const float cx_caret = tx + se.x + std::round(2 * scale);
        list->AddRectFilled(ImVec2(cx_caret, tb.Min.y + std::round(10 * scale)),
                            ImVec2(cx_caret + std::max(2.0f, std::round(2 * scale)), tb.Max.y - std::round(10 * scale)),
                            c.accent);
    }
    const std::string counter = std::to_string(osk_text_.size()) + " / " + std::to_string(osk_max_);
    const float cw = text_width(counter, ui::Font::Regular, ui::size::kSmall);
    text_at(list, ImVec2(tb.Max.x - cw - std::round(12 * scale), tb.Min.y + std::round((tb.GetHeight() - ui::px(12)) * 0.5f)),
            counter, ui::Font::Regular, ui::size::kSmall, c.tertiary);
    y = tb.Max.y + std::round(16 * scale);

    // Key grid.
    const float gx = std::round(cx - gw * 0.5f);
    const auto &keys = osk_keys();
    osk_rects_.clear();
    osk_rects_.reserve(keys.size());
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const OskKey &k = keys[i];
        const float x0 = gx + float(k.col) * (kw + kg);
        const float y0 = y + float(k.row) * (kh + kg);
        const float x1 = x0 + float(k.span) * kw + float(k.span - 1) * kg;
        const float y1 = y0 + kh;
        osk_rects_.push_back({x0, y0, x1, y1});
        const bool on = int(i) == osk_key_;
        const bool is_done = k.kind == OskKeyKind::Done;
        const bool is_shift_on = k.kind == OskKeyKind::Shift && osk_upper_;
        const ImU32 fill = on ? ui::fade(c.accent, 0.34f)
                              : is_done ? IM_COL32(96, 64, 24, 240)
                              : is_shift_on ? IM_COL32(64, 48, 28, 240)
                                            : IM_COL32(28, 22, 26, 235);
        list->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), fill, std::round(4 * scale));
        list->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), on ? c.accent : is_done ? ui::fade(c.accent, 0.7f) : IM_COL32(84, 66, 58, 255),
                      std::round(4 * scale), on ? std::max(1.5f, 2 * scale) : std::max(1.0f, scale));
        if (on) L::focus_bar(list, ImRect(ImVec2(x0, y0), ImVec2(x1, y1)), scale, 0.35f);
        if (k.kind == OskKeyKind::Char) {
            const char ch[2] = {osk_upper_ ? k.upper_ch : k.lower_ch, 0};
            const ImVec2 ke = ui::text_size(ch, ui::Font::Semibold, ui::size::kLead);
            text_at(list, ImVec2(x0 + (x1 - x0 - ke.x) * 0.5f, y0 + (kh - ke.y) * 0.5f), ch,
                    ui::Font::Semibold, ui::size::kLead, on ? c.accent : c.text);
        } else {
            const char *lbl = k.kind == OskKeyKind::Shift ? (osk_upper_ ? "ABC" : "abc") : k.label;
            const ImVec2 ke = ui::text_size(lbl, ui::Font::Semibold, ui::size::kBody);
            text_at(list, ImVec2(x0 + (x1 - x0 - ke.x) * 0.5f, y0 + (kh - ke.y) * 0.5f), lbl,
                    ui::Font::Semibold, ui::size::kBody, on || is_done ? IM_COL32(255, 240, 210, 255) : c.text);
        }
    }

    // Prompts along the bottom of the OSK panel.
    L::Device device = L::current_device();
    L::forced_device(device);
    std::vector<L::Prompt> prompts = {
        {theme::Prompt::Confirm, -1, "Enter", nullptr, device == L::Device::Keyboard ? "Done" : "Type"},
        {theme::Prompt::Alternate, -1, "Backspace", nullptr, "Delete"},
        {theme::Prompt::Extra, -1, "Space", nullptr, "Space"},
        {theme::Prompt::PagePrev, int(theme::Prompt::PageNext), "", nullptr, "Case"},
        {theme::Prompt::Start, -1, "", nullptr, "Done"},
        {theme::Prompt::Back, -1, "Esc", nullptr, "Cancel"},
    };
    if (device == L::Device::Keyboard)
        prompts.erase(std::remove_if(prompts.begin(), prompts.end(), [](const L::Prompt &p) { return p.key && !*p.key; }), prompts.end());
    const float ph = ui::px(22);
    const float used = L::prompts(nullptr, ImVec2(), ph, panel_w - pad * 2, prompts, device);
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), box.Max.y - pad - ph + std::round(6 * scale)),
               ph, panel_w - pad * 2, prompts, device);
    ui::request_frames(1); // keep caret blinking smoothly
}

} // namespace gdl
