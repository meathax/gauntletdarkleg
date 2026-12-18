#ifndef GDL_FRONT_END_H
#define GDL_FRONT_END_H
// The port's own front end (docs/pc_front_end.md): a title screen (Start Game,
// Options, Exit) over the running attract sequence, and a pause menu (Resume,
// Options, Exit to Menu) over the stopped game. Drawn with the settings menu's
// look (runtime/menu_theme: the game's logo, FONT32 lettering and parchment).
// It never touches the game: the host turns the chosen action into inputs a
// cabinet could produce, a host pause, or a board reset.
//
// Couch join (title_join.h): on the title every controller's A / Start and every
// keyboard player's Start key claims a player slot; the host turns each claim into
// that player's own coin and START. A row of four slots shows who is joining.
// Transitions: the screens and their dimming fade and slide in and out (about 0.2 s),
// and Start Game and Exit to Menu pass through black until the arcade's own picture
// is there. Nothing waits on an animation: input is handled at once.

#include "title_join.h"
#include "ui_sounds.h"
#include <SDL3/SDL_events.h>
#include <array>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gdl {

enum class FrontEndScreen { None, Title, Pause };
enum class FrontEndAction { None, StartGame, Multiplayer, Options, Exit, Resume, BuyHealth, ExitToMenu, Achievements,
                            HallOfHeroes,
                            Continue, NewGame, LoadGame,      // the save (docs/save_game.md)
                            QuickJoin,                        // title: the best open public game (docs/multiplayer.md)
                            ChangeHero,                       // lobby: pick another saved hero for the party
                            ContinueSplit,                    // title: Continue in split screen (experimental, runtime/splitscreen.h)
                            SplitPicker, SplitBack, NewSplit, LoadSplit,
                            CoopOptions,                      // pause, split screen only: the Local Co-op options
                            Companions,
                            DropOut };                        // pause of a local guest in a party: give up their seat

// What the platform knows about the controllers for couch join (refreshed every pump).
// The title's online note (docs/multiplayer.md): shown only when the service answered.
struct OnlinePresence { bool shown=false; unsigned players=0,joinable_games=0; };
// Its wording; empty when hidden.
std::string online_presence_text(const OnlinePresence &presence);
struct JoinPadInfo { uint32_t id=0; std::string key,name,short_name; int style=0; /* 0 Xbox, 1 PlayStation, 2 Nintendo, 3 other */ };
struct JoinContext {
    bool enabled=false;                 // off: Start Game is player 1 only (online sessions, tests)
    JoinDevices devices;
    std::vector<JoinPadInfo> pads;
    std::array<int,4> start_keys{};     // SDL_Scancode of each player's Start key (0: none)
};

class FrontEnd {
public:
    void show_title();
    // Pause menu; `player` (0..3) is who paused, `in_play` whether that player
    // is in the game (Add health is offered then).
    void show_pause(int player,bool in_play);
    void hide();
    // A named hero's start (docs/save_game.md): the title goes to black and takes no input until hide()
    // (the game's character select is up) or hold_start(false) (the start was given up: the title comes back).
    void hold_start(bool on);
    // True once the start-game fade to black has reached full black (or when no start hold is active).
    bool start_black() const;
    FrontEndScreen screen() const {return screen_;}
    bool active() const {return screen_!=FrontEndScreen::None;}
    bool confirming() const {return confirm_;}
    int player() const {return player_;}
    int party_=0;
    int guest_controller_=0;
    void set_player(int player){player_=player<0?0:player>3?3:player;}
    void set_game_ready(bool ready);
    void set_status(std::string text){status_=std::move(text);}
    // Pause menu: the health item's detail ("P1 - 250 gold (you have 900)"); empty: the arcade's "Add Health".
    void set_health_detail(std::string text){health_detail_=std::move(text);}
    void set_online_presence(OnlinePresence presence){presence_=presence;}
    // Pause menu in a network party (the game cannot stop for one player): 0 no party, 1 guest, 2 host.
    void set_party(int role){party_=role;}
    // The pause menu was opened by a local guest of an online party (their controller, 0 = not a guest): it offers
    // Drop Out (their seat only) instead of Leave Party (docs/multiplayer.md).
    void set_guest_controller(int controller){guest_controller_=controller;}
    int guest_controller() const {return guest_controller_;}
    // Pause menu in split-screen local co-op: offers "Local Co-op" (its own options screen).
    void set_split(bool on){split_=on;}
    // Title only: an "Update available" card in the bottom-right corner. It names the installed version
    // (`current`) and the newer release (`version`); Y on a controller, U on the keyboard or a click opens `url`.
    void set_update_available(bool available,const std::string &version={},const std::string &url={},const std::string &current={}){
        update_available_=available;
        if(!available){update_rect_={};update_hot_=false;return;}
        if(update_version_!=version)update_version_=version;
        if(update_url_!=url)update_url_=url;
        if(update_current_!=current)update_current_=current;
    }
    // SDL events while a screen is shown. True: consumed.
    bool process_event(const SDL_Event &event);
    // Inside an ImGui frame, after menu_theme::ensure_loaded. Also call while
    // transition_active() (a screen fading out, the black curtain lifting).
    void draw(float ui_scale);
    // The action chosen since the last call (None if none).
    FrontEndAction take_action();
    // Diagnostic: the item under the cursor, by label.
    std::string selected_label() const;

