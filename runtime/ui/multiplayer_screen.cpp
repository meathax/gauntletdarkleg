// The multiplayer screen. Two views:
//   * Browser (not in a lobby): Online / Local network tabs, Quick Play, Host, Join by address and
//     the list of public lobbies with search and a "hide full" filter.
//   * Lobby (in a lobby): the four player slots, Start game for the host, Leave.
// Small dialogs name a new lobby, type an address, change the player name and confirm leaving.
// Pad / keyboard focus is our own (rows of controls); the mouse works everywhere.
#include "multiplayer_screen.h"

#include "layout.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "ui.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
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

// The arcade's four heroes: red Warrior, blue Valkyrie, yellow Wizard, green Archer.
ImU32 slot_color(unsigned player, float alpha = 1.0f) {
    static const ImVec4 colors[kSlots] = {
        {0.86f, 0.24f, 0.20f, 1}, {0.27f, 0.50f, 0.92f, 1},
        {0.95f, 0.78f, 0.25f, 1}, {0.32f, 0.76f, 0.36f, 1}};
    ImVec4 c = colors[player % kSlots];
    c.w = alpha;
    return ImGui::GetColorU32(c);
}

const char *slot_hero(unsigned player) {
    static const char *names[kSlots] = {"Warrior", "Valkyrie", "Wizard", "Archer"};
    return names[player % kSlots];
}

