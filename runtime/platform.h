#ifndef GDL_PLATFORM_H
#define GDL_PLATFORM_H
#include "movie_playback.h"
#include "settings.h"
#include "front_end.h"
#include "ui/host_screen.h"
#include "input_state.h"
#include <memory>
#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <vector>
namespace gdl {
struct VideoFrame;
struct PlatformPresentationDiagnostics { uint64_t presentations=0,texture_uploads=0; };
struct ControllerInfo {std::string id,name;uint32_t instance_id=0;int assigned_player=-1;};
// Host playback statistics, written by the simulation/audio thread. Queue sizes
// are measured just before each block is queued, in milliseconds of source audio.
struct PlatformAudioDiagnostics {
    bool device_opened=false;
    unsigned source_rate=0;           // rate the game's PCM is labelled with (after rational rounding)
    int device_rate=0,device_channels=0; // format the opened playback device runs at
    uint64_t blocks=0,frames=0;       // queued to the device stream
    uint64_t dropped_blocks=0;        // discarded because no playback device could be opened
    uint64_t empty_queue_blocks=0;    // queue was empty when a block arrived (after the first): a gap was played
    uint64_t resyncs=0;               // backlog above 500 ms was discarded so sound does not lag the picture
    // The stream keeps a fraction of a millisecond of resampler history, so
    // "ran dry" is a queue below 2 ms, not exactly zero.
    uint64_t dry_blocks=0;            // blocks that arrived at a dry queue (a gap was audible)
    uint64_t dry_episodes=0;          // separate times the queue ran dry (start of a run of dry blocks)
    double silence_ms=0;              // cushion silence inserted in total
    double cushion_ms=0;              // current adaptive cushion size
    uint64_t trimmed_blocks=0;        // blocks played 0.6% or 2% fast to bring latency back to about 100 ms
    double min_queue_ms=0,max_queue_ms=0,last_queue_ms=0;
};
struct PlatformInputDiagnostics {
    std::array<PadState,4> raw_input{},guest_input{};
    bool focused=false,settings_open=false,gameplay_release_pending=false;
    bool navigation_release_pending=false,binding_capture_active=false;
};
class Platform {
public:
    using SaveSettings = std::function<void(const PcSettings&)>;
    explicit Platform(const PcSettings &settings, SaveSettings save={}, bool settings_only=false, bool wait_for_frame=false);
    ~Platform();
    Platform(const Platform&)=delete;
    bool pump();
    // Hidden READY preparation only. The game has yet to produce a capture.
    void wait_for_scene_renderer();
    const std::array<PadState,4> &pads() const;
    // Cabinet switches held now (bit n = OperatorSwitch n: settings.operator_keys[n]
    // on the keyboard while the window has focus, settings.operator_pad[n] on any
    // opened controller). Updated by pump(); zero while the settings menu is open.
    unsigned operator_switches() const;
    void present_rgba(const void *pixels,int width,int height,int pitch);
    // Immutable scanouts upload once; repeated presentations still redraw UI.
    void present_frame(const std::shared_ptr<const VideoFrame>& frame);
    void present_idle();
    PlatformPresentationDiagnostics presentation_diagnostics() const;
    std::chrono::steady_clock::duration presentation_delay() const;
    bool presentation_due() const {return presentation_delay()==std::chrono::steady_clock::duration::zero();}
    void open_settings();
    bool settings_open() const;
    const PcSettings &settings() const;
    std::vector<ControllerInfo> controllers() const;
    uint64_t controller_revision() const; // UI thread, changes on hotplug or slot reassignment
    // Read-only snapshot on the UI thread, after pump(); never changes routing.
    PlatformInputDiagnostics input_diagnostics() const;
    // UI-thread operation; audio gain is published to the simulation owner.
    void apply_settings(const PcSettings &settings);
    // Diagnostic: the menu's "Apply & save" with `draft` as the edited settings.
    void menu_apply_and_save_for_test(const PcSettings &draft);
    // First-start quality detection (runtime/quality_detect.h): measures the attract sequence once the scene renderer draws
    // it, then applies and saves the best Enhancements preset (and upscaler) for this PC, with a plaque. Options extras.
    void start_quality_autodetect();
    // Thread-safe exchange with the simulation owner; no SDL calls.
    uint32_t requested_render_options() const;
    void set_simulation_cycles(uint64_t relative_cycles);
    // Audio reserve (seamless screen changes): how far the pacing runs the game ahead of real time outside play, in
    // milliseconds. The host audio queue holds that much more sound, and its rate control aims there too.
    void set_audio_reserve_ms(double ms);
    // The host audio queue in milliseconds, smoothed; negative while no sound has been queued for a quarter second.
    double audio_queue_ms() const;
    // samples: interleaved float frames of `channels` (2 = L,R; 6/8 = SDL 5.1/7.1 order).
    void submit_audio(const float *samples,size_t frames,unsigned source_rate,float frequency_ratio=1.0f,unsigned channels=2);
    void submit_dcs_audio(const int16_t *samples,size_t frames,uint32_t hz_numerator,uint32_t hz_denominator,
                          const int16_t *music=nullptr,const int16_t *voice=nullptr); // stems of the same block (docs/audio/STEMS.md)
    // Called only by the simulation/audio owner while guest execution is stopped.
    void set_audio_paused(bool paused);
    // Title theme (runtime/title_theme.h): interleaved stereo PCM at `rate`, looped on its own stream while the title
    // screen is up, at half its normal volume; fades in and out with the title. UI thread.
    // normal: the factor that brings the PCM to the game's own level for it.
    void set_title_music(std::vector<int16_t> pcm,unsigned rate,float normal);
    // The rest of the title playlist: load(i) returns track i (same rate), called off the UI thread; track 0 is the
    // one given to set_title_music. Tracks play in turn and cycle. UI thread.
    void set_title_playlist(std::function<std::vector<int16_t>(size_t)> load,size_t tracks);
    void title(const std::string &text);
    // Bring the game window to the front and give it keyboard focus. Gameplay
    // input (keyboard and controllers) is ignored while the window is not
    // focused, and a player holding only a controller cannot tell why; a game
    // the player just started must therefore take focus itself.
    void request_focus();
    // Removes the window from the screen while the process finishes (saving).
    void hide();
    void leave();   // the player closed the game: no window and no sound from now on, while it saves and shuts down
    bool waiting_for_first_frame() const;
    // Diagnostic only: accept controller input although the window is not
    // focused, so an automated check neither needs nor takes the foreground.
    // Keyboard input still requires focus (the OS delivers none without it).
    void set_input_without_focus(bool enabled);
    // Valid once the simulation thread has stopped.
    PlatformAudioDiagnostics audio_diagnostics() const;
    // Modal error box; also usable before any window exists. Never throws.
    static void show_error(const std::string &title,const std::string &text) noexcept;
    // Diagnostic only: an SDL virtual gamepad inside this process, so the real
    // event path can be driven without hardware. Returns the SDL joystick id.
    uint32_t attach_virtual_gamepad();
    void set_virtual_button(uint32_t id,int sdl_gamepad_button,bool down);
    void set_virtual_axis(uint32_t id,int sdl_gamepad_axis,int16_t value);
    // ---- Front end (docs/pc_front_end.md): title screen and pause menu.
    // Game facts the host reads from guest RAM for input routing and the menus
    // (bits: GameStatus). Any thread; the platform only reads it.
    enum GameStatus:uint32_t { StatusStartRoute=0x0Fu,StatusInPlay=0xF0u,StatusAttractReady=0x100u,StatusGameRunning=0x200u,
                               StatusFreePlay=0x400u,StatusCreditsShift=16,StatusValid=0x80000000u };
    void set_game_status(uint32_t status);
    // Player slot on the character select (LB / RB; runtime/profile_play.h move_player). Simulation thread: bits
    // 4p..4p+3 the state of player p's record, bits 16..19 who is in the game, bits 20..23 who is told to wait,
    // SelectScreenUp while the game's select screen takes the choice.
    enum SelectPlayers:uint32_t { SelectScreenUp=0x01000000u };
    void set_select_players(uint32_t packed);
    // UI thread: whose settings (player 0..3 of the options) the player in `slot` plays with. A player who changed
    // slot keeps their own controls; otherwise the slot's.
    unsigned config_player(unsigned slot) const;
    // Play style (docs/console_play.md), simulation thread: the gold price of one health purchase
    // (-1: health costs a credit, the arcade rule) and each player's gold, for the pause menu.
    void set_health_offer(int price,const std::array<int,4> &gold);
    // Simulation thread: each player's health, who is alive in a level and whose plate a pick-up card covers
    // (bit n = player n+1), for the Buy health hint.
    void set_hint_players(const std::array<int,4> &health,unsigned in_level,unsigned cards=0);
    // Simulation thread: the game refused a health purchase for want of gold (the hint shows what is missing).
    void note_health_refusal(int player,int price,int gold);
    uint32_t game_status() const;
    void show_title();                 // UI thread
    void hide_front_end();             // UI thread
    FrontEndScreen front_end_screen() const;
    bool title_menu_shown() const;     // the title menu is up (not faded away for idleness)
    bool front_end_confirming() const;
    std::string front_end_selection() const; // diagnostic: item under the cursor
    void set_front_end_status(const std::string &text);
    // Start Game, Add Health and Exit to Menu for the host (Options, Resume and
    // Exit are handled here). The screen stays up until the host hides it.
    FrontEndAction take_front_end_action();
    int front_end_player() const;
    // ---- Couch join from the title (docs/pc_front_end.md "Couch join"). Each claim also raises
    // FrontEndAction::StartGame; the host presses that slot's own coin and START.
    std::vector<JoinRequest> take_title_joins();
    void set_title_join_progress(int joining); // the player being pressed in now (-1 none)
    void release_title_join(int player);       // that player's join was given up
    // Split-screen co-op on / off (main menu "Continue (Splitscreen)"): the scene renderer stays on (it draws the panes,
    // always the window's full shape) and F10's stock arcade view is unavailable. Not saved.
    void set_split_mode(bool on);
    // set_split_mode(false) from another thread (the simulation thread): the UI thread applies it at its next frame
    void request_split_off();
    void hold_title_start(bool on);            // a hero's start: the title stays black until the game is up (FrontEnd::hold_start)
    bool front_end_start_black() const;        // true once the start-game curtain has reached full black (FrontEnd::start_black)
    std::array<JoinSlot,4> title_join_slots() const;
    // ---- The save (docs/save_game.md). UI thread.
    void set_title_continue(const std::string &name);   // Continue plays this hero; empty: no Continue
    void open_multiplayer_screen();                    // the lobby, as the title's Multiplayer (it needs a hero)
    void play_ui_sound(UiSound sound);
    // Every machine checkpoint of a party carries its seat table (save_profile.h); the sink gets it on the
    // simulation thread before play resumes, on the host too.
    void set_multiplayer_seat_sink(std::function<void(const std::vector<uint8_t>&)> sink);
    // Called from the multiplayer service thread when input or ticks arrive (no locks held).
    void set_multiplayer_wake(std::function<void()> wake);
    // Diagnostic: the running front-end transition (FrontEnd::transition_phase).
    std::string front_end_transition(float *progress=nullptr) const;
    // Multiplayer input is authoritative only while a network session is active.
    // nullopt means the simulation must wait for transport input for this tick.
    bool multiplayer_synchronizing() const;
    void multiplayer_checkpoint_work(const std::function<std::vector<uint8_t>()>& capture,
                                     const std::function<void(const std::vector<uint8_t>&)>& restore);
    bool multiplayer_active() const;
    bool multiplayer_launched() const;
    unsigned multiplayer_local_player() const;
    std::uint16_t multiplayer_local_players() const;   // every seat this PC plays online (its own + local guests)
    bool multiplayer_hosting() const;
    // Online, local controller c plays seat_of_controller(c): 0 this PC's own seat, 1..3 its local guests' seats
    // (-1: no seat yet). Offline the controller is the seat.
    int seat_of_controller(int controller) const;
    int controller_of_seat(unsigned seat) const;   // -1 if this PC has no controller for the seat
    // AI team-mates (runtime/companions.h) play offline only: the seats they hold in this PC's own game, always 0 in a
    // party. note_companions_leaving: any thread, a party is starting and they leave first (a pop-up says so).
    void set_ai_seats(std::uint8_t seats);
    void note_companions_leaving();
    // UI thread: one bit per responding companion's game seat.
    void companion_cues(unsigned rally_mask,unsigned victory_mask,bool directed);
    unsigned local_human_seats() const;
    bool take_multiplayer_launch();
    // active_players (optional): the tick's authoritative seat mask (bit p = player p seated).
    // local_pads: every local controller's pad (0: this PC's own seat, 1..3: its local guests, docs/multiplayer.md).
    std::optional<std::array<PadState,4>> multiplayer_inputs(
        std::uint64_t tick,const std::array<PadState,4>& local_pads,std::uint16_t *active_players=nullptr);
    // Online guest: microseconds to move the game clock earlier (negative: later) so it stays
    // just behind the host's ticks; consumed by the call.
    std::int64_t multiplayer_take_clock_nudge_us();
    // Diagnostic: save the next presented picture (window pixels) as PPM.
    void request_capture(const std::string &path);
    // ---- Host screens (runtime/ui): the first-run import and the players screen. Shown above
    // everything (the settings menu stays open underneath); UI thread.
    void show_screen(std::shared_ptr<HostScreen> screen);
    // HD movies (runtime/movie_playback.h): the movie frame the game shows, read from guest RAM by the simulation
    // thread (read_movie_shown) once per host poll. Any thread.
    void set_movie_shown(const MovieShown &shown);
    // Diagnostic: the HD movie frame drawn last ("name frame"), "" when none.
    std::string movie_showing() const;
    // Opens a host screen by the settings menu's action name ("players", "reimport") or does a
    // host action ("operator_menu", "rumble_test:N"). Throws for an unknown action.
    void open_host_screen(const std::string &action);
    // Diagnostic: the players screen's slots as four characters, x joined / - free ("" when not shown).
    std::string players_screen_slots() const;
    // Where the first-run import keeps the game files (Data page: Re-import).
    void set_data_folder(const std::string &folder);
    // Diagnostic: a virtual controller that reports a real pad's type: xbox, playstation or nintendo.
    uint32_t attach_virtual_gamepad(const std::string &style);
    // Diagnostic hot-plug: unplug a virtual pad attached above (the system sees a controller removal).
    void detach_virtual_gamepad(uint32_t id);
    bool screen_active() const;
    // The SDL window (SDL_Window*), for file dialogs.
    void *native_window() const;
    // Presses the cabinet's operator test switch for `ms` milliseconds once the menus are closed
    // (the Gameplay page's "Open the operator menu"). Seen through operator_switches().
    void pulse_operator_test(unsigned ms);
    // Vibration event groups, each switched by its own setting (rumble_hits, rumble_combat, rumble_pickups, rumble_progress).
    enum RumbleKind : uint32_t { RumbleHit=1u, RumbleCombat=2u, RumblePickup=4u, RumbleProgress=8u };
    // Rumble on a player's controller (low and high frequency motor 0..1, duration ms), any thread; no-op
    // without a controller, with rumble off for that player or for that event group, or a pad without motors.
    // Requests arriving before the next pump() merge (the stronger motor values and the longer time win).
    void rumble(int player,float low,float high,unsigned ms,RumbleKind kind=RumbleHit);
    // A player's turbo charged to tier 1..3 (rage 30, 60, full): the rising chime and a rumble tick (a double thump at
    // full), any thread, played by pump(); no-op with turbo ready cues off for that player (rumble also needs rumble on).
    void turbo_cue(int player,int tier);
private:
    void audio_feeder_main();
    void push_audio_record(const uint32_t *header,size_t header_words,const uint32_t *payload,size_t payload_words);
    void feed_audio(const float *samples,size_t frames,unsigned source_rate,float frequency_ratio,unsigned channels);
    struct Impl;std::unique_ptr<Impl> impl;
};
}
#endif