    // ---- Couch join.
    void set_join_context(JoinContext context){join_context_=std::move(context);}
    // The hero a player slot last played (empty: none). Shown on the title; lets "New Hero" appear.
    // The save (docs/save_game.md): Continue is offered left of New Game while the save has a last hero.
    void set_continue(std::string name){continue_=std::move(name);}
    void set_companion_count(unsigned count,unsigned capacity=3){companion_count_=count;companion_capacity_=capacity;}
    void focus_play();
    // The controller that chose the last title item (0: keyboard or mouse); it becomes player 1.
    uint32_t chooser_pad() const {return chooser_pad_;}
    // Claims made since the last call (each also raised FrontEndAction::StartGame).
    std::vector<JoinRequest> take_join_requests(){return join_.take_requests();}
    // Host progress: the player being pressed in now (-1 none) and Platform::GameStatus.
    void update_join(int joining,uint32_t status);
    void release_join(int player);
    const std::array<JoinSlot,4> &join_slots() const {return join_.slots();}
    bool starting() const {return starting_;}

    // ---- Transitions.
    bool transition_active() const;
    // Diagnostic: "enter", "start_black", "start_hold", "start_lift", "exit_black",
    // "boot_black", "lift", "leave" or "" with its progress 0..1.
    std::string transition_phase(float *progress=nullptr) const;
    // Options closed over this screen: play the screen's entrance again.
    void replay_enter();
    // Menu sounds (ui_sounds.h); none without a hook.
    void set_sound_hook(std::function<void(UiSound)> hook){sound_=std::move(hook);}
    // GDL_FRONT_END_SLOWMO=N stretches every transition N times (diagnostic captures).
    static double slowmo();
    // Hero cards (runtime/ui/hero_overlay): the title's idle fade (0..1); input they took counts as activity.
    float visibility() const {return screen_==FrontEndScreen::None?0.0f:visible_;}
    // Where the title's player slots are (screen pixels), for the hero cards to keep clear of:
    // beside the 4:3 picture (sides: P1/P2 left, P3/P4 right, from top to bottom) or a row along the top.
    struct SlotArea { bool on=false,sides=false; float top=0,bottom=0; };
    SlotArea slot_area(float ui_scale) const;
    void wake(){touch();}
    // Diagnostic (tests/pc_menu_capture.cpp): the title as it is once the launch picture is up (no black, awake).
    void skip_launch_gate();
    // True once the game is attract-ready and the launch boot black curtain has started lifting on the title screen.
    bool launch_revealed() const;
    // True once the main menu text menu is actually appearing on the title screen (past boot/restart black hold).
    bool title_menu_revealed() const;
    // The title has faded away for idleness (runtime/platform.cpp decides which inputs bring it back).
    bool asleep() const {return idle_hidden();}
private:
    // Off (0) by default: the menus stay up. GDL_FRONT_END_IDLE=SECONDS brings the idle fade back.
    static double idle_seconds();
    bool idle_hidden() const;
    void touch();
    struct Item {FrontEndAction action;std::string label,detail;bool enabled=true;};
    // Quick Join is lit only while the online census answered and lists a game with a free seat.
    bool quick_join_ready() const {return presence_.shown&&presence_.joinable_games>0;}
    // Its sparkle when it lights up: at most once per kSparkleCooldown seconds.
    bool quick_join_was_ready_=false;double sparkle_at_=-1e9;
    std::vector<Item> items() const;
    void move(int direction);
    void choose(FrontEndAction action,uint32_t pad=0,bool from_pad=false);
    void back();
    void play(UiSound sound) const {if(sound_)sound_(sound);}
    // Couch join: a press of a join button. True when it was a join (handled).
    bool join_pad(uint32_t id);
    bool join_keyboard(int player);
    void begin_start();
    const JoinPadInfo *pad_info(uint32_t id) const;
    int start_item() const;
    // Drawing pieces.
    void draw_screen(FrontEndScreen which,float ui_scale,float alpha,float slide,bool interactive);
    struct Ramp {
        float from=0,to=0;double t0=0,length=0;
        float value(double now) const;
        bool done(double now) const {return now>=t0+length;}
        void start(float a,float b,double now,double seconds){from=a;to=b;t0=now;length=seconds;}
        void set(float v){from=to=v;t0=0;length=0;}
    };
    FrontEndScreen screen_=FrontEndScreen::None;
    FrontEndAction pending_=FrontEndAction::None;
    int cursor_=0,player_=0,confirm_cursor_=1;
    bool in_play_=false,confirm_=false,ready_=false,gamepad_last_=false;
    int pad_style_=0;
    double moved_at_=0;
    float highlight_=0; // animated cursor position (item index)
    float visible_=1;   // title fade: 1 shown, 0 hidden by idleness
    bool boot_asleep_=true; // the first title of a launch starts hidden until a wake input
    double last_input_=0,last_draw_=0; // seconds on the steady clock
    std::string status_,health_detail_;
    OnlinePresence presence_;
    float presence_alpha_=0; // eases in when the counts arrive, out when they go stale
    std::string presence_note_;bool presence_live_=false;
    bool update_available_=false;float update_alpha_=0;std::string update_version_; // the newer release's tag, shown in the note
    std::string update_url_,update_current_;      // that release's web page; the version this build is
    std::array<float,4> update_rect_{};           // the card's hit box (all zero while it cannot be used)
    bool update_hot_=false,update_open_ok_=false; // mouse over the card; the browser took the page
    double update_opened_at_=-1e9;                // when the page was last opened (feedback, and one page per press)
    float update_lift_=0,presence_top_=0;         // room the card takes from the bottom; top of the online pill
    void open_update_page();
    bool split_=false, split_picker_=false;
    // Hit rectangles of the last frame (mouse), screen pixels: x0,y0,x1,y1.
    std::vector<std::array<float,4>> rects_;
    std::vector<std::array<float,4>> confirm_rects_;
    std::unordered_map<uint32_t,std::array<bool,2>> stick_held_;
    // Couch join.
    TitleJoin join_;
    JoinContext join_context_;
    std::string continue_;                    // the save's last hero (empty: no Continue)
    unsigned companion_count_=0,companion_capacity_=3;
    uint32_t chooser_pad_=0;
    uint32_t menu_pad_=0;          // the controller that moved the cursor off Start Game
    bool starting_=false;          // a join began: the title goes to black
    uint64_t start_hold_id_=0;     // ... or, with a held picture (presenter_picture.h), dissolves into the character select
    double start_hold_at_=0;
    // Transitions (steady-clock seconds).
    Ramp curtain_;                 // black over the picture: 0 clear, 1 black
    bool hold_black_=false;        // keep black until the arcade is ready (boot, Exit to Menu)
    bool seen_not_ready_=false;    // Exit to Menu: the restart has been seen (stale "ready" ignored)
    double hold_since_=0;
    bool boot_gate_=true,boot_lift_pending_=true; // the launch's first title (see set_game_ready)
    bool boot_loading_=true;       // "Loading..." is owed: the launch has not shown its first picture yet (one shot)
    uint64_t boot_b_=0;double boot_ready_at_=0,boot_installed_at_=0,boot_b_seen_=0;
    bool exiting_=false;           // Exit to Menu: fading to black before the board reset
    double enter_at_=0;            // entrance of the current screen
    FrontEndScreen leaving_=FrontEndScreen::None; // the screen fading out after hide()
    double left_at_=0;
    bool leaving_starting_=false;  // the screen that left was a starting title (slots stay up)
    // Start Game: the black stays after hide() until the game's new screen is the presented picture
    // (gpu/presenter_picture.h), not the frozen attract frame the presenter still shows while the game loads it.
    bool await_picture_=false;
    double await_since_=0;
    uint64_t await_takes_=0;
    uint32_t start_picture_state_=0;
    bool picture_ready(double now) const;
    void lift_when_ready(double now);
    std::function<void(UiSound)> sound_;
};

}
#endif