std::filesystem::path prefs_path() {
    std::filesystem::path root;
    if (const char *data = std::getenv("GDL_DATA_ROOT"); data && *data) root = std::filesystem::u8path(data);
    else if (const char *app = std::getenv("LOCALAPPDATA"); app && *app)
        root = std::filesystem::u8path(app) / "GauntletDL";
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

void panel(ImDrawList *list, const ImRect &r, float rounding, float alpha = 0.82f) {
    list->AddRectFilled(r.Min, r.Max, IM_COL32(18, 13, 20, int(255 * alpha)), rounding);
    list->AddRect(r.Min, r.Max, ui::fade(ui::palette().separator, 0.9f), rounding);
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
        if (!saved_name_.empty() && saved_name_ != state_.player_name) {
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
    hosted_name_ = lan_ ? std::string{} : trim(state_.player_name) + "'s game";
    dispatch(lan_ ? Action::HostLan : Action::HostEos, hosted_name_);
}

void MultiplayerScreen::host() {
    if (in_room() || state_.busy) return;
    std::string name = trim(edit_text_);
    if (name.empty()) name = trim(state_.player_name) + "'s game";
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
    switch (dialog) {
    case Dialog::Host:
        edit_text_ = trim(state_.player_name) + "'s game";
        host_lan_ = lan_;
        want_text_focus_ = false;
        break;
    case Dialog::JoinAddress:
        edit_text_.clear();
        want_text_focus_ = true;
        break;
    case Dialog::Name:
        edit_text_ = state_.player_name;
        want_text_focus_ = true;
        break;
    default:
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
    const auto temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "name=" << (saved_name_.empty() ? state_.player_name : saved_name_) << '\n';
        out << "network=" << (lan_ ? "lan" : "online") << '\n';
        for (const auto &a : recent_addresses_) out << "recent=" << a << '\n';
        if (!out) return;
    }
    std::filesystem::rename(temp, path, ec);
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

// ---- Input ---------------------------------------------------------------------------------

bool MultiplayerScreen::process_event(const SDL_Event &event) {
    const bool typing = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
    auto back = [&] {
        if (dialog_ != Dialog::None) { dialog_ = Dialog::None; focus_ = dialog_focus_; last_rows_.clear(); }
        else if (in_room()) request_leave();
        else close();
    };
    if (event.type == SDL_EVENT_KEY_DOWN) {
        const auto key = event.key.scancode;
        if (typing) {
            // Enter in a dialog's field confirms the dialog; everything else types.
            if ((key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER) && dialog_ != Dialog::None &&
                dialog_ != Dialog::ConfirmLeave) {
                activate_ = -2; // confirm the dialog
                return false;
            }
            return false;
        }
        const bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
        if (key != SDL_SCANCODE_ESCAPE && key != SDL_SCANCODE_F5) show_focus_ = true;
        switch (key) {
        case SDL_SCANCODE_ESCAPE: if (!event.key.repeat) back(); return true;
        case SDL_SCANCODE_UP: move_ = Move::Up; return true;
        case SDL_SCANCODE_DOWN: move_ = Move::Down; return true;
        case SDL_SCANCODE_LEFT: move_ = Move::Left; return true;
        case SDL_SCANCODE_RIGHT: move_ = Move::Right; return true;
        case SDL_SCANCODE_TAB: move_ = shift ? Move::Prev : Move::Next; return true;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
        case SDL_SCANCODE_SPACE:
            if (!event.key.repeat) activate_ = focus_;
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
            if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) release_text_ = true;
            if (event.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH || event.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
                release_text_ = true;
                if (dialog_ != Dialog::None) activate_ = -2;
            }
            return true;
        }
        switch (static_cast<SDL_GamepadButton>(event.gbutton.button)) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: move_ = Move::Up; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move_ = Move::Down; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: move_ = Move::Left; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: move_ = Move::Right; break;
        case SDL_GAMEPAD_BUTTON_SOUTH: activate_ = focus_; break;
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

    if (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0) show_focus_ = false;
    // Focus moves use the layout drawn last frame; the controls register again as they draw.
    apply_move();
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
    // With a dialog open the screen underneath draws but takes no focus.
    const Dialog drawn_dialog = dialog_;
    const bool modal = dialog_ != Dialog::None;
    if (modal) ImGui::BeginDisabled();
    std::vector<int> saved_rows;
    if (modal) { saved_rows.swap(rows_); nav_live_ = false; }
    if (in_room()) draw_lobby(scale);
    else draw_browser(scale);
    if (modal) { rows_.swap(saved_rows); ImGui::EndDisabled(); nav_live_ = true; }
    ImGui::End();
    ImGui::PopStyleVar();

    if (modal) draw_dialog(scale);

    // When a dialog opened or closed this frame the controls registered belong to two layouts:
    // drop them and let the next frame register the screen now shown.
    if (dialog_ != drawn_dialog) last_rows_.clear();
    else {
        last_rows_ = rows_;
        if (!last_rows_.empty()) focus_ = std::clamp(focus_, 0, int(last_rows_.size()) - 1);
        if (default_focus_ >= 0 && default_focus_ < int(last_rows_.size())) focus_ = default_focus_;
        default_focus_ = -1;
    }
    activate_ = -1;
    scroll_to_focus_ = false;
    L::end();
}

void MultiplayerScreen::draw_browser(float scale) {
    const auto &c = ui::palette();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList *list = ImGui::GetWindowDrawList();
    const L::Frame frame = L::make_frame(display, scale, 92, 58);
    const ImRect header = L::column(frame.header, 1120, scale);
    const ImRect body = L::column(frame.body, 1120, scale);
    const ImRect footer = L::column(frame.footer, 1120, scale);
    L::region("header", header);
    L::region("body", body);
    L::region("footer", footer);
    const bool show = show_focus_;
    const bool idle = !state_.busy;

    // Header: title, status, and who you are playing as.
    L::title(list, "header", "title", header.Min, "Multiplayer", std::round(34 * scale), c.text,
             header.GetWidth() * 0.5f);
    const std::string status = state_.status.empty() ? "Find a lobby or host your own." : state_.status;
    if (state_.busy) ui::spinner(ImVec2(header.Min.x + ui::px(7), header.Min.y + ui::px(58)), ui::px(6), c.accent);
    L::text(list, "header", "status", ImVec2(header.Min.x + (state_.busy ? ui::px(20) : 0), header.Min.y + ui::px(49)),
            status, ui::Font::Regular, ui::size::kBody, state_.busy ? c.accent : c.secondary,
            header.GetWidth() * 0.6f);
    {
        const std::string name = state_.player_name.empty() ? "Player" : state_.player_name;
        const float w = std::min(ui::px(300), std::max(ui::px(190), text_width(name, ui::Font::Semibold, ui::size::kBody) + ui::px(70)));
        const ImRect chip(ImVec2(header.Max.x - w, header.Min.y + ui::px(8)), ImVec2(header.Max.x, header.Min.y + ui::px(56)));
        ImGui::SetCursorScreenPos(chip.Min);
        const int id = nav(0);
        const bool pressed = ImGui::InvisibleButton("##name-chip", chip.GetSize());
        track_hover(id);
        const bool hot = ImGui::IsItemHovered() || (focused(id) && show);
        list->AddRectFilled(chip.Min, chip.Max, hot ? IM_COL32(44, 32, 40, 235) : IM_COL32(26, 19, 28, 220), ui::px(10));
        list->AddRect(chip.Min, chip.Max, ui::fade(c.separator, 0.9f), ui::px(10));
        text_at(list, chip.Min + ImVec2(ui::px(14), ui::px(5)), "Playing as", ui::Font::Regular, ui::size::kSmall, c.tertiary);
        text_at(list, chip.Min + ImVec2(ui::px(14), ui::px(22)), name, ui::Font::Semibold, ui::size::kBody, c.text,
                chip.GetWidth() - ui::px(70));
        text_at(list, ImVec2(chip.Max.x - ui::px(46), chip.Min.y + ui::px(22)), "Edit", ui::Font::Regular, ui::size::kDetail,
                c.accent);
        if (focused(id) && show) ring(list, chip, ui::px(10));
        L::item("header", "player-name", chip);
        if (pressed || activated(id)) open_dialog(Dialog::Name);
    }

    // Network tabs + refresh.
    float y = body.Min.y + ui::px(6);
    {
        const float tab_w = 170, tab_h = 40;
        auto tab = [&](const char *label, bool lan, bool available) {
            const int id = nav(1);
            const bool selected = lan_ == lan;
            ImGui::PushID(label);
            const bool pressed = ui::button(label, selected ? ui::Kind::Primary : ui::Kind::Ghost, tab_w, available && idle, tab_h);
            track_hover(id);
            const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
            L::item("body", std::string("network:") + label, r);
            ImGui::PopID();
            if ((pressed || activated(id)) && available && idle) select_network(lan);
        };
        const ImRect bar(ImVec2(body.Min.x, y), ImVec2(body.Min.x + ui::px(tab_w * 2 + 12), y + ui::px(tab_h + 8)));
        list->AddRectFilled(bar.Min, bar.Max, IM_COL32(22, 16, 24, 220), bar.GetHeight() * 0.5f);
        ImGui::SetCursorScreenPos(bar.Min + ImVec2(ui::px(4), ui::px(4)));
        tab("Online", false, state_.eos_available);
        ImGui::SameLine(0, ui::px(4));
        tab("Local network", true, state_.lan_available);
        // Refresh at the right, with when the list last changed.
        const float refresh_w = 128;
        ImGui::SetCursorScreenPos(ImVec2(body.Max.x - ui::px(refresh_w), y + ui::px(4)));
        const int id = nav(1);
        const bool pressed = ui::button(state_.busy ? "Searching##refresh" : "Refresh##refresh", ui::Kind::Secondary, refresh_w, idle, tab_h);
        track_hover(id);
        const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
        L::item("body", "button:Refresh", r);
        if ((pressed || activated(id)) && idle) search();
        const unsigned seconds = unsigned((SDL_GetTicks() - list_updated_ms_) / 1000);
        const std::string when = lan_ ? std::string("Listening for games on your network")
                                      : seconds < 3 ? std::string("Updated just now")
                                                    : "Updated " + std::to_string(seconds) + "s ago";
        const float ww = text_width(when, ui::Font::Regular, ui::size::kDetail);
        text_at(list, ImVec2(r.Min.x - ww - ui::px(14), r.Min.y + ui::px(12)), when, ui::Font::Regular, ui::size::kDetail, c.tertiary);
        y += ui::px(tab_h + 8) + ui::px(16);
    }

    // Action cards: Quick Play, Host, Join by address (LAN).
    {
        struct Card { const char *title, *detail; int kind; };
        std::vector<Card> cards = {
            {"Quick Play", lan_ ? "Join the best game on your network, or start one" : "Jump into the best open lobby, or start one", 0},
            {"Host a lobby", lan_ ? "Start a game friends on your network can see" : "Open a public lobby anyone can join", 1},
        };
        if (lan_) cards.push_back({"Join by address", "Type a friend's IP address", 2});
        const float h = ui::px(82), gap = ui::px(14);
        const float w = (body.GetWidth() - gap * float(cards.size() - 1)) / float(cards.size());
        for (std::size_t i = 0; i < cards.size(); ++i) {
            const auto &card = cards[i];
            const ImRect r(ImVec2(body.Min.x + float(i) * (w + gap), y), ImVec2(body.Min.x + float(i) * (w + gap) + w, y + h));
            ImGui::SetCursorScreenPos(r.Min);
            ImGui::PushID(int(i));
            const int id = nav(2);
            const bool pressed = ImGui::InvisibleButton("##card", r.GetSize());
            track_hover(id);
            const bool hot = ImGui::IsItemHovered() || (focused(id) && show);
            const bool enabled = idle;
            const float t = ui::animate(ImGui::GetItemID() + 1, hot ? 1.0f : 0.0f, 18.0f);
            if (card.kind == 0) {
                const ImU32 top = ui::mix(IM_COL32(150, 92, 30, 255), IM_COL32(186, 118, 40, 255), t);
                const ImU32 bottom = ui::mix(IM_COL32(96, 52, 18, 255), IM_COL32(124, 70, 24, 255), t);
                list->AddRectFilled(r.Min, r.Max, bottom, ui::px(10));
                list->AddRectFilled(r.Min, ImVec2(r.Max.x, r.GetCenter().y), top, ui::px(10), ImDrawFlags_RoundCornersTop);
                list->AddRectFilledMultiColor(ImVec2(r.Min.x, r.GetCenter().y - ui::px(1)), ImVec2(r.Max.x, r.Max.y - ui::px(10)),
                                              top, top, bottom, bottom);
                list->AddRect(r.Min, r.Max, ui::fade(c.accent, 0.9f), ui::px(10), ui::px(1.5f));
            } else {
                list->AddRectFilled(r.Min, r.Max, ui::mix(IM_COL32(26, 19, 28, 230), IM_COL32(44, 32, 40, 240), t), ui::px(10));
                list->AddRect(r.Min, r.Max, ui::fade(hot ? c.accent : c.separator, hot ? 0.7f : 0.9f), ui::px(10));
            }
            // Icon: a play triangle, a crown-like plus, or an arrow.
            const ImVec2 ic(r.Min.x + ui::px(34), r.GetCenter().y);
            const ImU32 ink = card.kind == 0 ? IM_COL32(255, 240, 214, 255) : c.accent;
            const float s = ui::px(11);
            if (card.kind == 0) {
                list->AddTriangleFilled(ic + ImVec2(-s * 0.7f, -s), ic + ImVec2(-s * 0.7f, s), ic + ImVec2(s, 0), ink);
            } else if (card.kind == 1) {
                list->AddLine(ic - ImVec2(s, 0), ic + ImVec2(s, 0), ink, ui::px(3));
                list->AddLine(ic - ImVec2(0, s), ic + ImVec2(0, s), ink, ui::px(3));
            } else {
                list->AddLine(ic - ImVec2(s, 0), ic + ImVec2(s * 0.8f, 0), ink, ui::px(3));
                list->AddTriangleFilled(ic + ImVec2(s * 0.3f, -s * 0.7f), ic + ImVec2(s * 0.3f, s * 0.7f), ic + ImVec2(s * 1.2f, 0), ink);
            }
            const float tx = r.Min.x + ui::px(66), tw = r.Max.x - tx - ui::px(12);
            text_at(list, ImVec2(tx, r.Min.y + ui::px(18)), card.title, ui::Font::Semibold, ui::size::kLead + 3,
                    card.kind == 0 ? IM_COL32(255, 244, 224, 255) : c.text, tw);
            text_at(list, ImVec2(tx, r.Min.y + ui::px(46)), card.detail, ui::Font::Regular, ui::size::kDetail,
                    card.kind == 0 ? IM_COL32(244, 220, 186, 255) : c.secondary, tw);
            if (!enabled) list->AddRectFilled(r.Min, r.Max, IM_COL32(8, 6, 10, 120), ui::px(10));
            if (focused(id) && show) ring(list, r, ui::px(10));
            L::item("body", std::string("card:") + card.title, r);
            ImGui::PopID();
            if ((pressed || activated(id)) && enabled) {
                if (card.kind == 0) quick_play();
                else if (card.kind == 1) open_dialog(Dialog::Host);
                else open_dialog(Dialog::JoinAddress);
            }
        }
        y += h + ui::px(22);
    }

    // Lobby list: heading, search, filter, rows.
    const auto rooms = visible_rooms();
    {
        unsigned total = 0;
        for (const auto &room : state_.rooms) total += room.lan == lan_ ? 1 : 0;
        const std::string heading = lan_ ? "Games on your network" : "Public lobbies";
        text_at(list, ImVec2(body.Min.x, y + ui::px(8)), heading, ui::Font::Semibold, ui::size::kLead + 2, c.text);
        const float hw = text_width(heading, ui::Font::Semibold, ui::size::kLead + 2);
        const std::string count = std::to_string(rooms.size()) + (rooms.size() == total ? "" : " of " + std::to_string(total));
        const ImRect badge(ImVec2(body.Min.x + hw + ui::px(10), y + ui::px(8)),
                           ImVec2(body.Min.x + hw + ui::px(22) + text_width(count, ui::Font::Semibold, ui::size::kDetail), y + ui::px(28)));
        list->AddRectFilled(badge.Min, badge.Max, ui::fade(c.accent, 0.2f), badge.GetHeight() * 0.5f);
        text_at(list, badge.Min + ImVec2(ui::px(6), ui::px(3)), count, ui::Font::Semibold, ui::size::kDetail, c.accent);

        // Hide full toggle, then the search box, from the right.
        const float search_w = std::min(320.0f, body.GetWidth() / scale * 0.32f);
        const float toggle_w = 132;
        ImGui::SetCursorScreenPos(ImVec2(body.Max.x - ui::px(search_w + toggle_w + 10), y));
        int id = nav(3);
        std::array<char, 96> buffer{};
        std::snprintf(buffer.data(), buffer.size(), "%s", filter_.c_str());
        const ImGuiID field = ImGui::GetCurrentWindow()->GetID("##lobby-search");
        if (activated(id)) ImGui::SetKeyboardFocusHere();
        if (release_text_ && ImGui::GetActiveID() == field) { ImGui::ClearActiveID(); release_text_ = false; }
        if (ui::search_box("##lobby-search", buffer.data(), buffer.size(), "Search lobbies", search_w))
            filter_ = buffer.data();
        const ImRect sr(ImVec2(body.Max.x - ui::px(search_w + toggle_w + 10), y),
                        ImVec2(body.Max.x - ui::px(toggle_w + 10), y + ui::px(36)));
        if (ImGui::IsMouseHoveringRect(sr.Min, sr.Max) && ImGui::GetIO().MouseDelta.x != 0) focus_ = id;
        if (focused(id) && show && ImGui::GetActiveID() != field) ring(list, sr, ui::px(10));
        L::item("body", "lobby-search", sr);

        ImGui::SetCursorScreenPos(ImVec2(body.Max.x - ui::px(toggle_w), y));
        id = nav(3);
        const bool pressed = ui::button(hide_full_ ? "Show all##full" : "Hide full##full", hide_full_ ? ui::Kind::Primary : ui::Kind::Secondary,
                                        toggle_w, true, 36);
        track_hover(id);
        const ImRect tr(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(id) && show) ring(list, tr, tr.GetHeight() * 0.5f);
        L::item("body", "filter:full", tr);
        if (pressed || activated(id)) hide_full_ = !hide_full_;
        y += ui::px(48);
    }
    const ImRect area(ImVec2(body.Min.x, y), ImVec2(body.Max.x, body.Max.y));
    panel(list, area, ui::px(10), 0.7f);
    // Column titles.
    const float col_ping = area.Max.x - ui::px(490), col_players = area.Max.x - ui::px(380), col_status = area.Max.x - ui::px(220);
    text_at(list, ImVec2(area.Min.x + ui::px(18), area.Min.y + ui::px(10)), "LOBBY", ui::Font::Semibold, ui::size::kSmall, c.tertiary);
    text_at(list, ImVec2(col_ping, area.Min.y + ui::px(10)), "PING", ui::Font::Semibold, ui::size::kSmall, c.tertiary);
    text_at(list, ImVec2(col_players, area.Min.y + ui::px(10)), "PLAYERS", ui::Font::Semibold, ui::size::kSmall, c.tertiary);
    text_at(list, ImVec2(col_status, area.Min.y + ui::px(10)), "STATUS", ui::Font::Semibold, ui::size::kSmall, c.tertiary);
    L::rule(list, area.Min.x + ui::px(12), area.Max.x - ui::px(12), area.Min.y + ui::px(32), 0.25f);

    const ImRect inner(ImVec2(area.Min.x + ui::px(6), area.Min.y + ui::px(38)), ImVec2(area.Max.x - ui::px(6), area.Max.y - ui::px(6)));
    ImGui::SetCursorScreenPos(inner.Min);
    ImGui::BeginChild("##lobbies", inner.GetSize(), ImGuiChildFlags_None, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav);
    ImDrawList *rl = ImGui::GetWindowDrawList();
    if (rooms.empty()) {
        const ImVec2 center = inner.GetCenter();
        std::string title, detail;
        if (state_.busy) { title = lan_ ? "Looking for games..." : "Searching for lobbies..."; detail = "This only takes a moment."; }
        else if (!filter_.empty() || hide_full_) { title = "No lobbies match"; detail = "Clear the search or show full lobbies."; }
        else if (lan_ && !state_.lan_available) { title = "Local network unavailable"; detail = "Check your network connection."; }
        else if (!lan_ && !state_.eos_available) { title = "Online play unavailable"; detail = "Try Local network instead."; }
        else { title = lan_ ? "No games on your network yet" : "No public lobbies right now";
               detail = "Host one and your friends will see it here."; }
        if (state_.busy) ui::spinner(ImVec2(center.x, center.y - ui::px(40)), ui::px(12), c.accent);
        const float tw = text_width(title, ui::Font::Semibold, ui::size::kLead + 2);
        text_at(rl, ImVec2(center.x - tw * 0.5f, center.y - ui::px(18)), title, ui::Font::Semibold, ui::size::kLead + 2, c.text);
        const float dw = text_width(detail, ui::Font::Regular, ui::size::kBody);
        text_at(rl, ImVec2(center.x - dw * 0.5f, center.y + ui::px(10)), detail, ui::Font::Regular, ui::size::kBody, c.secondary);
    }
    const float row_h = ui::px(58);
    for (std::size_t i = 0; i < rooms.size(); ++i) {
        const auto &room = rooms[i];
        ImGui::PushID(room.id.c_str());
        const int id = nav(10 + int(i));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImRect r(at, ImVec2(at.x + ImGui::GetContentRegionAvail().x, at.y + row_h));
        const bool pressed = ImGui::InvisibleButton("##row", r.GetSize());
        track_hover(id);
        if (focused(id) && scroll_to_focus_) ImGui::SetScrollHereY(0.5f);
        const bool joinable = multiplayer_room_joinable(room);
        const bool hot = ImGui::IsItemHovered() || (focused(id) && show);
        const float t = ui::animate(ImGui::GetItemID() + 1, hot ? 1.0f : 0.0f, 20.0f);
        rl->AddRectFilled(r.Min, r.Max, ui::mix(i % 2 ? IM_COL32(255, 255, 255, 6) : IM_COL32(0, 0, 0, 0),
                                                 IM_COL32(120, 80, 40, 70), t), ui::px(8));
        if (hot) rl->AddRectFilled(r.Min, ImVec2(r.Min.x + ui::px(3), r.Max.y), c.accent, ui::px(2));
        const ImU32 ink = joinable ? c.text : c.tertiary;
        const std::string name = room.name.empty() ? "Unnamed lobby" : room.name;
        text_at(rl, r.Min + ImVec2(ui::px(14), ui::px(9)), name, ui::Font::Semibold, ui::size::kLead, ink,
                col_ping - r.Min.x - ui::px(24));
        const std::string sub = std::string(room.lan ? "Local network" : "Online") +
                                (room.compatible ? "" : "  |  different game version");
        text_at(rl, r.Min + ImVec2(ui::px(14), ui::px(32)), sub, ui::Font::Regular, ui::size::kDetail,
                room.compatible ? c.tertiary : c.danger, col_ping - r.Min.x - ui::px(24));
        // Ping to the host: bars and milliseconds ("..." while the first probe is out).
        ping_bars(rl, ImVec2(col_ping, r.GetCenter().y - ui::px(9)), ui::px(18), room.ping_ms);
        text_at(rl, ImVec2(col_ping + ui::px(24), r.Min.y + ui::px(19)),
                room.ping_ms >= 0 ? std::to_string(room.ping_ms) + " ms" : std::string(room.compatible ? "..." : "-"),
                ui::Font::Regular, ui::size::kDetail, room.ping_ms >= 0 ? c.secondary : c.tertiary);
        // Player pips, one per slot.
        const unsigned max = room.max == 0 ? kSlots : room.max;
        for (unsigned s = 0; s < std::min(max, 8u); ++s) {
            const ImVec2 pc(col_players + ui::px(8) + float(s) * ui::px(20), r.GetCenter().y);
            if (s < room.members) rl->AddCircleFilled(pc, ui::px(6.5f), slot_color(s, joinable ? 1.0f : 0.5f));
            else rl->AddCircle(pc, ui::px(6), ui::fade(c.tertiary, 0.6f), 0, ui::px(1.5f));
        }
        text_at(rl, ImVec2(col_players + ui::px(8) + float(std::min(max, 8u)) * ui::px(20), r.Min.y + ui::px(19)),
                std::to_string(room.members) + "/" + std::to_string(max), ui::Font::Regular, ui::size::kDetail, c.secondary);
        // Status pill.
        const char *state_text = !room.compatible ? "Incompatible" : !joinable ? "Full" : room.in_progress ? "In game" : "Open";
        const ImU32 pill = !room.compatible ? c.danger : !joinable ? c.tertiary : room.in_progress ? c.accent : c.success;
        const float pw = text_width(state_text, ui::Font::Semibold, ui::size::kDetail) + ui::px(20);
        const ImRect pr(ImVec2(col_status, r.GetCenter().y - ui::px(11)), ImVec2(col_status + pw, r.GetCenter().y + ui::px(11)));
        rl->AddRectFilled(pr.Min, pr.Max, ui::fade(pill, 0.18f), pr.GetHeight() * 0.5f);
        rl->AddCircleFilled(ImVec2(pr.Min.x + ui::px(9), pr.GetCenter().y), ui::px(3), pill);
        text_at(rl, ImVec2(pr.Min.x + ui::px(16), pr.Min.y + ui::px(3)), state_text, ui::Font::Semibold, ui::size::kDetail, pill);
        // Join affordance.
        if (joinable) {
            const char *join = room.in_progress ? "Drop in" : "Join";
            const float jw = text_width(join, ui::Font::Semibold, ui::size::kBody) + ui::px(32);
            const ImRect jr(ImVec2(r.Max.x - jw - ui::px(12), r.GetCenter().y - ui::px(16)), ImVec2(r.Max.x - ui::px(12), r.GetCenter().y + ui::px(16)));
            rl->AddRectFilled(jr.Min, jr.Max, hot ? c.primary : ui::fade(c.primary, 0.0f), jr.GetHeight() * 0.5f);
            rl->AddRect(jr.Min, jr.Max, ui::fade(c.accent, hot ? 1.0f : 0.55f), jr.GetHeight() * 0.5f, ui::px(1.5f));
            text_at(rl, jr.Min + ImVec2(ui::px(16), ui::px(7)), join, ui::Font::Semibold, ui::size::kBody, hot ? c.primary_text : c.accent);
        }
        if (focused(id) && show) ring(rl, r, ui::px(8));
        L::item("body", "room:" + room.id, r);
        ImGui::PopID();
        if ((pressed || activated(id)) && joinable && idle) dispatch(Action::Join, room.id);
    }
    ImGui::EndChild();

    // Footer: prompts and Back.
    const float button_y = footer.Min.y + std::round((footer.GetHeight() - ui::px(36)) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(footer.Max.x - ui::px(110), button_y));
    const int back_id = nav(1000);
    const bool back = ui::button("Back##close", ui::Kind::Secondary, 110, true, 36);
    track_hover(back_id);
    const ImRect br(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (focused(back_id) && show) ring(list, br, br.GetHeight() * 0.5f);
    L::item("footer", "button:Back", br);
    if (back || activated(back_id)) close();

    L::Device device = ui::gamepad_in_use() ? L::Device::Xbox : L::Device::Keyboard;
    L::forced_device(device);
    std::vector<L::Prompt> prompts = {
        {theme::Prompt::Confirm, -1, "Enter", nullptr, "Select"},
        {theme::Prompt::PagePrev, int(theme::Prompt::PageNext), "", nullptr, "Online / LAN"},
        {theme::Prompt::Alternate, -1, "", nullptr, "Quick Play"},
        {theme::Prompt::Extra, -1, "F5", nullptr, "Refresh"},
        {theme::Prompt::Start, -1, "", nullptr, "Host"},
        {theme::Prompt::Back, -1, "Esc", nullptr, "Back"},
    };
    if (device == L::Device::Keyboard) {
        prompts.erase(std::remove_if(prompts.begin(), prompts.end(), [](const L::Prompt &p) { return p.key && !*p.key; }), prompts.end());
        prompts.insert(prompts.begin() + 1, {theme::Prompt::Select, -1, "Tab", nullptr, "Move"});
    }
    const float ph = ui::px(24);
    L::prompts(list, ImVec2(footer.Min.x, footer.Min.y + std::round((footer.GetHeight() - ph) * 0.5f)), ph,
               std::max(0.0f, br.Min.x - footer.Min.x - ui::px(12)), prompts, device);
}

void MultiplayerScreen::draw_lobby(float scale) {
    const auto &c = ui::palette();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList *list = ImGui::GetWindowDrawList();
    const L::Frame frame = L::make_frame(display, scale, 104, 58);
    const ImRect header = L::column(frame.header, 1120, scale);
    const ImRect body = L::column(frame.body, 1120, scale);
    const ImRect footer = L::column(frame.footer, 1120, scale);
    L::region("header", header);
    L::region("body", body);
    L::region("footer", footer);
    const bool show = show_focus_;

    bool lan_room = lan_;
    for (const auto &room : state_.rooms)
        if (room.id == state_.current_room_id) lan_room = room.lan;
    const std::string room_name = current_room_name();
    text_at(list, header.Min, state_.hosting ? "YOUR LOBBY" : "LOBBY", ui::Font::Semibold, ui::size::kSmall, c.accent);
    L::title(list, "header", "title", header.Min + ImVec2(0, ui::px(18)), room_name.c_str(), std::round(34 * scale), c.text,
             header.GetWidth() * 0.7f);
    std::string where = lan_room ? "Local network" : "Online  |  Public";
    if (state_.in_game) where += "  |  Game in progress";
    const std::string status = state_.status.empty() ? where : where + "  |  " + state_.status;
    if (state_.busy) ui::spinner(ImVec2(header.Min.x + ui::px(7), header.Min.y + ui::px(76)), ui::px(6), c.accent);
    L::text(list, "header", "status", ImVec2(header.Min.x + (state_.busy ? ui::px(20) : 0), header.Min.y + ui::px(67)), status,
            ui::Font::Regular, ui::size::kBody, c.secondary, header.GetWidth() * 0.75f);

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
    const float gap = ui::px(14);
    const int cols = narrow ? 2 : 4;
    const float card_w = (body.GetWidth() - gap * float(cols - 1)) / float(cols);
    const float room_h = body.GetHeight() - ui::px(12 + 6 + 66 + 16);
    const float card_h = narrow ? std::clamp((room_h - gap) * 0.5f, ui::px(130), ui::px(200))
                                : std::clamp(room_h, ui::px(200), ui::px(320));
    const float top = body.Min.y + ui::px(12);
    const float t = float(ImGui::GetTime());
    for (unsigned s = 0; s < kSlots; ++s) {
        const int col = int(s) % cols, row = int(s) / cols;
        const ImRect r(ImVec2(body.Min.x + float(col) * (card_w + gap), top + float(row) * (card_h + gap)),
                       ImVec2(body.Min.x + float(col) * (card_w + gap) + card_w, top + float(row) * (card_h + gap) + card_h));
        const MultiplayerMember *m = by_slot[s];
        const float rounding = ui::px(12);
        if (m) {
            list->AddRectFilled(r.Min, r.Max, IM_COL32(24, 18, 26, 240), rounding);
            // Hero colour band and glow.
            const ImRect band(r.Min, ImVec2(r.Max.x, r.Min.y + ui::px(44)));
            list->AddRectFilled(band.Min, band.Max, slot_color(s, 0.9f), rounding, ImDrawFlags_RoundCornersTop);
            list->AddRectFilledMultiColor(ImVec2(r.Min.x, band.Max.y), ImVec2(r.Max.x, band.Max.y + ui::px(50)),
                                          slot_color(s, 0.25f), slot_color(s, 0.25f), slot_color(s, 0.0f), slot_color(s, 0.0f));
            list->AddRect(r.Min, r.Max, m->local ? slot_color(s) : ui::fade(c.separator, 0.9f), rounding,
                          m->local ? ui::px(2) : ui::px(1));
            text_at(list, band.Min + ImVec2(ui::px(14), ui::px(6)), "PLAYER " + std::to_string(s + 1), ui::Font::Semibold,
                    ui::size::kDetail, IM_COL32(255, 255, 255, 235));
            text_at(list, band.Min + ImVec2(ui::px(14), ui::px(23)), slot_hero(s), ui::Font::Regular, ui::size::kSmall,
                    IM_COL32(255, 255, 255, 190));
            if (!m->local && m->ping_ms >= 0) {
                const std::string ms = std::to_string(m->ping_ms) + " ms";
                const float mw = text_width(ms, ui::Font::Regular, ui::size::kSmall);
                ping_bars(list, ImVec2(band.Max.x - ui::px(30), band.Min.y + ui::px(12)), ui::px(18), m->ping_ms);
                text_at(list, ImVec2(band.Max.x - ui::px(38) - mw, band.Min.y + ui::px(14)), ms, ui::Font::Regular, ui::size::kSmall,
                        IM_COL32(255, 255, 255, 220));
            }
            // Avatar circle with the initial.
            const float av = narrow ? ui::px(22) : std::clamp(card_h * 0.13f, ui::px(30), ui::px(42));
            const float spare = r.Max.y - band.Max.y - (av * 2 + ui::px(64));
            const ImVec2 ac(narrow ? r.Min.x + ui::px(14) + av : r.GetCenter().x,
                            band.Max.y + (narrow ? ui::px(16) : std::max(ui::px(16), spare * 0.5f)) + av);
            list->AddCircleFilled(ac, av, slot_color(s, 0.22f));
            list->AddCircle(ac, av, slot_color(s), 0, ui::px(2));
            const std::string name = m->name.empty() ? "Player" : m->name;
            const std::string initial(1, char(std::toupper(static_cast<unsigned char>(name[0]))));
            const float iw = text_width(initial, ui::Font::Semibold, ui::size::kHeading);
            text_at(list, ac - ImVec2(iw * 0.5f, ui::px(17)), initial, ui::Font::Semibold, ui::size::kHeading, c.text);
            const float name_y = narrow ? band.Max.y + ui::px(14) : ac.y + av + ui::px(12);
            const float name_x = narrow ? ac.x + av + ui::px(12) : r.Min.x + ui::px(12);
            const float name_w = r.Max.x - name_x - ui::px(12);
            const std::string shown = ui::fit_end(name, ui::Font::Semibold, ui::size::kLead + 2, name_w);
            const float nw = text_width(shown, ui::Font::Semibold, ui::size::kLead + 2);
            text_at(list, ImVec2(narrow ? name_x : r.GetCenter().x - nw * 0.5f, name_y), shown, ui::Font::Semibold, ui::size::kLead + 2, c.text);
            // Badges.
            std::vector<std::pair<std::string, ImU32>> badges;
            if (m->owner) badges.push_back({"Host", c.accent});
            if (m->local) badges.push_back({"You", slot_color(s)});
            float bw_total = 0;
            for (const auto &b : badges) bw_total += text_width(b.first, ui::Font::Semibold, ui::size::kSmall) + ui::px(18) + ui::px(6);
            float bx = narrow ? name_x : r.GetCenter().x - (bw_total - ui::px(6)) * 0.5f;
            const float by = name_y + ui::px(28);
            for (const auto &b : badges) {
                const float bw = text_width(b.first, ui::Font::Semibold, ui::size::kSmall) + ui::px(18);
                list->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + ui::px(20)), ui::fade(b.second, 0.2f), ui::px(10));
                text_at(list, ImVec2(bx + ui::px(9), by + ui::px(3)), b.first, ui::Font::Semibold, ui::size::kSmall, b.second);
                bx += bw + ui::px(6);
            }
            L::item("body", "member:" + m->id, r);
        } else {
            // Empty slot: dashed outline and a gentle pulse.
            const float pulse = 0.35f + 0.25f * (0.5f + 0.5f * std::sin(t * 2.4f + float(s)));
            list->AddRectFilled(r.Min, r.Max, IM_COL32(16, 12, 18, 160), rounding);
            const float dash = ui::px(10), step = ui::px(18);
            const ImU32 dc = ui::fade(c.tertiary, pulse);
            for (float x = r.Min.x + rounding; x < r.Max.x - rounding; x += step) {
                list->AddLine(ImVec2(x, r.Min.y), ImVec2(std::min(x + dash, r.Max.x - rounding), r.Min.y), dc, ui::px(1.5f));
                list->AddLine(ImVec2(x, r.Max.y), ImVec2(std::min(x + dash, r.Max.x - rounding), r.Max.y), dc, ui::px(1.5f));
            }
            for (float yy = r.Min.y + rounding; yy < r.Max.y - rounding; yy += step) {
                list->AddLine(ImVec2(r.Min.x, yy), ImVec2(r.Min.x, std::min(yy + dash, r.Max.y - rounding)), dc, ui::px(1.5f));
                list->AddLine(ImVec2(r.Max.x, yy), ImVec2(r.Max.x, std::min(yy + dash, r.Max.y - rounding)), dc, ui::px(1.5f));
            }
            text_at(list, r.Min + ImVec2(ui::px(14), ui::px(12)), "PLAYER " + std::to_string(s + 1), ui::Font::Semibold,
                    ui::size::kDetail, slot_color(s, 0.6f));
            const std::string open = "Open slot";
            const float ow = text_width(open, ui::Font::Semibold, ui::size::kLead);
            text_at(list, ImVec2(r.GetCenter().x - ow * 0.5f, r.GetCenter().y - ui::px(14)), open, ui::Font::Semibold, ui::size::kLead, c.secondary);
            const int dots = int(t * 2.0f) % 4;
            const std::string waiting = std::string(state_.in_game ? "Can drop in" : "Waiting") + std::string(state_.in_game ? 0 : dots, '.');
            const float ww = text_width(state_.in_game ? "Can drop in" : "Waiting...", ui::Font::Regular, ui::size::kDetail);
            text_at(list, ImVec2(r.GetCenter().x - ww * 0.5f, r.GetCenter().y + ui::px(10)), waiting, ui::Font::Regular, ui::size::kDetail, c.tertiary);
            ui::request_frames(1);
        }
    }

    // How friends find you, under the slots.
    float y = top + float(kSlots / cols) * (card_h + gap) + ui::px(6);
    {
        const ImRect info(ImVec2(body.Min.x, y), ImVec2(body.Max.x, y + ui::px(66)));
        panel(list, info, ui::px(10), 0.6f);
        std::string line1, line2;
        if (lan_room) {
            if (state_.hosting && !state_.local_address.empty()) {
                line1 = "Friends on your network see this game under Local network.";
                line2 = "Or they can choose Join by address and type " + state_.local_address;
            } else {
                line1 = "Everyone on this network can see this game under Local network.";
                line2 = "Players can drop in after the game has started.";
            }
        } else {
            line1 = state_.hosting ? "Your lobby is public: anyone can find \"" + room_name + "\" under Online."
                                   : "You're in a public lobby. The host starts the game.";
            line2 = "Players can drop in after the game has started.";
        }
        text_at(list, info.Min + ImVec2(ui::px(16), ui::px(13)), line1, ui::Font::Semibold, ui::size::kBody, c.text,
                info.GetWidth() - ui::px(200));
        text_at(list, info.Min + ImVec2(ui::px(16), ui::px(37)), line2, ui::Font::Regular, ui::size::kDetail, c.secondary,
                info.GetWidth() - ui::px(200));
        if (lan_room && state_.hosting && !state_.local_address.empty()) {
            ImGui::SetCursorScreenPos(ImVec2(info.Max.x - ui::px(170), info.Min.y + ui::px(15)));
            const int id = nav(5);
            const bool pressed = ui::button("Copy address", ui::Kind::Secondary, 154, true, 36);
            track_hover(id);
            const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
            L::item("body", "button:Copy address", r);
            if (pressed || activated(id)) ImGui::SetClipboardText(state_.local_address.c_str());
        }
    }

    // Footer: Start game (host) or waiting, Leave.
    const float bh = 44;
    const float button_y = footer.Min.y + std::round((footer.GetHeight() - ui::px(bh)) * 0.5f);
    float right = footer.Max.x;
    int primary_id = -1;
    if (state_.in_game) {
        const float w = 190;
        right -= ui::px(w);
        ImGui::SetCursorScreenPos(ImVec2(right, button_y));
        primary_id = nav(6);
        const bool pressed = ui::button("Back to game", ui::Kind::Primary, w, true, bh);
        track_hover(primary_id);
        const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(primary_id) && show) ring(list, r, r.GetHeight() * 0.5f);
        L::item("footer", "button:Back to game", r);
        if (pressed || activated(primary_id)) { done_ = true; }
    } else if (state_.hosting) {
        const float w = 210;
        right -= ui::px(w);
        ImGui::SetCursorScreenPos(ImVec2(right, button_y));
        primary_id = nav(6);
        const std::string label = "Start game  (" + std::to_string(filled) + "/" + std::to_string(kSlots) + ")##start";
        const bool pressed = ui::button(label.c_str(), ui::Kind::Primary, w, can_launch() && !state_.busy, bh);
        track_hover(primary_id);
        const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        if (focused(primary_id) && show) ring(list, r, r.GetHeight() * 0.5f);
        L::item("footer", "button:Start game", r);
        if ((pressed || activated(primary_id)) && can_launch() && !state_.busy) dispatch(Action::Launch);
    } else {
        const std::string waiting = "Waiting for the host to start";
        const float ww = text_width(waiting, ui::Font::Semibold, ui::size::kBody);
        right -= ww + ui::px(40);
        ui::spinner(ImVec2(right + ui::px(10), footer.GetCenter().y), ui::px(7), c.accent);
        text_at(list, ImVec2(right + ui::px(26), footer.GetCenter().y - ui::px(9)), waiting, ui::Font::Semibold, ui::size::kBody, c.accent);
    }
    right -= ui::px(12) + ui::px(150);
    ImGui::SetCursorScreenPos(ImVec2(right, button_y));
    const int leave_id = nav(6);
    const bool leave = ui::button(state_.hosting ? "Close lobby##leave" : "Leave lobby##leave", ui::Kind::Secondary, 150, true, bh);
    track_hover(leave_id);
    const ImRect lr(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (focused(leave_id) && show) ring(list, lr, lr.GetHeight() * 0.5f);
    L::item("footer", "button:Leave", lr);
    if (leave || activated(leave_id)) request_leave();
    // Default focus on the main action when the lobby first opens.
    if (!lobby_focused_ && primary_id >= 0) { default_focus_ = primary_id; lobby_focused_ = true; }

    L::Device device = ui::gamepad_in_use() ? L::Device::Xbox : L::Device::Keyboard;
    L::forced_device(device);
    std::vector<L::Prompt> prompts = {{theme::Prompt::Confirm, -1, "Enter", nullptr, "Select"}};
    if (can_launch()) prompts.push_back({theme::Prompt::Start, -1, "", nullptr, "Start game"});
    prompts.push_back({theme::Prompt::Back, -1, "Esc", nullptr, state_.hosting ? "Close lobby" : "Leave"});
    if (device == L::Device::Keyboard)
        prompts.erase(std::remove_if(prompts.begin(), prompts.end(), [](const L::Prompt &p) { return p.key && !*p.key; }), prompts.end());
    const float ph = ui::px(24);
    L::prompts(list, ImVec2(footer.Min.x, footer.Min.y + std::round((footer.GetHeight() - ph) * 0.5f)), ph,
               std::max(0.0f, right - footer.Min.x - ui::px(12)), prompts, device);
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
    ImGui::SetNextWindowFocus();
    ImGui::Begin("##mp_dialog", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav);
    ImDrawList *list = ImGui::GetWindowDrawList();
    const ImRect box(pos, pos + ImVec2(w, h));
    list->AddRectFilled(box.Min + ImVec2(0, ui::px(6)), box.Max + ImVec2(0, ui::px(6)), IM_COL32(0, 0, 0, 120), ui::px(14));
    list->AddRectFilled(box.Min, box.Max, IM_COL32(28, 21, 30, 252), ui::px(14));
    list->AddRect(box.Min, box.Max, ui::fade(c.accent, 0.5f), ui::px(14));
    const float pad = ui::px(24);
    const float inner_w = (w - pad * 2) / ui::scale();

    auto close_dialog = [&] { dialog_ = Dialog::None; focus_ = dialog_focus_; };
    auto field = [&](const char *id_text, const char *hint, int row, std::size_t max) {
        const int id = nav(row);
        std::array<char, 128> buffer{};
        std::snprintf(buffer.data(), std::min(buffer.size(), max + 1), "%s", edit_text_.c_str());
        const ImGuiID gid = ImGui::GetCurrentWindow()->GetID(id_text);
        if (want_text_focus_ || activated(id)) { ImGui::SetKeyboardFocusHere(); want_text_focus_ = false; focus_ = id; }
        if (release_text_ && ImGui::GetActiveID() == gid) { ImGui::ClearActiveID(); release_text_ = false; }
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ui::text_field(id_text, buffer.data(), std::min(buffer.size(), max + 1), hint, inner_w)) edit_text_ = buffer.data();
        const ImRect r(at, at + ImVec2(ui::px(inner_w), ui::px(36)));
        if (focused(id) && show && ImGui::GetActiveID() != gid) ring(list, r, ui::px(10));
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
        text_at(list, box.Min + ImVec2(pad, pad), title, ui::Font::Semibold, ui::size::kHeading - 4, c.text);
        if (!detail.empty())
            text_at(list, box.Min + ImVec2(pad, pad + ui::px(34)), detail, ui::Font::Regular, ui::size::kBody, c.secondary, w - pad * 2);
    };
    const bool confirm = activate_ == -2; // Enter / Start in the field

    switch (dialog_) {
    case Dialog::Host: {
        heading("Host a lobby", host_lan_ ? "Local network games are listed under your player name."
                                          : "Name it so players can spot it in the browser.");
        ImGui::SetCursorScreenPos(box.Min + ImVec2(pad, pad + ui::px(70)));
        field("##lobby-name", "Lobby name", 0, 63);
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
        if (dialog_fresh_) default_focus_ = int(rows_.size()) - 1;
        if (pressed == 0) close_dialog();
        else if (pressed == 1 || confirm) host();
        break;
    }
    case Dialog::JoinAddress: {
        heading("Join by address", "Your friend's IP address, e.g. 192.168.1.20");
        ImGui::SetCursorScreenPos(box.Min + ImVec2(pad, pad + ui::px(70)));
        field("##join-address", "IP address or host:port", 0, 127);
        if (!recent_addresses_.empty()) {
            text_at(list, box.Min + ImVec2(pad, pad + ui::px(118)), "Recent", ui::Font::Semibold, ui::size::kSmall, c.tertiary);
            ImGui::SetCursorScreenPos(box.Min + ImVec2(pad, pad + ui::px(138)));
            for (std::size_t i = 0; i < recent_addresses_.size(); ++i) {
                if (i) ImGui::SameLine(0, ui::px(8));
                const int id = nav(1);
                ImGui::PushID(int(i));
                const bool pressed = ui::button(recent_addresses_[i].c_str(), ui::Kind::Secondary, 0, true, 32);
                track_hover(id);
                const ImRect r(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                if (focused(id) && show) ring(list, r, r.GetHeight() * 0.5f);
                ImGui::PopID();
                if (pressed || activated(id)) edit_text_ = recent_addresses_[i];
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
        field("##player-name", "Player name", 0, 63);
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
    if (outside && dialog_ != Dialog::None) close_dialog();
    if (release_text_) release_text_ = false;
}

} // namespace gdl
