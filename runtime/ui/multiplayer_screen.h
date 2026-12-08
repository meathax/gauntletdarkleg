#ifndef GDL_UI_MULTIPLAYER_SCREEN_H
#define GDL_UI_MULTIPLAYER_SCREEN_H

#include "host_screen.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gdl {

struct MultiplayerRoom {
    std::string id;
    std::string name;
    unsigned members = 0;
    unsigned max = 0;
    bool compatible = true;
    bool lan = false;
    // The room's game has already started; joining drops the player into the running game.
    bool in_progress = false;
    // Round trip to the room's host in milliseconds; -1 = not measured yet.
    int ping_ms = -1;
};

// Browser order: joinable rooms first, then lowest ping (unmeasured last), fuller, by name.
bool multiplayer_room_before(const MultiplayerRoom &a, const MultiplayerRoom &b);

struct MultiplayerMember {
    std::string id;
    std::string name;
    unsigned player = 0;
    bool local = false;
    bool owner = false;
    // Round-trip time to this member in milliseconds; -1 = unknown/local.
    int ping_ms = -1;
};

struct MultiplayerScreenSnapshot {
    std::string player_name;
    std::string status;
    std::string current_room_id;
    std::vector<MultiplayerRoom> rooms;
    std::vector<MultiplayerMember> members;
    bool hosting = false;
    bool busy = false;
    bool in_game = false; // the party is already playing: no Start game
    bool lan_available = true;
    bool eos_available = true;
    // This PC's address on the local network ("192.168.1.20"), shown to a LAN host so friends
    // can type it in. Empty when unknown.
    std::string local_address;
};

enum class MultiplayerScreenActionType {
    SetPlayerName,
    HostLan,
    HostEos,
    SearchLan,
    SearchEos,
    Join,
    JoinEndpoint,
    Leave,
    Launch,
    Close,
    ChangeHero   // the "Playing as" chip with a locked name: the host shows the saved heroes
};

struct MultiplayerScreenAction {
    MultiplayerScreenActionType type = MultiplayerScreenActionType::Close;
    // Player name for SetPlayerName, lobby name for HostEos, room id for Join, address for
    // JoinEndpoint; empty for the other actions.
    std::string value;
};

// Quick Play: the best lobby of one network to drop into, or nullptr when none is open. Lobbies
// still in their room come before games already running, fuller lobbies before emptier ones.
const MultiplayerRoom *multiplayer_quick_play_pick(const std::vector<MultiplayerRoom> &rooms, bool lan);
bool multiplayer_room_joinable(const MultiplayerRoom &room);

class MultiplayerScreen final : public HostScreen {
public:
    using SnapshotCallback = std::function<MultiplayerScreenSnapshot()>;
    using ActionCallback = std::function<void(const MultiplayerScreenAction &)>;

    MultiplayerScreen(SnapshotCallback snapshot, ActionCallback action);

    bool process_event(const SDL_Event &event) override;
    void draw(float ui_scale) override;
    bool done() const override { return done_; }

    // Tests and captures: open a dialog / pick a network as if the player had.
    enum class Dialog { None, Host, JoinAddress, Name, ConfirmLeave };
    void open_dialog(Dialog dialog);
    void select_network(bool lan);
    // The name comes from the player's hero (docs/save_game.md) by default, and can be edited unless locked.
    void set_name_locked(bool locked) { name_locked_ = locked; }
    // With a locked name the chip can still offer another saved hero (title lobby, outside a room).
    void set_hero_change(bool on) { hero_change_ = on; }
    // A dialog or the on-screen keyboard is up: the host leaves every key to the screen.
    bool modal() const { return dialog_ != Dialog::None || osk_open_; }
    bool osk_open() const { return osk_open_; }

private:
    enum class Move { None, Up, Down, Left, Right, Next, Prev };
    enum class OskTarget { None, DialogEdit, BrowserSearch };

    void refresh();
    void dispatch(MultiplayerScreenActionType type, std::string value = {});
    void close();
    void search();
    void quick_play();
    void host();
    void request_leave();
    bool in_room() const { return !state_.current_room_id.empty(); }
    bool can_launch() const;
    std::vector<MultiplayerRoom> visible_rooms() const;
    std::string current_room_name() const;
    void load_prefs();
    void save_prefs() const;
    void remember_address(const std::string &address);

    // On-screen controller keyboard (also accepts physical keyboard & mouse input).
    void open_osk(OskTarget target, const std::string &title, const std::string &initial, std::size_t max_len);
    void close_osk(bool accept);
    void osk_append(const std::string &utf8);
    void osk_backspace();
    void osk_move(int dx, int dy);
    void osk_press(int index);
    bool process_osk_event(const SDL_Event &event);
    void draw_osk(float scale);

    // Focus: every control registers itself with a row while drawing; the pad and the arrow keys
    // move between rows and along a row. Hovering with the mouse moves the focus too.
    int nav(int row);
    bool focused(int id) const { return nav_live_ && id == focus_; }
    bool activated(int id) const { return nav_live_ && id == activate_; }
    void track_hover(int id);
    void apply_move();

    void draw_browser(float scale);
    void draw_lobby(float scale);
    void draw_dialog(float scale);

    SnapshotCallback snapshot_;
    ActionCallback action_;
    MultiplayerScreenSnapshot state_;

    // Per-frame focus layout (row of each control, in draw order) and its previous frame.
    std::vector<int> rows_, last_rows_;
    int focus_ = 0, activate_ = -1;
    Move move_ = Move::None;
    bool scroll_to_focus_ = false;
    bool want_text_focus_ = false; // focus the dialog's text field next frame
    bool release_text_ = false;    // leave active text input cleanly
    int dialog_focus_ = 0;         // focus to restore when the dialog closes
    int default_focus_ = -1;       // focus to take once this frame's layout is known
    bool nav_live_ = true;         // false while the screen draws underneath a dialog
    bool show_focus_ = true;       // the focus ring shows (pad / keyboard in use)
    bool dialog_fresh_ = false;    // the dialog draws for the first time
    bool lobby_focused_ = false;   // the lobby view has put the focus on its main button
    bool browser_focused_ = false; // the browser has put the focus on Quick Play
    bool was_in_room_ = false;     // tracks browser <-> lobby transitions
    bool activate_from_pad_ = false; // true when activate_ came from a gamepad press
    bool axis_up_ = false, axis_down_ = false, axis_left_ = false, axis_right_ = false;

    // On-screen keyboard state.
    bool osk_open_ = false;
    OskTarget osk_target_ = OskTarget::None;
    std::string osk_title_;
    std::string osk_text_;
    std::size_t osk_max_ = 63;
    int osk_key_ = 0;
    bool osk_upper_ = true;
    struct OskRect { float x0, y0, x1, y1; };
    std::vector<OskRect> osk_rects_;

    Dialog dialog_ = Dialog::None;
    bool lan_ = false; // network the browser shows (and Host / Quick Play use)
    bool hide_full_ = false;
    bool initial_search_ = false;
    bool initialized_ = false;
    bool done_ = false;
    std::string filter_;
    std::string edit_text_;      // the dialog's text field
    bool host_lan_ = false;      // the host dialog's network
    std::string hosted_name_;    // lobby name we asked for (until the browser lists it)
    std::vector<std::string> recent_addresses_;
    std::string saved_name_;
    bool name_locked_ = false;
    bool hero_change_ = false;
    std::uint64_t last_search_ms_ = 0;
    std::uint64_t list_updated_ms_ = 0;
    std::size_t last_room_count_ = 0;
};

} // namespace gdl

#endif
