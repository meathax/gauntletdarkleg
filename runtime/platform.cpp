#if defined(__SSE__)||defined(_M_X64)
#include <xmmintrin.h>
#endif
#include "import/texture_cache.h"
#include "import/movie_pack.h"
#include "movie_playback.h"
#include "ui/hero_overlay.h"
#include "ui/bestiary_screen.h"
#include "select3d/select3d_overlay.h"   // select3d hook
#include "ui/import_screen.h"
#include "ui/multiplayer_screen.h"
#include "ui/party_toasts.h"
#include "ui/companion_cue.h"
#include "save_health.h"
#include "colour_assist.h"
#include "quality_detect.h"
#include "ui/quality_toast.h"
#include "ui/players_screen.h"
#include "save_profile.h"
#include "profile_play.h"
#include "ui/achievements_screen.h"
#include "ui/hall_of_heroes_screen.h"
#include "ui/health_hint.h"
#include "ui/split_hud.h"
#include "ui/perf_overlay.h"
#include "scene_render/camera_rig_signal.h"
#include "first_person.h"
#include "ui/first_person_reticle.h"
#include "ui/achievement_toasts.h"
#include "ui_sounds.h"
#include "audio_master_bus.h"
#include "audio_recovery.h"
#include "combat_audio.h"
#include "attract_director.h"
#include "platform.h"
#include "audio_output.h"
#include "audio_enhance.h"
#include "pc_menu.h"
#include "ui/companion_party.h"
#include "ui/layout.h"
#include "ui/loading_text.h"
#include <unordered_map>
#include "gamepad_bindings.h"
#include "rally_input.h"
#include "input_adapter.h"
#include "video_output.h"
#include "presentation_clock.h"
#include "perf_hub.h"
#include "presentation_effects.h"
#include "multiplayer_service.h"
#include "update_check.h"
#include "lan_multiplayer.h"
#include "gpu/presenter.h"
#include "gpu/presenter_picture.h"
#include "ui/screen_transition.h"
#include "hero_roster.h"
#ifdef _WIN32
#include "game_icon.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef _MSC_VER
#define GDL_OPTIONAL_STAGE
#else
#define GDL_OPTIONAL_STAGE __attribute__((weak))
#endif
// Presenter stages (runtime/gpu/stage_glue.cpp: upscaler and CRT chain) and the scene source's runtime
// settings (runtime/gpu/scene_source.cpp). Weak: the platform links without either.
namespace gdl::gpu {
void install_presenter_stages() GDL_OPTIONAL_STAGE;
void remove_presenter_stages() GDL_OPTIONAL_STAGE;
void apply_presentation_settings(const std::vector<std::pair<std::string,std::string>> &variables) GDL_OPTIONAL_STAGE;
void scene_source_apply(const std::vector<std::pair<std::string,std::string>> &variables) GDL_OPTIONAL_STAGE;
int scene_source_ray_tracing(std::string *reason) GDL_OPTIONAL_STAGE;
int presentation_technique_status(const std::string &name,std::string *reason) GDL_OPTIONAL_STAGE;   // stage_glue.cpp: what this card can run
bool scene_source_frame_stats(double *gpu_ms,uint64_t *vram_used,uint64_t *vram_budget) GDL_OPTIONAL_STAGE;
bool scene_source_rebuilding() GDL_OPTIONAL_STAGE;
void scene_source_set_title_camera(bool shown) GDL_OPTIONAL_STAGE;   // [title camera]
}
#endif
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include "hud_overlay.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "ui.h"
#include "sound_engine.h"
#include <stdexcept>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <ctime>
#include <optional>
#include <tuple>
#include <utility>
#include <algorithm>
#include <limits>
#include <cmath>
#include <iostream>
#include <atomic>
#include <mutex>
#include <thread>
#include <cstring>
#include "audio_ring.h"
#include "audio_enhance_record.h"
#include <filesystem>
#include <functional>
#include <future>
#include <vector>
#include <sstream>
#include <set>

namespace {
void check(bool result,const char *what) {
    if(!result)throw std::runtime_error(std::string(what)+": "+SDL_GetError());
}
std::string identity_hash(const char *text) {
    // Stable identifier only, not a cryptographic or security hash.
    uint64_t value=14695981039346656037ull;
    for(const auto *p=reinterpret_cast<const unsigned char*>(text);*p;++p){value^=*p;value*=1099511628211ull;}
    std::ostringstream out;out<<std::hex<<value;return out.str();
}
bool held_binding(SDL_Gamepad *pad,const std::string &binding) {
    if(!pad||binding.empty())return false;
    if(binding=="left_trigger")return SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFT_TRIGGER)>16000;
    if(binding=="right_trigger")return SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)>16000;
    const int button=gdl::gamepad_binding_button(binding);
    return button>=0&&SDL_GetGamepadButton(pad,static_cast<SDL_GamepadButton>(button));
}
// Asleep title (idle fade): 1 = this input brings it back, -1 = an input that is ignored, 0 = not an input.
int title_wake_input(const SDL_Event &event) {
    switch(event.type){
    case SDL_EVENT_KEY_DOWN:{
        if(event.key.repeat)return -1;
        switch(event.key.scancode){
        case SDL_SCANCODE_UP:case SDL_SCANCODE_DOWN:case SDL_SCANCODE_LEFT:case SDL_SCANCODE_RIGHT:
        case SDL_SCANCODE_RETURN:case SDL_SCANCODE_KP_ENTER:case SDL_SCANCODE_ESCAPE:return 1;
        default:return -1;
        }
    }
    case SDL_EVENT_TEXT_INPUT:case SDL_EVENT_TEXT_EDITING:return -1;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:case SDL_EVENT_JOYSTICK_BUTTON_DOWN:case SDL_EVENT_MOUSE_BUTTON_DOWN:return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:return std::abs(int(event.gaxis.value))>=8000?1:0;   // stick direction or trigger
    case SDL_EVENT_JOYSTICK_HAT_MOTION:return event.jhat.value!=SDL_HAT_CENTERED?1:0;
    case SDL_EVENT_MOUSE_MOTION:case SDL_EVENT_MOUSE_WHEEL:case SDL_EVENT_FINGER_DOWN:case SDL_EVENT_FINGER_MOTION:return -1;
    default:return 0;
    }
}
}
namespace gdl {
// Whether an upscaler, frame generator or Reflex can run on THIS PC: the vendor files must be in runtime_dlls
// (pc_menu_technique_status) and the graphics card must be able to run it (stage_glue.cpp asks the device, the card's
// vendor and Streamline). The options menu greys what can not, and the presets and the quality detection never pick it.
static MenuTechniqueStatus hardware_technique_status(const std::string &name){
    MenuTechniqueStatus status=pc_menu_technique_status(name,pc_menu_host_info());
#ifdef _WIN32
    if(status.available&&name!="ray_tracing"&&gpu::presentation_technique_status){
        std::string why;
        if(gpu::presentation_technique_status(name,&why)==0)return {false,why};
    }
#endif
    return status;
}
struct Platform::Impl {
    bool wait_for_frame=false;
    void reveal_frame(){
        if(wait_for_frame){check(SDL_ShowWindow(window),"show first game frame");wait_for_frame=false;}
    }
    struct Device { SDL_Gamepad *pad=nullptr; SDL_JoystickID id=0; std::string key,name,identity; bool session_only=false; };
    PcSettings settings;
    SDL_Window *window=nullptr;
    SDL_Renderer *renderer=nullptr;
    SDL_Texture *texture=nullptr;
    ImGuiContext *imgui=nullptr;
    ImTextureData *aim_texture=nullptr;
    bool imgui_sdl=false,imgui_renderer=false;
    std::unique_ptr<PcMenu> menu;
    PcMenuCallbacks menu_callbacks;
    std::vector<Device> devices;
    // Stick clicks per controller: when each went down, and whether the two
    // together opened or closed the PC menu (L3 + R3). Such a press never
    // reaches the game; a stick-click binding counts after 150 ms alone.
    struct StickClicks { uint64_t since[2]={0,0}; bool chord=false; };
    std::unordered_map<SDL_JoystickID,StickClicks> stick_clicks;
    static constexpr uint64_t stick_click_delay_ms=150;
    bool gameplay_binding(const Device *d,const std::string &binding) {
        if(!d||!held_binding(d->pad,binding))return false;
        if(binding!="left_stick"&&binding!="right_stick")return true;
        const auto found=stick_clicks.find(d->id);
        if(found==stick_clicks.end())return true;
        const auto &clicks=found->second;
        const uint64_t since=clicks.since[binding=="right_stick"?1:0];
        return !clicks.chord&&since&&SDL_GetTicks()-since>=stick_click_delay_ms;
    }
    void track_stick_click(const SDL_Event &event) {
        if(event.type!=SDL_EVENT_GAMEPAD_BUTTON_DOWN&&event.type!=SDL_EVENT_GAMEPAD_BUTTON_UP)return;
        if(event.gbutton.button!=SDL_GAMEPAD_BUTTON_LEFT_STICK&&event.gbutton.button!=SDL_GAMEPAD_BUTTON_RIGHT_STICK)return;
        auto &clicks=stick_clicks[event.gbutton.which];
        const int side=event.gbutton.button==SDL_GAMEPAD_BUTTON_RIGHT_STICK?1:0;
        if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            clicks.since[side]=std::max<uint64_t>(1,SDL_GetTicks());
            if(is_menu_chord(event))clicks.chord=true;
        } else {
            clicks.since[side]=0;
            if(!clicks.since[0]&&!clicks.since[1])clicks.chord=false;
        }
    }
    std::array<SDL_JoystickID,4> assigned{};
    std::array<std::string,4> unplugged{};
    std::array<PadState,4> input{},raw_input{};
    struct ActionBinding {
        SDL_Scancode key=SDL_SCANCODE_UNKNOWN;
        SDL_GamepadButton button=SDL_GAMEPAD_BUTTON_INVALID;
    };
    std::array<std::array<ActionBinding,10>,4> keys{};
    bool focused=true,release_latch=false,nav_release_latch=false,quit=false,display_state_dirty=false;
    struct NavRelease {SDL_JoystickID device;int button=-1,axis=-1,direction=1;};
    std::vector<NavRelease> nav_releases;
    std::vector<SDL_Scancode> keyboard_releases;
    bool backend_gamepads_blocked=false;
    bool input_without_focus=false; // diagnostic: controller input ignores window focus
    // Until Windows first activates or deactivates the window, controllers stay live. The window is created hidden and
    // shown after the black boot; Windows' foreground lock often refuses to activate it then, so it showed in front
    // with no focus and every controller was ignored until the player Alt-Tabbed (no focus event had ever arrived).
    bool focus_known=false;
    void focus_event(bool gained){
        focused=gained;if(!gained)release_latch=true;
        if(!focus_known){focus_known=true;SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,input_without_focus?"1":"0");}
    }
    // The OS pointer is hidden over the game picture, where nothing uses it, and
    // shown wherever it can be used: the front end, the settings menu, host
    // screens, and while another window has focus (so this one can be clicked
    // back). ImGui would re-show the cursor on every frame it draws (the
    // performance overlay etc.), so while it stays hidden ImGui is told to leave
    // the cursor alone; with the pointer in use ImGui manages it as usual.
    bool cursor_hidden=false;
    // F8: what every pass and thread costs, as bars (ui/perf_overlay.h, docs/perf_overlay.md). Not saved.
    perf_overlay::Overlay diagnostics;
    perf_overlay::Session diagnostic_session() const {
        perf_overlay::Session s;
        s.game_speed=game_speed;
        s.scene_renderer=presenter&&!stock_view&&(settings.scene_source||split_mode.load());
        s.upscaler=stock_view?std::string("off"):settings.aa_mode;s.vsync=settings.vsync;
        s.frame_cap=settings.render_cap;s.frame_generation=frame_generation_in_use(settings);
#ifdef _WIN32
        if(gpu::scene_source_frame_stats){double ms=0;gpu::scene_source_frame_stats(&ms,&s.vram_used,&s.vram_budget);}
#endif
        return s;
    }
    // [stock view] F10 swaps the session between the player's settings and the stock arcade picture, and back.
    // Stock: the arcade's own Voodoo renderer (scene renderer off) shown on its native 512x384 grid (the post stage
    // point-samples it when the renderer started above 1x, GDL_NATIVE_GRID), 4:3, game at the arcade 30 frames, no
    // interpolation / frame generation / anti-aliasing / upscaler / CRT / HDR / picture adjustments / HD packs or
    // effects. Window size and mode, vsync, audio and controls stay as they are. Nothing is saved: the settings
    // file and the menu keep the player's settings, and opening the menu returns to them first.
    bool stock_view=false;
    ScreenTransition journey_transition;
    PcSettings stock_mine;
    static inline bool native_grid_view=false;   // read by apply_presentation_stages
    // Split-screen co-op (runtime/splitscreen.h, Platform::set_split_mode): the panes are drawn by the scene renderer, so
    // it stays on whatever the settings say (not saved) and F10's stock view is unavailable.
    static inline std::atomic<bool> split_off_request{false};   // Platform::request_split_off, applied in draw_ui
    static inline std::atomic<bool> split_mode{[]{const char *e=std::getenv("GDL_SPLITSCREEN");return e&&*e&&*e!='0';}()};
    static PcSettings stock_visuals(const PcSettings &mine) {
        PcSettings s=mine;
        apply_arcade_original(s);
        // F10 only previews the picture. The saved arcade preset also changes audio.
        s.audio_kill_sound=mine.audio_kill_sound;
        s.fast_loading=false;
        return s;
    }
    void toggle_stock_view() {
        const bool on=!stock_view;
        // A quality detection in flight would finish by saving the stock picture as the player's settings (it builds
        // its result on `settings`): stop it, as opening the options does (nothing saved; it runs again next start).
        if(on&&autodetect_requested)stop_autodetect("the stock arcade view was switched on");
        const PcSettings target=on?stock_visuals(settings):stock_mine;
        if(on)stock_mine=settings;
        native_grid_view=on;
        try{apply(target);}
        catch(const std::exception &error){native_grid_view=stock_view;std::cerr<<"Stock arcade view: "<<error.what()<<std::endl;return;}
        stock_view=on;
        std::cerr<<"Stock arcade view "<<(on?"on":"off")<<std::endl;
    }
    void update_cursor() {
        const bool hide=focused&&!((menu&&menu->is_open())||screen||front.active()||front.transition_active());
        if(hide==cursor_hidden)return;
        cursor_hidden=hide;
        auto &io=ImGui::GetIO();
        if(hide)io.ConfigFlags|=ImGuiConfigFlags_NoMouseCursorChange;
        else io.ConfigFlags&=~ImGuiConfigFlags_NoMouseCursorChange;
        if(hide)SDL_HideCursor();else SDL_ShowCursor();
    }
    // Sound waits for the picture: nothing plays while the window is hidden or the boot curtain is still black.
    bool boot_revealed=false;
    // Front end (docs/pc_front_end.md): title screen and pause menu, drawn
    // under the settings menu when that is opened from them.
    FrontEnd front;
    bool settings_only=false;
    std::atomic<uint32_t> game_status{0};
    std::atomic<int> health_price{-1};std::array<std::atomic<int>,4> player_gold{};
    std::array<std::atomic<int>,4> player_health{};std::atomic<unsigned> level_players{0},card_players{0};   // the Buy health hint (ui/health_hint.h)
    std::atomic<uint32_t> refusal_serial{0};std::atomic<int> refusal_player{-1},refusal_price{0},refusal_gold{0};uint32_t refusal_seen=0;
    // A (South) held since it gave the arcade START: its normal action stays
    // off until it is released, so a join press never becomes a Fight press.
    std::array<bool,4> south_latch{};
    std::array<bool,4> view_held{}, view_reserved{}, fp_mapped{};
    unsigned view_mask=0;
    // ---- Player slot on the character select (docs/pc_front_end.md "Player slot"; profile_play.h move_player).
    // LB / RB of a choosing player's controller moves that player to the next free slot (P1..P4: the colour, the
    // HUD corner). The game's record moves at the select screen's next frame; the controller then follows it, and
    // the player's own controls and options go with them (cfg_route) until nobody is in the game.
    std::atomic<uint32_t> select_players{0};
    std::array<uint8_t,4> cfg_route{{0,1,2,3}};     // slot -> the player of the options whose controls it uses
    uint64_t controller_revision=1;
    std::array<std::array<bool,2>,4> shoulder_held{};
    std::array<bool,4> buy_held{};   // Buy health binding (action 9) held last poll: a buy is its rising edge
    RallyBindings rally_bindings;
    std::array<RallyInput,4> rally{};
    struct SlotMove { int from=-1,to=-1; uint64_t since=0; } slot_move;
    uint32_t slot_move_seen=0;
    bool automatic_slot(unsigned p) const {
        const auto &v=settings.gamepad_devices[p];
        return v=="auto"||(v.find(":session:")!=std::string::npos&&v.find(":session:"+session+":")==std::string::npos);
    }
    // LB / RB do the slot change unless this player bound that shoulder to a game action.
    bool shoulder_free(unsigned p,int side) const {
        const char *token=side?"right_shoulder":"left_shoulder";
        for(const auto &binding:settings.gamepad_bindings[cfg_route[p]])if(binding==token)return false;
        return true;
    }
    bool slot_moves_allowed() const {
        if(settings_only||!(select_players.load(std::memory_order_relaxed)&Platform::SelectScreenUp))return false;
        return !(multiplayer&&(multiplayer->active()||multiplayer->launched()||multiplayer->synchronizing()));
    }
    // The slot player p would move to with LB (dir -1) or RB (dir +1): the next free one that way, or -1.
    int slot_move_target(int p,int dir) {
        const uint32_t packed=select_players.load(std::memory_order_relaxed);
        if(!slot_moves_allowed()||((packed>>(4*p))&15u)!=4u||!automatic_slot(unsigned(p)))return -1;
        if(ai_seats.load(std::memory_order_relaxed)&(1u<<p))return -1;
        if(auto *d=device(assigned[size_t(p)]);!d||!d->pad)return -1;
        for(int k=1;k<4;++k) {
            const int t=(p+dir*k+8)&3;
            if(((packed>>(4*t))&15u)==0u&&!((packed>>(16+t))&1u)&&!((packed>>(20+t))&1u)&&
               !(ai_seats.load(std::memory_order_relaxed)&(1u<<t))&&automatic_slot(unsigned(t)))return t;
        }
        return -1;
    }
    // The prompt each choosing player gets (ui/hero_overlay.h): -1 none, else the glyph style of their controller.
    std::array<int,4> slot_prompts() {
        std::array<int,4> out{{-1,-1,-1,-1}};
        if(!slot_moves_allowed()||slot_move.from>=0)return out;
        for(int p=0;p<4;++p) {
            if(!shoulder_free(unsigned(p),0)||!shoulder_free(unsigned(p),1))continue;
            if(slot_move_target(p,-1)<0&&slot_move_target(p,1)<0)continue;
            const auto style=hint_device(p);
            out[size_t(p)]=style==health_hint::Device::PlayStation?1:style==health_hint::Device::Nintendo?2:0;
        }
        return out;
    }
    // read_inputs, every frame: finished moves, new presses, and the two slots of a move in flight stay silent.
    void service_slot_move() {
        const uint64_t now=SDL_GetTicks();
        if(const auto r=profile_play::move_result();r.serial!=slot_move_seen) {
            slot_move_seen=r.serial;
            if(r.ok) {
                const size_t a=size_t(r.from),b=size_t(r.to);
                std::swap(assigned[a],assigned[b]);std::swap(cfg_route[a],cfg_route[b]);
                ++controller_revision;
                std::swap(south_latch[a],south_latch[b]);std::swap(shoulder_held[a],shoulder_held[b]);
                std::swap(buy_held[a],buy_held[b]);
                std::swap(view_held[a],view_held[b]);std::swap(view_reserved[a],view_reserved[b]);
                {
                    const bool va=(view_mask>>a)&1u,vb=(view_mask>>b)&1u;
                    view_mask=(view_mask&~((1u<<a)|(1u<<b)))|(unsigned(vb)<<a)|(unsigned(va)<<b);
                }
                std::swap(fp_mapped[a],fp_mapped[b]);
                std::swap(rally[a],rally[b]);
                ui_sounds.play(UiSound(int(UiSound::Join1)+r.to),settings.volume);
                const Device *d=device(assigned[b]);
                std::cout<<"Player slot: "<<(d?d->name:std::string("the controller"))<<" now plays player "<<r.to+1<<" (was player "<<r.from+1<<")"<<std::endl;
            }
            slot_move=SlotMove{};
        }
        const uint32_t packed=select_players.load(std::memory_order_relaxed);
        // Nobody in the game any more: every slot is back on its own options.
        if(!(packed&0x00FFFFFFu)&&slot_move.from<0)cfg_route={{0,1,2,3}};
        if(slot_move.from>=0&&now-slot_move.since>600) {   // the game did not take it (the screen moved on)
            profile_play::cancel_move();slot_move=SlotMove{};
        }
        const bool live=slot_moves_allowed()&&(focused||input_without_focus)&&!release_latch&&!(menu&&menu->is_open())&&!front.active()&&!screen;
        for(int p=0;p<4;++p) {
            auto *d=device(assigned[size_t(p)]);SDL_Gamepad *pad=d?d->pad:nullptr;
            for(int side=0;side<2;++side) {
                const bool down=pad&&SDL_GetGamepadButton(pad,side?SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
                const bool edge=down&&!shoulder_held[size_t(p)][size_t(side)];
                shoulder_held[size_t(p)][size_t(side)]=down;
                if(!edge||!live||slot_move.from>=0||!shoulder_free(unsigned(p),side))continue;
                const int to=slot_move_target(p,side?1:-1);
                if(to>=0&&profile_play::request_move(p,to))slot_move={p,to,now};
            }
        }
    }
    FrontEndAction front_action=FrontEndAction::None;
    // ---- Couch join and front-end transitions (docs/pc_front_end.md "Couch join"; agent frontend_join).
    UiSounds ui_sounds;                       // quiet menu sounds on their own device stream
    std::vector<JoinRequest> title_joins;     // claims from the title, taken by main.cpp
    int title_joining=-1;                     // the player main.cpp is pressing in now
    std::chrono::steady_clock::time_point menu_opened_at{};
    bool sound_hooked=false;
    void refresh_join_context() {
        if(front.active()){
            const CompanionParty party{companion_humans()};
            front.set_companion_count(party.count(settings),party.capacity());
        }
        if(!sound_hooked){sound_hooked=true;front.set_sound_hook([this](UiSound sound){ui_sounds.play(sound,settings.volume);});}
        // Only the gallery installs its own title join slots. Clear those each pump.
        // In normal play players 2-4 join in game, so no title roster is needed.
        front.set_join_context({});
    }
    // A title claim: an automatic controller moves to the slot it claimed for this session
    // (the players screen's "next free slot"; explicit selections never move).
    void take_title_claims() {
        for(const auto &request:front.take_join_requests()) {
            if(!request.keyboard&&swap_assignment(assigned,request.slot,request.device)) {}
            const Device *d=request.keyboard?nullptr:device(request.device);
            std::cout<<"Couch join: player "<<request.slot+1<<" claimed by "<<(request.keyboard?std::string("the keyboard"):d?d->name:std::string("a controller"))<<std::endl;
            title_joins.push_back(request);
        }
    }
    // The settings menu fades in over a short moment (vertex alpha of its first frames).
    // `bg_keep`: background draw-list vertices belonging to a live 3D underlay (e.g. Character Select) kept unfaded.
    void fade_menu_draw_data(int bg_keep=0) {
        const double t=std::chrono::duration<double>(std::chrono::steady_clock::now()-menu_opened_at).count()/(0.18*FrontEnd::slowmo());
        if(t>=1.0)return;
        const float k=float(std::clamp(t,0.0,1.0));
        const float e=1.0f-(1.0f-k)*(1.0f-k)*(1.0f-k);
        ImDrawData *data=ImGui::GetDrawData();
        if(!data)return;
        ImDrawList *bg=bg_keep>0?ImGui::GetBackgroundDrawList():nullptr;
        for(ImDrawList *list:data->CmdLists) {
            const int start=(list==bg)?std::min(bg_keep,list->VtxBuffer.Size):0;
            for(int i=start;i<list->VtxBuffer.Size;++i) {
                auto &v=list->VtxBuffer[i];
                v.col=(v.col&~IM_COL32_A_MASK)|(ImU32(float(v.col>>IM_COL32_A_SHIFT)*e+0.5f)<<IM_COL32_A_SHIFT);
            }
        }
    }
    // ---- end couch join
    std::string capture_path;
    // Host screens (runtime/ui): first-run import, players screen. Drawn above everything.
    std::shared_ptr<HostScreen> screen;
    // HD movies (runtime/movie_playback.h): drawn over the movie blit while a movie plays.
    std::unique_ptr<MovieOverlay> movies=std::make_unique<MovieOverlay>();
    std::unique_ptr<net::MultiplayerService> multiplayer;
    UpdateChecker update_checker; // title "Update available" note (setting update_check)
    // The simulation thread asks about the session (active, inputs, checkpoints) while the UI
    // thread may create the service: it reads this published pointer, never the unique_ptr.
    // The service is created once and lives until the platform is destroyed.
    std::atomic<net::MultiplayerService*> multiplayer_shared{nullptr};
    net::MultiplayerService *shared_multiplayer() const {return multiplayer_shared.load(std::memory_order_acquire);}
    bool multiplayer_was_launched=false;
    // In-game party pop-ups (runtime/ui/party_toasts.h): joins, drop-ins, departures, host changes.
    std::vector<party_toasts::Toast> multiplayer_toasts;
    CompanionCue companion_cue;
    std::atomic<bool> companions_leaving_note{false};   // simulation thread: a party is starting from a game with AI companions
    std::atomic<std::uint8_t> ai_seats{0};   // seats this PC's AI team-mates play (Platform::set_ai_seats)
    // Options opened over the lobby (F1 / L3+R3): the lobby waits here and comes back when the menu closes.
    std::shared_ptr<HostScreen> parked_lobby;
    // Local guests (docs/multiplayer.md): this PC's controller 2..4 pressing Start in a party asks the host for a seat.
    // The game then splits this PC's picture between its players (split_signal.h g_view_mask) with the split HUD.
    // Repeated presses while the answer is on its way send nothing new (at most one request a second).
    std::array<uint64_t,4> guest_request_ms{};
    void join_as_guest(int controller) {
        if(controller<=0||controller>3||!multiplayer)return;
        const auto now=SDL_GetTicks();
        if(guest_request_ms[size_t(controller)]&&now-guest_request_ms[size_t(controller)]<1000)return;
        guest_request_ms[size_t(controller)]=std::max<uint64_t>(1,now);
        if(!multiplayer->request_guest_seat(unsigned(controller)))return;
        party_toasts::Toast toast;toast.kind=party_toasts::Kind::Info;
        toast.text="Controller "+std::to_string(controller+1)+" is joining the party - press Start again in the game to play";
        party_toasts::push(multiplayer_toasts,std::move(toast),now);
    }

    bool save_warning=false;
    Uint64 next_save_warning=0;
    void update_multiplayer_toasts() {
        const auto now=SDL_GetTicks();
        party_toasts::expire(multiplayer_toasts,now);
        const bool failed=save_health::failed.load()!=0;
        if(failed!=save_warning||(failed&&now>=next_save_warning)){
            party_toasts::Toast t;
            t.kind=failed?party_toasts::Kind::SaveFailed:party_toasts::Kind::SaveRestored;
            auto end=std::remove_if(multiplayer_toasts.begin(),multiplayer_toasts.end(),[](const auto& item){
                return item.kind==party_toasts::Kind::SaveFailed||item.kind==party_toasts::Kind::SaveRestored;
            });
            multiplayer_toasts.erase(end,multiplayer_toasts.end());
            t.text=failed?"Save failed - check disk space and folder permissions":"Saving restored";
            party_toasts::push(multiplayer_toasts,std::move(t),now);
            save_warning=failed;next_save_warning=now+15000;
        }
        if(companions_leaving_note.exchange(false)) {
            party_toasts::Toast t;t.kind=party_toasts::Kind::Info;
            t.text="AI companions leave the game - they play offline only";
            party_toasts::push(multiplayer_toasts,std::move(t),now);
        }
        if(!multiplayer)return;
        using N=net::MultiplayerNotification::Kind;
        for(auto& note:multiplayer->take_notifications()) {
            party_toasts::Toast toast;
            switch(note.kind) {
            case N::Joined:toast.kind=party_toasts::Kind::Joined;break;
            case N::DroppedIn:toast.kind=party_toasts::Kind::DroppedIn;break;
            case N::Left:toast.kind=party_toasts::Kind::Left;break;
            case N::LostConnection:toast.kind=party_toasts::Kind::LostConnection;break;
            case N::Host:toast.kind=party_toasts::Kind::Host;break;
            case N::Warning:toast.kind=party_toasts::Kind::Warning;break;
            case N::Recovered:toast.kind=party_toasts::Kind::Recovered;break;
            default:toast.kind=party_toasts::Kind::Info;break;
            }
            toast.text=std::move(note.text);toast.name=std::move(note.name);toast.player=note.player;
            std::cout<<"Multiplayer: "<<toast.text<<std::endl;
            party_toasts::push(multiplayer_toasts,std::move(toast),now);
        }
    }

    // Achievement pop-ups (runtime/ui/achievement_toasts.h): unlocks from the tracker queue and show one at a time.
    std::deque<achievement_toasts::Toast> achievement_queue;
    void update_achievement_toasts() {
        for(const auto *d:achievements::tracker().take_new_unlocks()){
            achievement_toasts::push(achievement_queue,d);
            ui_sounds.play(UiSound::Join1,settings.volume);
        }
    }
    // Buy health hint (ui/health_hint.h): per player, what buys for them (their controller's face style, or the
    // keyboard keys of players 1 and 2) and whether they are in a level with the gold for it.
    // What the Buy health binding (action 9) of player p's controls is: the bound controller button when p plays on a
    // controller, else the bound key (empty when nothing is bound).
    std::string hint_binding(int p,health_hint::Device device) {
        const size_t c=cfg_route[size_t(p)];
        const bool pad=device==health_hint::Device::Xbox||device==health_hint::Device::PlayStation||device==health_hint::Device::Nintendo;
        return pad?settings.gamepad_bindings[c][9]:settings.keys[c][9];
    }
    health_hint::Device hint_device(int p) {
        if(auto *d=device(assigned[size_t(p)]);d&&d->pad) {
            int style=prompt_style_override();
            if(style<0)switch(SDL_GetGamepadType(d->pad)) {
                case SDL_GAMEPAD_TYPE_PS3:case SDL_GAMEPAD_TYPE_PS4:case SDL_GAMEPAD_TYPE_PS5:style=1;break;
                case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
                case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:style=2;break;
                default:style=0;break;
            }
            return style==1?health_hint::Device::PlayStation:style==2?health_hint::Device::Nintendo:health_hint::Device::Xbox;
        }
        return cfg_route[size_t(p)]==0?health_hint::Device::KeyboardP1:cfg_route[size_t(p)]==1?health_hint::Device::KeyboardP2:health_hint::Device::None;
    }
    bool overlay_side_bands() const {
        return settings.aspect_mode=="original"||(presenter!=nullptr&&settings.scene_source&&settings.widescreen);
    }
    bool select_side_bands() const {
        // Match the layer on screen, including the stretched arcade picture
        // before the first widescreen scene arrives.
        return settings.aspect_mode=="original"||(presenter && gpu::picture::fitted_hud.load(std::memory_order_relaxed));
    }
    void draw_health_hint(const ImGuiViewport *vp,const std::array<ImVec2,4> *anchors=nullptr,unsigned anchor_mask=0) {
        std::array<health_hint::Seat,4> seats{};
        const unsigned level=level_players.load(std::memory_order_relaxed),cards=card_players.load(std::memory_order_relaxed);
        const unsigned ai=ai_seats.load(std::memory_order_relaxed);
        for(int p=0;p<4;++p) {
            auto &s=seats[size_t(p)];
            // Each local human uses their own controls, including guest seats
            // assigned to a different player number by the host.
            const int ctl=controller_of_seat(unsigned(p));
            if(ctl<0||(ai&(1u<<p)))continue;
            s.in_level=((level>>p)&1u)!=0;
            s.health=player_health[size_t(p)].load(std::memory_order_relaxed);
            s.gold=player_gold[size_t(p)].load(std::memory_order_relaxed);
            s.device=hint_device(ctl);
            s.card=((cards>>p)&1u)!=0;
            s.binding=hint_binding(ctl,s.device);
            if(s.binding.empty()&&s.device!=health_hint::Device::None&&s.device!=health_hint::Device::KeyboardP1&&s.device!=health_hint::Device::KeyboardP2) {
                // a controller with no Buy health button: the player's key, if one is bound
                const size_t c=cfg_route[size_t(ctl)];
                if(!settings.keys[c][9].empty()){s.binding=settings.keys[c][9];s.device=c==0?health_hint::Device::KeyboardP1:health_hint::Device::KeyboardP2;}
            }
            if(s.device==health_hint::Device::None&&!s.binding.empty())s.device=health_hint::Device::KeyboardP1;   // players 3/4 on keys
            if(s.binding.empty())s.device=health_hint::Device::None;   // nothing buys for them: no prompt
        }
        if(const uint32_t serial=refusal_serial.load(std::memory_order_acquire);serial!=refusal_seen) {
            refusal_seen=serial;
            const int who=refusal_player.load(std::memory_order_relaxed);
            if(who>=0&&who<4&&seats[size_t(who)].in_level)
                health_hint::refused(who,refusal_price.load(std::memory_order_relaxed),refusal_gold.load(std::memory_order_relaxed),SDL_GetTicks());
        }
        health_hint::draw(ImGui::GetForegroundDrawList(),vp->WorkPos,vp->WorkSize,settings.ui_scale,overlay_side_bands(),
                          health_hint::mode_of(settings.health_hint.c_str()),health_price.load(std::memory_order_relaxed),seats,SDL_GetTicks(),anchors,anchor_mask);
    }
    void draw_multiplayer_toasts() {
        gdl::scene_render::split::g_layout_mode.store(std::max(0,gdl::scene_render::split::layout_mode_of(settings.splitscreen_2p_layout.c_str())),std::memory_order_relaxed);
        gdl::scene_render::split::g_hud_scale.store(gdl::scene_render::split::hud_scale_of(settings.splitscreen_hud_size.c_str()),std::memory_order_relaxed);
        gdl::scene_render::split::g_minimal_hud.store(!stock_view&&settings.scene_source&&settings.minimal_hud,std::memory_order_relaxed);
        gdl::scene_render::camrig::g_smoothing.store(settings.camera_smoothing=="off"?0:settings.camera_smoothing=="smooth"?2:1,std::memory_order_relaxed);   // [player camera]
        gdl::scene_render::camrig::g_stick_enabled.store(settings.camera_stick!="off",std::memory_order_relaxed);
        gdl::scene_render::camrig::g_fov.store(std::clamp(settings.camera_fov/100.0f,0.70f,1.30f),std::memory_order_relaxed);
        // The Buy health pill over each player's HUD plate (ui/health_hint.h).
        if(!(menu&&menu->is_open())&&!front.active()&&!screen) {
            // split screen: each player's HUD strip in their pane (ui/split_hud.h); the arcade's plates are not drawn then.
            // The Minimal HUD (standard game) keeps the Buy health hint, over each strip's HEALTH.
            if(split_hud::wanted()) {
                const auto *vp=ImGui::GetMainViewport();
                std::array<ImVec2,4> anchors{};
                const unsigned anchored=split_hud::draw(ImGui::GetForegroundDrawList(),vp->WorkPos,vp->WorkSize,SDL_GetTicks(),&anchors);
                if(anchored)draw_health_hint(vp,&anchors,anchored);
            }
            else draw_health_hint(ImGui::GetMainViewport());
        }
        {
            const auto* vp=ImGui::GetMainViewport();
            achievement_toasts::draw(ImGui::GetForegroundDrawList(),vp->WorkPos,vp->WorkSize,settings.ui_scale,achievement_queue,SDL_GetTicks());
        }
        const auto* viewport=ImGui::GetMainViewport();
        party_toasts::draw(ImGui::GetForegroundDrawList(),viewport->WorkPos,viewport->WorkSize,
                           settings.ui_scale,multiplayer_toasts,SDL_GetTicks());
    }
#include "platform_quality_detect.inc"
    std::string data_folder; // first-run import store (game_data.h), for "Re-import" on the Data page
    // Playback device (setting audio_device): the UI thread names it, the audio thread reopens.
    std::mutex audio_device_mutex;std::string desired_audio_device;
    std::atomic<unsigned> audio_device_generation{0};unsigned opened_audio_generation=0;
    void host_action(const std::string &action) {
        if(action=="players") {
            // The join screen applies and saves the player's settings (menu->set_player_devices): leave the stock
            // arcade view first, as opening the options does, or stock_view stays set over the player's settings.
            if(stock_view)toggle_stock_view();
            auto pads=[this]{
                std::vector<PlayersScreenPad> result;
                for(const auto &d:devices) {
                    PlayersScreenPad p;p.instance_id=d.id;p.key=d.key;p.name=d.name;
                    switch(SDL_GetGamepadType(d.pad)) {
                    case SDL_GAMEPAD_TYPE_XBOX360:case SDL_GAMEPAD_TYPE_XBOXONE:p.type="Xbox controller";break;
                    case SDL_GAMEPAD_TYPE_PS3:case SDL_GAMEPAD_TYPE_PS4:case SDL_GAMEPAD_TYPE_PS5:p.type="PlayStation controller";break;
                    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
                    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:p.type="Nintendo controller";break;
                    default:p.type="Controller";break;
                    }
                    result.push_back(std::move(p));
                }
                return result;
            };
            std::array<std::string,4> hints;
            for(unsigned p=0;p<4;++p){std::string h;for(unsigned a=0;a<4;++a)if(!settings.keys[p][a].empty()){if(!h.empty())h+=' ';h+=settings.keys[p][a];}hints[p]=h;}
            screen=std::make_shared<PlayersScreen>(pads,[this](const std::array<std::string,4> &ids){menu->set_player_devices(ids);},hints);
            release_latch=true;std::cout<<"Players screen opened"<<std::endl;
        }else if(action=="reimport") {
            if(data_folder.empty())throw std::runtime_error("This session has no data folder for imported game files.");
            screen=std::make_shared<ImportScreen>(ImportScreen::Mode::Reimport,std::filesystem::u8path(data_folder),window);
            std::cout<<"Import screen opened (re-import)"<<std::endl;
        }else if(action=="operator_menu") {
            if(menu->is_open()&&menu->close())finish_menu_close();
            if(front.active())front.hide();
            operator_pulse_until=SDL_GetTicks()+1500;
            std::cout<<"Operator test switch pressed for 1500 ms (Gameplay page)"<<std::endl;
        }else if(action.rfind("rumble_test:",0)==0) {
            // "rumble_test:PLAYER[:PERCENT]": the Vibration page sends the slider's value, which may not be applied yet;
            // without it the applied strength is used. Both motors run at the strength the game's own rumble would use.
            const int player=std::atoi(action.c_str()+12);
            const auto colon=action.find(':',12);
            float strength=std::clamp(settings.rumble_strength,0.0f,1.0f);
            if(colon!=std::string::npos)strength=std::clamp(float(std::atof(action.c_str()+colon+1))/100.0f,0.0f,1.0f);
            if(auto *d=player>=0&&player<4?device(assigned[size_t(player)]):nullptr) {
                const Uint16 level=Uint16(std::lround(strength*65535.0f));
                if(level)SDL_RumbleGamepad(d->pad,level,level,400);
                else SDL_RumbleGamepad(d->pad,0,0,0);
                std::cout<<"Rumble test: player "<<player+1<<" at "<<std::lround(strength*100.0f)<<"% on "<<d->name<<std::endl;
            }else throw std::runtime_error("No controller is assigned to this player.");
        }else if(action=="stock_view") {
            // F10 from a virtual-pad script ("MS host stock_view 0"), so headless runs can test the stock arcade view.
            if(!settings_only&&!party_view)toggle_stock_view();
        }else if(action=="perf_overlay") {
            if(!settings_only)diagnostics.toggle();   // F8 from a virtual-pad script ("MS host perf_overlay 0")
        }else throw std::runtime_error("unknown action "+action);
    }
    uint64_t operator_pulse_until=0; // SDL ticks: the operator test switch is held until then
    std::array<std::atomic<uint32_t>,4> rumble_requests{}; // low<<24 | high<<16 | ms; 0 none
    std::atomic<uint32_t> rumble_kinds{0xFu};               // Platform::RumbleKind groups switched on (from settings, each pump)
    void play_rumble() {
        const bool online=multiplayer&&multiplayer->active();
        rumble_kinds.store((settings.rumble_hits?uint32_t(Platform::RumbleHit):0u)|(settings.rumble_combat?uint32_t(Platform::RumbleCombat):0u)|
                           (settings.rumble_pickups?uint32_t(Platform::RumblePickup):0u)|(settings.rumble_progress?uint32_t(Platform::RumbleProgress):0u),std::memory_order_relaxed);
        for(unsigned p=0;p<4;++p) {
            const uint32_t r=rumble_requests[p].exchange(0,std::memory_order_acq_rel);
            const int ctl=controller_of_seat(p);
            if(ctl<0)continue;
            // An AI team-mate's hits and pickups are nobody's: the seat's pad (idle, or a friend's before they join) is still.
            if(ai_seats.load(std::memory_order_relaxed)&(1u<<p))continue;
            const unsigned cfg_slot=online?cfg_route[unsigned(ctl)]:cfg_route[p];
            if(!r||!settings.rumble[cfg_slot])continue;
            auto *d=device(assigned[online?unsigned(ctl):p]);
            if(!d||!d->pad)continue;
            const float k=std::clamp(settings.rumble_strength,0.0f,1.0f);
            const Uint16 low=Uint16(float((r>>24)&255u)/255.0f*k*65535.0f),high=Uint16(float((r>>16)&255u)/255.0f*k*65535.0f);
            const bool ok=SDL_RumbleGamepad(d->pad,low,high,r&0xFFFFu);
            // kills and pickups rumble many times a second: log the first of each pad and any failure only
            static std::array<bool,4> logged{};
            if(!ok||!logged[p]){logged[p]=true;std::cout<<"Rumble: player "<<p+1<<" low "<<low<<" high "<<high<<" for "<<(r&0xFFFFu)<<" ms on "<<d->name<<(ok?"":" (the controller has no motors)")<<std::endl;}
        }
    }
    int player_of(SDL_JoystickID id) const {
        for(unsigned p=0;p<4;++p)if(id&&assigned[p]==id)return int(p);
        return -1;
    }
    // Start pauses for a player in the game. A player who is not joins instead (docs/save_game.md): that press goes
    // to the game, where the host asks for the player's name first.
    // Online (docs/multiplayer.md): local controller c plays seat online_seat(c): controller 0 this PC's own seat,
    // 1..3 the local guests' seats the host gave them (-1: none yet). Offline the controller is the seat.
    int online_seat(int controller) const {
        if(!(multiplayer&&multiplayer->active()))return controller;
        return controller<=0?int(multiplayer->local_player()):multiplayer->controller_seat(unsigned(controller));
    }
    // Use the same seat ownership for the title, pause, co-op and options
    // menus, including when a friend has taken over a configured AI hero.
    // Offline play only: a party has no AI companions and its menus do not offer them.
    unsigned companion_humans() const {
        if(front.screen()==FrontEndScreen::Title)return 1u;
        const unsigned ai=ai_seats.load(std::memory_order_relaxed);
        const auto status=game_status.load(std::memory_order_relaxed);
        // START also takes a credit during a continue. That player's seat
        // remains occupied until the arcade actually clears the joined bit.
        const unsigned playing=(status&Platform::StatusValid)&&(status&Platform::StatusGameRunning)
            ?(select_players.load(std::memory_order_relaxed)>>16)&0xFu:0u;
        const unsigned humans=playing&~ai;
        if(front.screen()==FrontEndScreen::Pause)return humans|(1u<<front.player());
        return humans?humans:1u;
    }
    // The local controller that plays a seat online (-1: another PC's); offline the seat itself.
    int controller_of_seat(unsigned seat) const {
        if(seat>=4)return -1;
        if(!(multiplayer&&multiplayer->active()))return int(seat);
        for(int c=0;c<4;++c)if(online_seat(c)==int(seat))return c;
        return -1;
    }
    bool start_pauses(int player) const {
        if(player<0||player>=4)return false;
        const uint32_t status=game_status.load(std::memory_order_relaxed);
        if(!(status&Platform::StatusValid)||!(status&Platform::StatusGameRunning))return true;
        const int p=online_seat(player);   // online: the seat this controller plays
        if(p<0)return false;
        if(ai_seats.load(std::memory_order_relaxed)&(1u<<(p&3)))return false;
        return ((status>>(4+(p&3)))&1u)!=0;
    }
    void open_pause(int player) {
        const int guest_seat=online_seat(player);
        const int seat=(guest_seat<0?online_seat(0):guest_seat)&3;
        // a local guest's own pause: Drop Out gives up their seat only (the PC stays in the party)
        front.set_guest_controller(multiplayer&&multiplayer->active()&&player>0&&guest_seat>=0?player:0);
        const uint32_t status=game_status.load(std::memory_order_relaxed);
        const int price=health_price.load(std::memory_order_relaxed),gold=player_gold[size_t(seat)].load(std::memory_order_relaxed);
        front.set_health_detail(price<0?"":price==0?"P"+std::to_string(seat+1)+" - free":
            "P"+std::to_string(seat+1)+" - "+std::to_string(price)+" gold (you have "+std::to_string(gold)+")");
        front.set_party(multiplayer&&(multiplayer->active()||multiplayer->launched())?(multiplayer->snapshot().hosting?2:1):0);
        front.set_split(split_mode.load(std::memory_order_relaxed));
        front.show_pause(seat,(status&Platform::StatusValid)&&((status>>(4+seat))&1u));
        release_latch=true;
        std::cout<<"Front end: pause menu opened by player "<<seat+1<<std::endl;
    }
    void handle_front_action() {
        const auto action=front.take_action();
        switch(action) {
        case FrontEndAction::None:break;
        case FrontEndAction::Options:std::cout<<"Front end: options"<<std::endl;open_menu();break;
        case FrontEndAction::DropOut:   // a local guest gives up their seat of the party (the host frees it at once)
            if(multiplayer&&front.guest_controller()>0){std::cout<<"Front end: controller "<<front.guest_controller()+1<<" drops out of the party"<<std::endl;multiplayer->drop_guest_seat(unsigned(front.guest_controller()));}
            break;
        case FrontEndAction::CoopOptions:std::cout<<"Front end: local co-op options"<<std::endl;open_menu(true);break;
        case FrontEndAction::Companions:   // offline play only: a party never opens the companion page
            if(!(multiplayer&&(multiplayer->active()||multiplayer->launched()||multiplayer->synchronizing())))open_menu(false,companion_humans());
            break;
        case FrontEndAction::Multiplayer:
            // From the title the controller that chose it plays this PC's seat (only pad slot 0 is sent to a party).
            if(front.screen()!=FrontEndScreen::Pause&&!(multiplayer&&multiplayer->active()))if(const uint32_t pad=front.chooser_pad())swap_assignment(assigned,0,pad);
            quick_join_pending=false;open_multiplayer();break;
        case FrontEndAction::QuickJoin:
            // The controller that chose it plays player 1, as for Continue.
            if(const uint32_t pad=front.chooser_pad())swap_assignment(assigned,0,pad);
            quick_join_pending=true;open_multiplayer();break;
        case FrontEndAction::Achievements:open_achievements();break;
        case FrontEndAction::HallOfHeroes:open_hall_of_heroes();break;
        case FrontEndAction::ExitToMenu:
            if(multiplayer)multiplayer->leave();
            front_action=action;break;
        case FrontEndAction::Resume:front.hide();release_latch=true;std::cout<<"Front end: resume"<<std::endl;break;
        case FrontEndAction::Exit:std::cout<<"Front end: exit"<<std::endl;quit=true;break;
        case FrontEndAction::StartGame:take_title_claims();front_action=action;break;
        case FrontEndAction::Continue:case FrontEndAction::ContinueSplit:case FrontEndAction::NewGame:case FrontEndAction::LoadGame:
        case FrontEndAction::NewSplit:case FrontEndAction::LoadSplit:
            // The controller that chose it plays player 1 (an automatic one moves there for this session).
            if(const uint32_t pad=front.chooser_pad())swap_assignment(assigned,0,pad);
            front_action=action;break;
        default:front_action=action;break;
        }
    }
    void open_achievements() {
        auto a=std::make_shared<AchievementsScreen>();
        a->set_sound_hook([this](UiSound sound){ui_sounds.play(sound,settings.volume);});
        screen=std::move(a);
        release_latch=true;
        std::cout<<"Achievements screen opened"<<std::endl;
    }
    void open_hall_of_heroes() {
        auto h=std::make_shared<HallOfHeroesScreen>();
        h->set_sound_hook([this](UiSound sound){ui_sounds.play(sound,settings.volume);});
        screen=std::move(h);
        release_latch=true;
        std::cout<<"Hall of Heroes screen opened"<<std::endl;
    }
    void ensure_multiplayer() {
        if(multiplayer)return;
        multiplayer=std::make_unique<net::MultiplayerService>(
            pc_menu_host_info().build.empty()?std::string("GDLNative-0.1.0"):pc_menu_host_info().build);
        multiplayer_shared.store(multiplayer.get(),std::memory_order_release);
        if(seat_sink)multiplayer->set_seat_table_sink(seat_sink);
        if(multiplayer_wake)multiplayer->set_network_wake(multiplayer_wake);
        // Transports on the service thread (every ~2 ms), on the same clock as pump().
        multiplayer->start_network_thread([]{return std::uint64_t(SDL_GetTicks());});
        // Online you are your hero (docs/save_game.md), from the first contact with the service on.
        if(const auto hero=profile::last()){multiplayer->set_player_name(hero->name);multiplayer->set_local_hero(profile::encode_hero(*hero));}
    }
    // The class player 1's cursor will stand on at the character select: the passport's own, or the arcade's first one
    // (seen in play: 6) for a new hero. Only decides what is loaded ahead.
    static int start_class() {
        const std::string seat=profile_play::seat_name(0);
        const auto hero=seat.empty()?profile::last():profile::find(seat);
        if(!hero||!profile::valid_block(hero->block))return 6;
        const int cls=hero->block[2]<<8|hero->block[3];
        return cls<16?cls:6;
    }
    bool start_hero_logged=false,start_model_logged=false;
    std::function<void()> multiplayer_wake;
    std::function<void(const std::vector<uint8_t>&)> seat_sink;   // the party's seat table (main.cpp: profile_play::apply_table)
    // The title's online note (docs/multiplayer.md). GDL_ONLINE_PRESENCE=0 turns it off
    // (tests, captures and players who never want the title to go online).
    static bool online_presence_enabled() {
        static const bool enabled=[]{const char *v=std::getenv("GDL_ONLINE_PRESENCE");
            return (!v||std::string(v)!="0")&&!std::getenv("GDL_PREPARE_CASTLE_CACHE");}();   // the hidden boot has no title to show it on
        return enabled;
    }
    void service_online_presence() {
        const bool on_title=online_presence_enabled()&&front.screen()==FrontEndScreen::Title&&!screen&&!menu->is_open();
        if(on_title)ensure_multiplayer();
        if(!multiplayer)return;
        multiplayer->set_presence_watch(on_title);
        const auto presence=multiplayer->presence();
        front.set_online_presence({presence.available,presence.players,presence.joinable_games});
    }
    // Title update note: one silent check per run once the title is up (setting update_check;
    // GDL_ONLINE_PRESENCE=0 keeps tests and captures offline too). Never run our own update
    // check when started by RecompLauncher or Quiver Launcher (RECOMPLAUNCHER=1).
    void service_update_check() {
        const char *managed=std::getenv("RECOMPLAUNCHER");
        const bool wanted=settings.update_check&&online_presence_enabled()&&!(managed&&*managed);
        if(wanted&&front.screen()==FrontEndScreen::Title)update_checker.start();
        front.set_update_available(wanted&&update_checker.available(),update_checker.latest(),update_checker.url(),build_release_version());
    }
    // Title Quick Join: the lobby opens and joins the best open public game at once (also after naming a hero).
    bool quick_join_pending=false;
    void open_multiplayer() {
        // A party knows you by your hero's name (docs/save_game.md); without a hero the host asks for one first.
        const auto hero=profile::last();
        if(!hero){front_action=FrontEndAction::Multiplayer;std::cout<<"Multiplayer: the player names a hero first"<<std::endl;return;}
        const bool quick=quick_join_pending;quick_join_pending=false;
        ensure_multiplayer();
        // The party name is the hero's name (docs/save_game.md); it follows a newly loaded hero, but never changes inside a room.
        if(multiplayer->player_name().empty()||(multiplayer->snapshot().room_id.empty()&&multiplayer->player_name()!=hero->name))multiplayer->set_player_name(hero->name);
        multiplayer->set_local_hero(profile::encode_hero(*hero));
        auto lobby=std::make_shared<MultiplayerScreen>(
            [this,local_address=net::lan_local_address()]{
                const auto state=multiplayer->snapshot();
                MultiplayerScreenSnapshot result;
                result.player_name=state.player_name;result.status=state.status;
                result.current_room_id=state.room_id;
                result.hosting=state.hosting;result.busy=state.busy;result.in_game=state.in_game;
                result.lan_available=state.lan_available;result.eos_available=state.eos_available;
                result.local_address=local_address;
                for(const auto& room:state.rooms)
                    result.rooms.push_back({room.id,room.name,room.members,room.max_members,room.compatible,room.lan,room.in_progress,room.ping_ms});
                for(const auto& member:state.members)
                    result.members.push_back({member.id,member.name,member.player,member.local,member.owner,member.ping_ms});
                return result;
            },
            [this](const MultiplayerScreenAction& action) {
                switch(action.type) {
                case MultiplayerScreenActionType::SetPlayerName:multiplayer->set_player_name(action.value);break;
                case MultiplayerScreenActionType::HostLan:multiplayer->host_lan();break;
                case MultiplayerScreenActionType::SearchLan:multiplayer->search_lan();break;
                case MultiplayerScreenActionType::HostEos:multiplayer->host_eos(action.value);break;
                case MultiplayerScreenActionType::SearchEos:multiplayer->search_eos();break;
                case MultiplayerScreenActionType::Join:multiplayer->join(action.value);break;
                case MultiplayerScreenActionType::JoinEndpoint:multiplayer->join_endpoint(action.value);break;
                case MultiplayerScreenActionType::Leave:
                    if(multiplayer->launched()||multiplayer->synchronizing())front_action=FrontEndAction::ExitToMenu;
                    multiplayer->leave();break;
                case MultiplayerScreenActionType::Launch:multiplayer->launch();break;
                case MultiplayerScreenActionType::ChangeHero:front_action=FrontEndAction::ChangeHero;break;
                case MultiplayerScreenActionType::Close:if(!multiplayer->launched()&&!multiplayer->synchronizing())multiplayer->leave();break;
                }
            });
        lobby->set_name_locked(true);
        lobby->set_hero_change(front.screen()==FrontEndScreen::Title&&multiplayer->snapshot().room_id.empty());
        screen=std::move(lobby);
        release_latch=true;
        // Quick Join: straight into the best open game; if it has gone since the title lit up, the lobby
        // shows why and its list (refreshed now) lets the player pick another.
        if(quick){
            const bool joining=multiplayer->quick_join();
            std::cout<<"Quick Join: "<<(joining?"joining":"no open game")<<" - "<<multiplayer->snapshot().status<<std::endl;
        }
        std::cout<<"Multiplayer lobby opened as "<<hero->name<<std::endl;
    }
    const std::string session=std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    int texture_width=0,texture_height=0;
    PresentationClock presentation_clock;
#if defined(__linux__)
    PresentationClock repeat_clock;
#endif
    std::shared_ptr<const VideoFrame> uploaded_frame;
    PlatformPresentationDiagnostics presentation_stats;
    PresentationEffects effects;
    // Direct3D 12 presenter (runtime/gpu/presenter.h): owns the swap chain on
    // the window and presents from its own thread. Null: SDL renderer path.
    std::unique_ptr<gpu::Presenter> presenter;
    std::string active_joystick_mode;   // fixed for the session
    unsigned operator_held=0;
    std::array<std::string,OperatorSwitchCount> operator_names;
    std::array<SDL_Scancode,OperatorSwitchCount> operator_codes{};
    uint64_t overlay_texture_id=1;
    bool overlay_shown=false;
    unsigned last_reticles=0;
    std::chrono::steady_clock::time_point ui_tick_time{},created=std::chrono::steady_clock::now();
    uint64_t ui_tick_source=~0ull;   // source_sequence of the game picture the last UI tick drew over (presenter_tick)
    struct Capture{std::string path;double seconds;};
    std::vector<Capture> captures;
    double report_at=[]{const char *v=std::getenv("GDL_PRESENT_REPORT_AT");return v?std::strtod(v,nullptr):0.0;}();
    std::atomic<uint32_t> desired_render_options{1};
    std::atomic<uint64_t> simulation_cycles{0};
    std::atomic<float> audio_reserve_ms{0.0f},audio_queue_smooth{-1.0f};std::atomic<int64_t> audio_queue_at{0};
    uint64_t source_sequence=0,metrics_presentations=0,metrics_source=0,metrics_cycles=0;
    double display_fps=0,source_fps=0,game_speed=0;
    std::chrono::steady_clock::time_point metrics_time=std::chrono::steady_clock::now();
    std::atomic<float> desired_gain{1.0f};
    // Attract sound off: the game's own sound (DCS and HD engine) is faded out while the title attract runs (UI thread).
    std::atomic<float> attract_game_gain{0.0f};float attract_game_fade=1.0f;   // gain 0 until the boot picture shows
    float game_gain() const {return desired_gain.load(std::memory_order_relaxed)*gdl::attract_curtain().audio_gain()*attract_game_gain.load(std::memory_order_relaxed);}
    // The stream and these fields have one owner: the simulation/audio thread.
    SDL_AudioStream *audio=nullptr;
    unsigned source_rate=0,source_channels=2;
    // Host-only enhancement chain (audio_enhance.h); used only while an option is on.
    // Enhancement chain: owned by the audio feeder thread; the simulation thread only fills enhance_record
    // (audio_enhance_record.h) and publishes it through audio_ring.
    AudioEnhancer enhancer;std::vector<float> enhanced;std::vector<uint32_t> enhance_record;
    SDL_AudioFormat device_format=SDL_AUDIO_UNKNOWN;
    float applied_gain=-1.0f;
    std::atomic<bool> audio_paused{false};bool audio_unavailable_warned=false;bool audio_overflow_warned=false;
    // Host sound engine (sound_engine.h): its own 48 kHz float stream on the game's device, pulled by SDL.
    SDL_AudioStream *engine_audio=nullptr;
    // Title theme: its own device stream (UI thread opens it; SDL's audio thread pulls the loop).
    std::vector<int16_t> theme;unsigned theme_rate=0;std::atomic<size_t> theme_pos{0};std::atomic<bool> theme_loaded{false};
    SDL_AudioStream *theme_audio=nullptr;bool theme_running=false;float theme_fade=0,theme_applied=-1,theme_normal=1;
    unsigned theme_audio_generation=0;
    std::atomic<float> theme_cap{1};
    // Playlist: the UI thread loads the next track into theme_next and sets theme_next_ready; the audio thread swaps
    // it in at the end of the current track (theme_swapped tells the UI thread to free the old one and load the next).
    struct LoadedThemeTrack { std::vector<int16_t> pcm; float cap=1.0f; };
    std::function<std::vector<int16_t>(size_t)> theme_loader;size_t theme_tracks=0,theme_track=0;
    std::future<LoadedThemeTrack> theme_loading;
    std::vector<int16_t> theme_next;float theme_next_cap=1;
    std::atomic<bool> theme_next_ready{false},theme_swapped{false};
    static float prepare_theme(std::vector<int16_t> &pcm,unsigned rate) {
        // 20 ms ramps at both ends so track changes and loops never click; returns the no-clip gain cap.
        const size_t frames=pcm.size()/2,ramp=std::min<size_t>(frames/4,size_t(rate)/50);
        for(size_t f=0;f<ramp;++f) {
            const float k=float(f)/float(ramp);
            for(int c=0;c<2;++c){pcm[2*f+c]=int16_t(pcm[2*f+c]*k);pcm[2*(frames-1-f)+c]=int16_t(pcm[2*(frames-1-f)+c]*k);}
        }
        int peak=1;for(const int16_t v:pcm)peak=std::max(peak,std::abs(int(v)));
        return 0.95f*32767.0f/float(peak);
    }
    void update_title_playlist() {
        if(theme_tracks<2||!theme_loader)return;
        if(theme_swapped.exchange(false,std::memory_order_acq_rel)){theme_next.clear();theme_next.shrink_to_fit();}
        if(theme_next_ready.load(std::memory_order_acquire))return;
        if(!theme_loading.valid()&&theme_next.empty()) {
            theme_track=(theme_track+1)%theme_tracks;
            const unsigned rate=theme_rate;
            theme_loading=std::async(std::launch::async,[load=theme_loader,i=theme_track,rate]{
                LoadedThemeTrack out;
                try{
                    out.pcm=load(i);
                    if(out.pcm.size()>=4)out.cap=prepare_theme(out.pcm,rate);
                }catch(const std::exception &e){std::cerr<<"Menu music track "<<i<<" unavailable: "<<e.what()<<'\n';out.pcm.clear();}
                return out;
            });
            return;
        }
        if(theme_loading.valid()&&theme_loading.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            auto loaded=theme_loading.get();
            if(loaded.pcm.size()<4)return;   // unreadable: the next call moves on to the track after it
            theme_next_cap=loaded.cap;
            theme_next=std::move(loaded.pcm);
            theme_next_ready.store(true,std::memory_order_release);
        }
    }
    std::chrono::steady_clock::time_point theme_clock{};
    std::vector<int16_t> theme_buffer;
    static void SDLCALL theme_pull(void *opaque,SDL_AudioStream *stream,int additional,int) {
        auto &self=*static_cast<Impl*>(opaque);
        const size_t frames=additional>0?size_t(additional)/4:0,total=self.theme.size()/2;
        if(!frames||!total)return;
        self.theme_buffer.resize(frames*2);
        size_t pos=self.theme_pos.load(std::memory_order_relaxed),total_now=total;
        for(size_t f=0;f<frames;++f) {
            if(pos>=total_now) {
                pos=0;
                // End of the track: the next playlist track if it is loaded, else this one again.
                if(self.theme_next_ready.load(std::memory_order_acquire)) {
                    self.theme.swap(self.theme_next);
                    self.theme_cap.store(self.theme_next_cap,std::memory_order_relaxed);
                    total_now=self.theme.size()/2;
                    self.theme_next_ready.store(false,std::memory_order_release);
                    self.theme_swapped.store(true,std::memory_order_release);
                }
            }
            self.theme_buffer[2*f]=self.theme[2*pos];self.theme_buffer[2*f+1]=self.theme[2*pos+1];++pos;
        }
        self.theme_pos.store(pos,std::memory_order_relaxed);
        SDL_PutAudioStreamData(stream,self.theme_buffer.data(),int(frames*4));
    }
    uint64_t theme_open_retry_ms=0;
    void update_title_music() {
        const auto now=std::chrono::steady_clock::now();
        const float dt=theme_clock==std::chrono::steady_clock::time_point{}?0.0f:std::min(0.1f,std::chrono::duration<float>(now-theme_clock).count());
        theme_clock=now;
        // Attract sound off (default): the arcade attract audio is muted on the title and the theme plays alone,
        // independent of the fly-over curtain, so it runs on through every dip to black.
        const uint32_t status=game_status.load(std::memory_order_relaxed);
        const bool attract_ready=(status&Platform::StatusAttractReady)!=0;
        const bool attract_visible=!wait_for_frame&&attract_ready&&front.launch_revealed()&&gdl::attract_curtain().value()<0.98f;
        if(!boot_revealed) {
            if(front.screen()==FrontEndScreen::Title) {
                if(attract_visible)boot_revealed=true;
            } else if(!settings_only&&!screen&&!wait_for_frame&&(status&Platform::StatusValid)!=0&&gdl::attract_curtain().value()<0.98f) {
                boot_revealed=true;
            }
        }
        const bool on_title_idle=!settings_only&&front.screen()==FrontEndScreen::Title&&!front.starting();
        const bool title_attract=!settings_only&&front.screen()==FrontEndScreen::Title&&settings.attract_sound=="off";
        // Fade game audio in crisply (0.35 s) once the title lifts so Character Select's audio lands cleanly.
        attract_game_fade=title_attract?std::max(0.0f,attract_game_fade-dt/0.3f):std::min(1.0f,attract_game_fade+dt/0.35f);
        attract_game_gain.store(boot_revealed?attract_game_fade*attract_game_fade:0.0f,std::memory_order_relaxed);
        if(!theme_loaded.load(std::memory_order_acquire))return;
        update_title_playlist();
        // Start the title theme as soon as the main menu text menu appears (not before, during hidden boot or
        // Exit-to-Menu black); fade out cleanly (0.35 s) when Start/Continue dips to black so it never bleeds
        // over Character Select.
        const bool title_menu_visible=!wait_for_frame&&front.title_menu_revealed();
        // Start Game: the theme plays on under the transition and cross-fades with the character select's own music
        // (it used to be gone 0.35 s after the press, leaving silence until the arcade's screen came up).
        const bool start_bridge=!settings_only&&front.screen()==FrontEndScreen::Title&&front.starting()&&theme_fade>0.0f;
        const bool want=(on_title_idle||start_bridge)&&(title_menu_visible||start_bridge)&&settings.attract_sound=="off"&&!audio_paused.load(std::memory_order_acquire);
        const float fade_out_s=0.6f;
        theme_fade=want?std::min(1.0f,theme_fade+dt/0.35f):std::max(0.0f,theme_fade-dt/fade_out_s);
        if(theme_fade<=0.0f) {
            // Silent: stop pulling; the next title starts the theme from its beginning.
            if(theme_audio&&theme_running){gdl::MasterBus::get().set_active(theme_audio,false);SDL_ClearAudioStream(theme_audio);theme_running=false;theme_pos.store(0);}
            return;
        }
        if(theme_audio&&theme_audio_generation!=audio_device_generation.load()) {
            gdl::MasterBus::get().remove(theme_audio);SDL_DestroyAudioStream(theme_audio);theme_audio=nullptr;theme_running=false;theme_applied=-1;
        }
        if(!theme_audio) {
            const uint64_t now_ms=SDL_GetTicks();
            if(theme_open_retry_ms&&now_ms<theme_open_retry_ms)return;
            SDL_AudioDeviceID chosen=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
            {
                std::lock_guard lock(audio_device_mutex);
                theme_audio_generation=audio_device_generation.load();
                chosen=find_audio_device_locked(desired_audio_device);
            }
            SDL_AudioSpec spec{};spec.format=SDL_AUDIO_S16;spec.channels=2;spec.freq=int(theme_rate);
            // The title theme is one source of the master bus (audio_master_bus.h): the bus sums every sound and limits the sum.
            auto &bus=gdl::MasterBus::get();
            SDL_AudioDeviceID dev=bus.open(chosen);   // the title can be the only active output during a switch
            if(!dev&&chosen!=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)dev=bus.open(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
            SDL_AudioSpec dst{};
            if(dev&&bus.mix_spec(dst))theme_audio=SDL_CreateAudioStream(&spec,&dst);
            if(!theme_audio){
                if(!theme_open_retry_ms)std::cerr<<"Title theme: no audio stream ("<<SDL_GetError()<<")\n";
                theme_open_retry_ms=now_ms+2000;
                return;
            }
            theme_open_retry_ms=0;
            SDL_SetAudioStreamGetCallback(theme_audio,&Impl::theme_pull,this);
            bus.add(theme_audio,false,false);   // not paused with the game; inactive until the theme starts
            theme_applied=-1;
        }
        // Match the title theme to in-game music (~-25 LUFS at default 80 % Menu music volume, ~-22 LUFS at 100 %),
        // with a smooth perceptual taper and clean headroom below the master limiter.
        const float t=theme_fade*theme_fade*(3.0f-2.0f*theme_fade);
        const float boost_db=std::clamp(host_output_gain_db()+5.0f,13.0f,19.0f);
        const float level=std::min(theme_normal*std::pow(10.0f,boost_db/20.0f),theme_cap.load(std::memory_order_relaxed)*0.85f);
        const float menu=std::pow(std::clamp(settings.menu_music_volume,0.0f,100.0f)/100.0f,1.5f);
        const float gain=level*desired_gain.load(std::memory_order_relaxed)*t*menu;
        if(std::abs(gain-theme_applied)>1e-4f){SDL_SetAudioStreamGain(theme_audio,gain);theme_applied=gain;}
        if(!theme_running){gdl::MasterBus::get().set_active(theme_audio,true);theme_running=true;}
    }
    SDL_AudioDeviceID engine_device=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    float engine_applied_gain=-1.0f;   // SDL audio thread only while the stream is on the bus
    std::vector<float> engine_buffer;
    static void SDLCALL engine_pull(void *opaque,SDL_AudioStream *stream,int additional,int) {
        auto &self=*static_cast<Impl*>(opaque);
        const size_t frames=additional>0?size_t(additional)/(2*sizeof(float)):0;
        if(!frames)return;
        self.engine_buffer.assign(frames*2,0.0f);
        gdl::sound_engine_mix(self.engine_buffer.data(),frames,double(gdl::SoundEngine::kRate));
        // The game's volume is taken here, not with the arcade blocks: during the unseen start-up after Exit to Menu no
        // block arrives, and the level's ambience used to run out over the title at the volume of the last one.
        const float gain=self.game_gain(),from=self.engine_applied_gain<0.0f?gain:self.engine_applied_gain,step=(gain-from)/float(frames);
        for(size_t f=0;f<frames;++f) {
            const float g=from+step*float(f+1);
            self.engine_buffer[2*f]*=g;self.engine_buffer[2*f+1]*=g;
        }
        self.engine_applied_gain=gain;
        SDL_PutAudioStreamData(stream,self.engine_buffer.data(),int(frames*2*sizeof(float)));
    }
    // Audio feeder thread, after each DCS block: open the engine stream once a map is loaded, mirror the game
    // stream's device and pause, and delay new voices by the DCS queue so layers land with the original.
    // The HD sound pack shipped next to the game (hd_sound/sound_design.gdlsnd), else the source tree's pack or map
    // when running a build from build/<name>/. Empty when none exists (HD sound then stays off).
    static std::string sound_design_map() {
        const char *base=SDL_GetBasePath();
        if(!base)return {};
        const std::string b=base;
        for(const char *rel:{"hd_sound/sound_design.gdlsnd","../../hd_sound/sound_design.gdlsnd","../hd_sound/sound_design.gdlsnd",
                             "../../tools/audio/maps/sound_design.map","../tools/audio/maps/sound_design.map"}) {
            const std::string p=b+rel;
            {SDL_PathInfo info{};if(SDL_GetPathInfo(p.c_str(),&info)&&info.type==SDL_PATHTYPE_FILE)return p;}   // SDL takes UTF-8; fopen would read it as the ANSI code page and miss a non-ASCII install folder
        }
        return {};
    }
    void sync_engine_audio(SDL_AudioDeviceID device,double queue_ms) {
        gdl::sound_engine_set_start_delay(queue_ms/1000.0);
        if(!gdl::sound_engine_active()) {
            if(engine_audio){gdl::MasterBus::get().remove(engine_audio);SDL_DestroyAudioStream(engine_audio);engine_audio=nullptr;}
            return;
        }
        if(!engine_audio) {
            SDL_AudioSpec spec{};spec.format=SDL_AUDIO_F32;spec.channels=2;spec.freq=int(gdl::SoundEngine::kRate);
            (void)device;   // the engine plays on the master bus' device with everything else
            auto &bus=gdl::MasterBus::get();
            SDL_AudioSpec dst{};
            if(!bus.mix_spec(dst))return;
            engine_audio=SDL_CreateAudioStream(&spec,&dst);
            if(!engine_audio)return;
            engine_applied_gain=-1.0f;
            SDL_SetAudioStreamGetCallback(engine_audio,&Impl::engine_pull,this);
            bus.add(engine_audio,true);   // paused with the game (the bus skips it while audio_paused)
        }
    }
    PlatformAudioDiagnostics audio_stats;
    // Smooth dynamic rate control & cushion state (audio feeder thread only).
    double cushion_ms=110.0;float audio_trim=1.0f,applied_ratio=-1.0f;
    bool was_dry=false,audio_legacy=false,audio_plain=false,audio_mode_checked=false;
    // Slow-game follow mode (feed_audio): the PCM production rate over windows of at least 0.5 s of steady feeding.
    std::chrono::steady_clock::time_point audio_last_feed{};
    double audio_window_frames=0,audio_window_s=0,audio_production=1.0;
    int audio_slow_windows=0,audio_fast_windows=0;bool audio_follow=false;
    std::vector<float> audio_ramp_buf,audio_silence_buf;
    gdl::AudioRecovery audio_recovery;
    bool audio_watch_stalls=false,audio_stall_faded=false;
    float audio_last_frame[8]={};bool audio_has_last=false;
    // Scratch buffers for DCS stem conversion on the simulation thread.
    std::vector<float> dcs_music_buf,dcs_voice_buf;
    // Cached playback device list (guarded by audio_device_mutex, refreshed on SDL_EVENT_AUDIO_DEVICE_ADDED/REMOVED).
    struct CachedAudioDevice { SDL_AudioDeviceID id=0; std::string name; };
    std::vector<CachedAudioDevice> cached_audio_devices;
    bool audio_devices_dirty=true;
    SDL_AudioDeviceID find_audio_device_locked(const std::string &wanted) {
        if(wanted.empty())return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        if(audio_devices_dirty) {
            cached_audio_devices.clear();
            int count=0;
            if(SDL_AudioDeviceID *ids=SDL_GetAudioPlaybackDevices(&count)) {
                cached_audio_devices.reserve(size_t(count));
                for(int i=0;i<count;++i)if(const char *name=SDL_GetAudioDeviceName(ids[i]))cached_audio_devices.push_back({ids[i],name});
                SDL_free(ids);
            }
            audio_devices_dirty=false;
        }
        for(const auto &d:cached_audio_devices)if(d.name==wanted)return d.id;
        return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }
    // GDL_AUDIO_TRACE=FILE: one line per queued block (wall ms, queue ms before
    // the block, frames, game ms). Diagnostic; opened on first use.
    FILE *audio_trace=nullptr;bool audio_trace_checked=false;
    std::chrono::steady_clock::time_point audio_trace_origin=std::chrono::steady_clock::now();
    std::vector<std::pair<SDL_JoystickID,SDL_Joystick*>> virtual_pads;
    std::chrono::steady_clock::time_point next_audio_open_attempt{};
    // Host audio hand-off: the simulation thread only publishes finished blocks into a lock-free SPSC ring
    // (audio_ring.h); this feeder thread owns every SDL stream call (queue probe, cushion, trim, put), so
    // the simulation never waits on the stream lock the platform audio thread holds while it resamples.
    // audio_feed_mutex serialises the feeder with pause/diagnostics/teardown (rare), not with the simulation hot path.
    std::unique_ptr<gdl::SpscWordRing> audio_ring;std::thread audio_feeder;
    bool audio_ring_full=false;   // simulation thread only
    std::atomic<bool> audio_feeder_stop{false},audio_failed{false};
    std::mutex audio_feed_mutex,audio_error_mutex;std::string audio_error;
    std::atomic<int> dev_rate{0},dev_channels{0},dev_format{int(SDL_AUDIO_UNKNOWN)};
    unsigned seen_format_serial=0;   // audio feeder thread only
    // The device's format for the enhancement chain (surround channels, resampling, dither): at the open, and again when the
    // system default output became another device (MasterBus::format_serial), which SDL follows without a new open.
    void take_device_format() {
        auto &bus=gdl::MasterBus::get();
        seen_format_serial=bus.format_serial();
        SDL_AudioSpec device{},now{};
        if(!bus.native_spec(device))return;
        int period_frames=0;
        if(SDL_GetAudioDeviceFormat(bus.device(),&now,&period_frames))device.format=now.format;
#if defined(__linux__)
        audio_recovery.set_period_ms(period_frames>0&&now.freq>0?1000.0*period_frames/now.freq:15.0);
#endif
        audio_stats.device_rate=device.freq;audio_stats.device_channels=device.channels;device_format=device.format;
        dev_channels.store(device.channels);dev_format.store(int(device.format));dev_rate.store(device.freq);
    }
    void stop_audio_feeder() {
        if(audio_feeder.joinable()){audio_feeder_stop.store(true,std::memory_order_release);audio_feeder.join();}
        gdl::MasterBus::get().close();   // streams are destroyed after this: the audio thread no longer pulls them
    }

    ~Impl() {
        multiplayer_shared.store(nullptr,std::memory_order_release);
        // Closing the game says goodbye: without it the party waits out a timeout (8 s for a guest, 15 s for a host).
        if(multiplayer&&!multiplayer->snapshot().room_id.empty()) {
            multiplayer->leave();
            for(int i=0;i<10;++i){multiplayer->pump(SDL_GetTicks());SDL_Delay(5);}
        }
        multiplayer.reset(); // stop net_thread before SDL_Quit() tears down SDL_GetTicks()
        stop_audio_feeder();
        if(theme_audio){SDL_DestroyAudioStream(theme_audio);theme_audio=nullptr;}
        menu.reset();
        if(presenter&&std::getenv("GDL_PRESENT_LOG"))std::fprintf(stderr,"%s",presenter_report().c_str());
        presenter.reset();   // stops presenting before the window goes away
#ifdef _WIN32
        if(gpu::remove_presenter_stages)gpu::remove_presenter_stages();   // after the presenter thread has stopped
#endif
        if(imgui) {
            ImGui::SetCurrentContext(imgui);
            if(imgui_renderer)ImGui_ImplSDLRenderer3_Shutdown();
            if(aim_texture){ImGui::UnregisterUserTexture(aim_texture);IM_DELETE(aim_texture);}
            if(movies)movies->shutdown_imgui();
            if(imgui_sdl)ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext(imgui);
        }
        for(auto &d:devices)if(d.pad)SDL_CloseGamepad(d.pad);
        for(auto &v:virtual_pads){if(v.second)SDL_CloseJoystick(v.second);SDL_DetachVirtualJoystick(v.first);}
        ui_sounds.close();
        if(engine_audio)SDL_DestroyAudioStream(engine_audio);
        if(audio)SDL_DestroyAudioStream(audio);
        if(audio_trace)std::fclose(audio_trace);
        if(texture)SDL_DestroyTexture(texture);
        if(renderer)SDL_DestroyRenderer(renderer);
        if(window)SDL_DestroyWindow(window);
        SDL_Quit();
    }
    Device *device(SDL_JoystickID id) {
        for(auto &d:devices)if(d.id==id)return &d;
        return nullptr;
    }
    void assign_devices() {
        ++controller_revision; // includes a changed device list even if all four slots stayed put
        const auto previous=assigned;
        assigned.fill(0);
        std::set<SDL_JoystickID> taken;
        // A session-only key (a pad without serial or path) saved by another session can never match
        // again: such a player is treated as Automatic (QA P1, r8c_ui).
        const std::string this_session=":session:"+session+":";
        auto preference_of=[&](unsigned p)->std::string{
            const auto &v=settings.gamepad_devices[p];
            return v.find(":session:")!=std::string::npos&&v.find(this_session)==std::string::npos?std::string("auto"):v;
        };
        // Reserve explicit selections first, including after replug. A missing
        // explicit device leaves its player's slot empty; it never steals a pad.
        for(unsigned p=0;p<4;++p) {
            const auto preference=preference_of(p);
            if(preference=="auto"||preference=="none")continue;
            for(auto &d:devices)if(d.key==preference&&!taken.count(d.id)) {
                assigned[p]=d.id;taken.insert(d.id);break;
            }
        }
        for(unsigned p=0;p<4;++p)if(preference_of(p)=="auto"&&device(previous[p])&&!taken.count(previous[p])) {
            assigned[p]=previous[p];taken.insert(previous[p]);
        }
        fill_auto_pads(devices,unplugged,assigned,taken,preference_of);
        for(unsigned p=0;p<4;++p)if(assigned[p]&&!unplugged[p].empty()){
            if(const auto* pad=device(assigned[p]);pad&&pad->key==unplugged[p]){
                party_toasts::Toast t;t.kind=party_toasts::Kind::PadRestored;
                t.text="Player "+std::to_string(p+1)+" controller reconnected";
                party_toasts::push(multiplayer_toasts,std::move(t),SDL_GetTicks());
            }
            unplugged[p].clear();
        }
    }
    void add(SDL_JoystickID id) {
        if(device(id))return;
        SDL_Gamepad *pad=SDL_OpenGamepad(id);
        if(!pad){std::cerr<<"Cannot open controller: "<<SDL_GetError()<<"\n";return;}
        Device d;d.pad=pad;d.id=id;
        const char *name=SDL_GetGamepadName(pad);d.name=name?name:"Controller";
        char guid[33]{};SDL_GUIDToString(SDL_GetGamepadGUIDForID(id),guid,sizeof(guid));
        const char *serial=SDL_GetGamepadSerial(pad),*path=SDL_GetGamepadPath(pad);
        if(serial&&*serial) {
            d.key=std::string(guid)+":serial:"+identity_hash(serial);
            if(path&&*path)d.key+=":path:"+identity_hash(path);
        }
        else if(path&&*path)d.key=std::string(guid)+":path:"+identity_hash(path);
        else {d.key=std::string(guid)+":session:"+session+":"+std::to_string(id);d.name+=" (session only)";d.session_only=true;}
        d.identity=d.key;
        // Duplicated/absent hardware identities are never treated as two copies
        // of one persisted device. Such devices require explicit session choice.
        bool ambiguous=false;
        for(auto &other:devices)if(other.identity==d.identity) {
            ambiguous=true;
            if(!other.session_only) {
                other.key=other.identity+":session:"+session+":"+std::to_string(other.id);
                other.name+=" (session only)";other.session_only=true;
            }
        }
        if(ambiguous) {
            d.key=d.identity+":session:"+session+":"+std::to_string(id);d.name+=" (session only)";d.session_only=true;
        }
        devices.push_back(std::move(d));assign_devices();
    }
    void remove(SDL_JoystickID id) {
        for(auto it=devices.begin();it!=devices.end();++it)if(it->id==id) {
            for(unsigned p=0;p<4;++p)if(assigned[p]==id){
                if(!it->session_only)unplugged[p]=it->key;
                party_toasts::Toast t;t.kind=party_toasts::Kind::PadLost;
                t.text="Player "+std::to_string(p+1)+" controller disconnected";
                party_toasts::push(multiplayer_toasts,std::move(t),SDL_GetTicks());
            }
            SDL_CloseGamepad(it->pad);devices.erase(it);break;
        }
        assign_devices();
    }
    // At the start only: a key name in the settings file that SDL does not know (a typing mistake; the menu writes names it
    // read from SDL), or a key kept for the menu, is left unbound instead of refusing to start the game.
    static void repair_keys(PcSettings &s) {
        for(unsigned p=0;p<4;++p)for(auto &name:s.keys[p]) {
            if(name.empty())continue;
            const SDL_Scancode key=SDL_GetScancodeFromName(name.c_str());
            // F8 and F10 as well (pc_menu_reserved_key): bound by an older version's file, each press also switched the picture.
            if(key!=SDL_SCANCODE_UNKNOWN&&!pc_menu_reserved_key(SDL_GetScancodeName(key)))continue;
            std::cout<<"Settings: player "<<p+1<<"'s key \""<<name<<"\" "<<(key==SDL_SCANCODE_UNKNOWN?"is not a key name":"is kept for the program")
                     <<"; that action has no key until it is set in the options"<<std::endl;
            name.clear();
        }
    }
    auto compile_keys(const PcSettings &next) {
        decltype(keys) compiled{};
        for(unsigned p=0;p<4;++p)for(unsigned a=0;a<10;++a) {
            const auto &name=next.keys[p][a];
            auto &action=compiled[p][a];
            action.key=name.empty()?SDL_SCANCODE_UNKNOWN:SDL_GetScancodeFromName(name.c_str());
            if(!name.empty()&&action.key==SDL_SCANCODE_UNKNOWN)throw std::runtime_error("Unknown keyboard binding: "+name);
            if(action.key==SDL_SCANCODE_F1||action.key==SDL_SCANCODE_ESCAPE)
                throw std::runtime_error("F1 and Escape are reserved for PC settings.");
            const auto &binding=next.gamepad_bindings[p][a];
            if(binding.empty()||binding=="left_trigger"||binding=="right_trigger")continue;
            action.button=static_cast<SDL_GamepadButton>(gamepad_binding_button(binding));
            if(action.button==SDL_GAMEPAD_BUTTON_INVALID)
                throw std::runtime_error("Unknown controller binding: "+binding);
        }
        return compiled;
    }
#ifdef _WIN32
    // Menu Apply: upscaler, CRT look and HUD style switch at the next frame without a restart
    // (docs/gpu_live.md "Round 4"; DLSS needs a session started with it).
    // Everything one push of the presentation stages hands over: the option list the scene renderer and the presenter
    // stages re-read, and the split-screen / camera values kept in atomics. apply() compares the state it would push with
    // the last one pushed (from any caller), so nothing a stage reads can be missed by a hand-written list of inputs:
    // the F10 stock view (native_grid_view) and the party split (split_mode) are not settings fields and were missed
    // (audits c_ui-3 and c_ui-8, 2026-12-17).
    struct StageState {
        std::vector<std::pair<std::string,std::string>> env;
        int split_layout=0,camera_smoothing=1;
        float split_hud_scale=1.0f,hud_opacity=1.0f,camera_fov=1.0f;
        bool minimal_hud=false,camera_stick=true;
        bool operator==(const StageState &o)const{
            return std::tie(env,split_layout,camera_smoothing,split_hud_scale,hud_opacity,camera_fov,minimal_hud,camera_stick)==
                   std::tie(o.env,o.split_layout,o.camera_smoothing,o.split_hud_scale,o.hud_opacity,o.camera_fov,o.minimal_hud,o.camera_stick);
        }
        bool operator!=(const StageState &o)const{return !(*this==o);}
    };
    std::optional<StageState> last_stages;   // the last state pushed (apply, preview, party split, stock view)
    void apply_presentation_stages(const PcSettings &s){push_presentation_stages(presentation_stage_state(s));}
    void push_presentation_stages(StageState state) {
        gdl::scene_render::split::g_layout_mode.store(state.split_layout,std::memory_order_relaxed);   // split_layout.h
        gdl::scene_render::split::g_hud_scale.store(state.split_hud_scale,std::memory_order_relaxed);
        gdl::scene_render::split::g_minimal_hud.store(state.minimal_hud,std::memory_order_relaxed);
        gdl::scene_render::camrig::g_smoothing.store(state.camera_smoothing,std::memory_order_relaxed);   // [player camera]
        gdl::scene_render::camrig::g_stick_enabled.store(state.camera_stick,std::memory_order_relaxed);
        gdl::scene_render::camrig::g_fov.store(state.camera_fov,std::memory_order_relaxed);
        gdl::scene_render::split::g_hud_opacity.store(state.hud_opacity,std::memory_order_relaxed);   // the strips of ui/split_hud.h
        if(gpu::apply_presentation_settings)gpu::apply_presentation_settings(state.env);
        if(gpu::scene_source_apply)gpu::scene_source_apply(state.env);
        last_stages=std::move(state);
    }
    static StageState presentation_stage_state(const PcSettings &s) {
        StageState state;
        auto &v=state.env;
        const bool upscaler=s.aa_mode=="dlaa"||s.aa_mode.rfind("dlss_",0)==0||s.aa_mode.rfind("fsr_",0)==0||s.aa_mode.rfind("xess_",0)==0;
        v.emplace_back("GDL_UPSCALER",upscaler?s.aa_mode:std::string("none"));
        v.emplace_back("GDL_DLSS_PRESET",s.dlss_preset);
        v.emplace_back("GDL_CRT",s.crt_preset);
        v.emplace_back("GDL_CRT_PRESET",s.crt_preset_path);
        v.emplace_back("GDL_CRT_SOURCE",s.crt_source);
        v.emplace_back("GDL_HUD_STYLE",s.hud_style);
        state.split_layout=std::max(0,gdl::scene_render::split::layout_mode_of(s.splitscreen_2p_layout.c_str()));
        state.split_hud_scale=gdl::scene_render::split::hud_scale_of(s.splitscreen_hud_size.c_str());
        state.minimal_hud=!native_grid_view&&s.scene_source&&s.minimal_hud;
        state.camera_smoothing=s.camera_smoothing=="off"?0:s.camera_smoothing=="smooth"?2:1;
        state.camera_stick=s.camera_stick!="off";
        state.camera_fov=std::clamp(s.camera_fov/100.0f,0.70f,1.30f);
        state.hud_opacity=std::clamp(float(s.hud_opacity)/100.0f,0.4f,1.0f);
        v.emplace_back("GDL_HUD_SCALE",s.hud_scale);
        v.emplace_back("GDL_HUD_FILTER",s.hud_filter);
        v.emplace_back("GDL_SCENE_SOURCE",(s.scene_source||split_mode.load())?"1":"0");
        v.emplace_back("GDL_SCENE_ANISO",std::to_string(s.anisotropy));
        v.emplace_back("GDL_RENDER_SCALE",s.internal_scale?std::to_string(s.internal_scale):std::string("match"));
        v.emplace_back("GDL_SCENE_INTERNAL",s.internal_scale?std::to_string(s.internal_scale):std::string("match"));
        if(s.aa_mode=="off"||s.aa_mode.compare(0,4,"msaa")==0)
            v.emplace_back("GDL_SCENE_MSAA",s.aa_mode.compare(0,4,"msaa")==0?s.aa_mode.substr(4):std::string("1"));
        else
            v.emplace_back("GDL_SCENE_MSAA","1");
        v.emplace_back("GDL_SCENE_INTERPOLATE",smooth_motion(s)?"1":"0");   // Original (30): no in-between frames
        v.emplace_back("GDL_SCENE_LATENCY",s.interpolation_latency=="smoothest"?"3":"0");
        std::string aspect=s.widescreen?s.aspect_ratio:std::string("4:3");
        if((aspect=="4:3"||aspect=="auto")&&s.widescreen)aspect="window";
        else if(aspect=="16:10")aspect="1.6";
        else if(aspect=="32:9")aspect="3.5555556";
        else if(aspect=="custom") {
            std::ostringstream text;text.imbue(std::locale::classic());
            text<<std::setprecision(7)<<std::min(s.custom_aspect,3.999f);
            aspect=text.str();
        }
        v.emplace_back("GDL_SCENE_ASPECT",aspect);
        v.emplace_back("GDL_SCENE_CULL_MARGIN",s.widescreen?"1.15":"1.0");
        v.emplace_back("GDL_WIDE_ACTIVATION",(s.widescreen&&s.wide_gameplay)?"1":"0");
        v.emplace_back("GDL_NATIVE_GRID",(native_grid_view&&!split_mode.load())?"1":"0");   // F10 stock view
        // Every option the scene renderer or a presenter stage re-reads on Apply comes from the one list in settings.cpp
        // (explicit values, so that an Apply can also turn an option off); it carries GDL_SCENE_RT .. GDL_SCENE_GORE and
        // GDL_MOTION_BLUR (a step of the upscale stage, read by stage_glue.cpp from the same list).
        for(auto &e:scene_option_environment(s,true))v.push_back(std::move(e));
        // frame generation / Reflex (docs/gpu_live.md "Round 5"): GDL_FRAMEGEN and GDL_REFLEX from the
        // environment win, as at start; the post stage's HDR encode follows the presenter's HDR options
        v.emplace_back("GDL_FRAMEGEN",std::getenv("GDL_FRAMEGEN")?std::string(std::getenv("GDL_FRAMEGEN")):frame_generation_in_use(s));
        v.emplace_back("GDL_REFLEX",std::getenv("GDL_REFLEX")?std::string(std::getenv("GDL_REFLEX")):std::string(s.low_latency?"1":"0"));
        {const auto o=present_options(s);
         v.emplace_back("GDL_HDR_PAPER_WHITE",std::to_string(o.hdr_paper_white));v.emplace_back("GDL_HDR_PEAK",std::to_string(o.hdr_peak));
         v.emplace_back("GDL_HDR_SDR_DECODE",o.hdr_srgb_decode?"srgb":"gamma22");}
        return state;
    }
#else
    void apply_presentation_stages(const PcSettings &) {}   // no GPU presentation stages off Windows
#endif
    // The presenter's options as last handed over (apply, preview), compared as built (environment overrides included).
    std::optional<gpu::PresentOptions> last_present;
    static bool same_present_options(const gpu::PresentOptions &a,const gpu::PresentOptions &b) {
        // The structured binding names every member: a field added to PresentOptions stops this from compiling until it
        // is compared here too.
        auto fields=[](const gpu::PresentOptions &o){
            const auto &[sync,cap,aspect,integer,ambient,filter,gamma,scanlines,sharpness,saturation,brightness,contrast,
                         assist,matrix,hud_opacity,format,paper_white,peak,srgb]=o;
            return std::tie(sync,cap,aspect,integer,ambient,filter,gamma,scanlines,sharpness,saturation,brightness,contrast,
                            assist,matrix,hud_opacity,format,paper_white,peak,srgb);
        };
        return fields(a)==fields(b);
    }
    static gpu::PresentOptions present_options(const PcSettings &s) {
        gpu::PresentOptions o;
        o.sync=s.vsync?gpu::SyncMode::vsync:(s.vrr?gpu::SyncMode::vrr:gpu::SyncMode::immediate);
        o.frame_cap=s.render_cap;
        o.aspect=s.aspect_mode=="original"?gpu::AspectMode::original_4_3:gpu::AspectMode::stretch;
        o.integer_scaling=s.integer_scaling;
        o.ambient_light=s.ambient_light;
        o.filter=s.scaling_filter=="nearest"?gpu::ScaleFilter::nearest:(s.scaling_filter=="sharp"||s.scaling_filter=="sharp_bilinear")?gpu::ScaleFilter::sharp_bilinear:gpu::ScaleFilter::linear;
        o.gamma=s.gamma;o.scanline_strength=s.scanline_strength;o.sharpness=s.sharpness;
        o.saturation=s.saturation;o.brightness=s.brightness;o.contrast=s.contrast;
        // Accessibility (runtime/colour_assist.h): colour-blind assist matrix and HUD opacity.
        {const auto mode=colour_assist::mode_of(s.colour_assist);o.colour_assist=mode!=colour_assist::Mode::Off;
         const auto m=colour_assist::correction(mode);std::copy(m.begin(),m.end(),o.colour_matrix.begin());
         o.hud_opacity=std::clamp(float(s.hud_opacity)/100.0f,0.4f,1.0f);}
        // HDR (docs/gpu_live.md "Round 5"): settings hdr -> HDR10; GDL_HDR=off|hdr10|scrgb overrides; paper white
        // and peak from the settings or GDL_HDR_PAPER_WHITE / GDL_HDR_PEAK. The presenter falls back to SDR when the
        // display has no HDR (DisplayInfo::output_note).
        o.format=s.hdr?gpu::OutputFormat::hdr10:gpu::OutputFormat::sdr8;
        o.hdr_paper_white=float(s.hdr_paper_white);o.hdr_peak=float(s.hdr_peak);o.hdr_srgb_decode=s.hdr_sdr_decode=="srgb";
        if(const char *hdr=std::getenv("GDL_HDR")) {
            const std::string v=hdr;
            if(v=="hdr10"||v=="1"||v=="on")o.format=gpu::OutputFormat::hdr10;else if(v=="scrgb")o.format=gpu::OutputFormat::scrgb;else if(v=="off"||v=="0"||v=="sdr")o.format=gpu::OutputFormat::sdr8;
        }
        if(const char *pw=std::getenv("GDL_HDR_PAPER_WHITE")){const float f=std::strtof(pw,nullptr);if(f>0)o.hdr_paper_white=f;}
        if(const char *pk=std::getenv("GDL_HDR_PEAK")){const float f=std::strtof(pk,nullptr);if(f>0)o.hdr_peak=f;}
        if(const char *dec=std::getenv("GDL_HDR_SDR_DECODE"))o.hdr_srgb_decode=std::string(dec)=="srgb";
        // Diagnostic overrides, so tests need not write a settings file.
        if(const char *sync=std::getenv("GDL_PRESENT_SYNC")) {
            const std::string v=sync;
            if(v=="vsync")o.sync=gpu::SyncMode::vsync;else if(v=="immediate")o.sync=gpu::SyncMode::immediate;else if(v=="vrr")o.sync=gpu::SyncMode::vrr;
        }
        if(const char *cap=std::getenv("GDL_PRESENT_CAP"))o.frame_cap=unsigned(std::strtoul(cap,nullptr,10));
        if(const char *filter=std::getenv("GDL_PRESENT_FILTER")) {
            const std::string v=filter;
            if(v=="nearest")o.filter=gpu::ScaleFilter::nearest;else if(v=="linear")o.filter=gpu::ScaleFilter::linear;else if(v=="sharp")o.filter=gpu::ScaleFilter::sharp_bilinear;
        }
        if(const char *aspect=std::getenv("GDL_PRESENT_ASPECT")) {
            const std::string v=aspect;
            if(v=="stretch")o.aspect=gpu::AspectMode::stretch;else if(v=="integer")o.integer_scaling=true;else if(v=="4:3"){o.aspect=gpu::AspectMode::original_4_3;o.integer_scaling=false;}
        }
        return o;
    }
    std::string presenter_report() const {
        if(!presenter)return {};
        const auto s=presenter->statistics();const auto d=presenter->display();
        std::ostringstream o;
        o<<"PRESENTER display: adapter=\""<<d.adapter<<"\" output="<<d.output<<" "<<d.width<<"x"<<d.height<<" refresh="<<d.refresh_hz<<"Hz hdr_active="<<d.hdr_active
         <<" hdr_capable="<<d.hdr_supported<<" peak_nits="<<d.max_luminance<<" bits="<<d.bits_per_color<<" tearing_supported="<<d.tearing_supported<<"\n"
         <<"PRESENTER swap chain: "<<s.swap_chain<<"; back buffer "<<s.back_buffer_width<<"x"<<s.back_buffer_height<<"; image "<<s.image_width<<"x"<<s.image_height<<"\n"
         <<"PRESENTER frames: presents="<<s.presents<<" new_images="<<s.new_images<<" repeats="<<s.repeats<<" source_images="<<s.source_images
         <<" dropped_images="<<s.dropped_images<<" burst_images="<<s.burst_images<<" deepest_queue="<<s.deepest_queue<<" late="<<s.late_presents<<" cpu_uploads="<<s.cpu_uploads<<" resizes="<<s.resizes<<" errors="<<s.device_errors
         <<" mean_interval_ms="<<s.mean_interval_ms<<" max_interval_ms="<<s.max_interval_ms<<"\n"
         <<"PRESENTER interval histogram ms [<2,<4,<6,<8.5,<12.5,<17.5,<25,<35,<50,>=50]:";
        for(const auto count:s.histogram)o<<' '<<count;
        o<<char(10)<<"PRESENTER display refreshes between consecutive new images (DXGI frame statistics) [1,2,3,4,5,6,7+]:";
        for(unsigned i=1;i<8;++i)o<<' '<<s.refresh_histogram[i];
        o<<"\n";
        return o.str();
    }
    void window_pixels(uint32_t &w,uint32_t &h,bool borderless=false) const {
        const auto flags=SDL_GetWindowFlags(window);
        const bool is_borderless=borderless||((flags&SDL_WINDOW_FULLSCREEN)&&!SDL_GetWindowFullscreenMode(window));
        if(is_borderless) {
            if(const SDL_DisplayMode *desktop=SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window))) {
                const double scale=desktop->pixel_density>0.0f?double(desktop->pixel_density):1.0;
                const int dw=int(std::lround(double(desktop->w)*scale)),dh=int(std::lround(double(desktop->h)*scale));
                if(dw>0&&dh>0){w=uint32_t(dw);h=uint32_t(dh);return;}
            }
        }
        int pw=0,ph=0;SDL_GetWindowSizeInPixels(window,&pw,&ph);
        w=uint32_t(std::max(pw,0));h=uint32_t(std::max(ph,0));
    }
    void create_sdl_renderer() {
        renderer=SDL_CreateRenderer(window,nullptr);
        if(!renderer)throw std::runtime_error(SDL_GetError());
        if(!SDL_SetRenderVSync(renderer,settings.vsync?1:0))
            std::fprintf(stderr,"SDL vsync setting unavailable (%s); continuing\n",SDL_GetError());
        query_sdl_vsync();
    }
    // The presenter failed (device removed, swap chain lost): continue with the
    // SDL renderer. Software frames keep arriving through present_frame.
    bool presenter_lost=false;   // present_frame: GPU-resident frames (no pixels) may still arrive after the fall-back
    void fall_back_to_sdl() {
        std::fprintf(stderr,"Direct3D 12 presenter stopped (%s); continuing with the SDL renderer\n",presenter->error().c_str());
        presenter.reset();overlay_shown=false;last_overlay_valid=false;presenter_lost=true;
        gpu::picture::scene_startup.store(gpu::picture::SceneStartup::Failed);
        ImGui::SetCurrentContext(imgui);
        if(imgui_sdl){ImGui_ImplSDL3_Shutdown();imgui_sdl=false;}
        auto &io=ImGui::GetIO();
        io.BackendFlags&=~(ImGuiBackendFlags_RendererHasTextures|ImGuiBackendFlags_RendererHasVtxOffset);io.BackendRendererName=nullptr;
        for(ImTextureData *texture:ImGui::GetPlatformIO().Textures){texture->SetTexID(ImTextureID_Invalid);texture->SetStatus(ImTextureStatus_Destroyed);}
        create_sdl_renderer();
        if(!ImGui_ImplSDL3_InitForSDLRenderer(window,renderer))throw std::runtime_error("ImGui SDL3 initialization failed");
        imgui_sdl=true;
        if(!ImGui_ImplSDLRenderer3_Init(renderer))throw std::runtime_error("ImGui renderer initialization failed");
        imgui_renderer=true;uploaded_frame.reset();
    }
    // Digest of the last submitted overlay frame so unchanged UI frames (static HUD / pause / title)
    // skip heap allocations and presenter->set_overlay() without keeping a duplicate copy of vertices/indices/cmds.
    struct OverlayDigest {
        bool hud_only=false;
        float pos[2]={0,0},size[2]={0,0};
        size_t vtx_bytes=0,idx_count=0,cmd_count=0;
        uint64_t h0=0,h1=0;
        bool operator==(const OverlayDigest &o) const {
            return hud_only==o.hud_only&&pos[0]==o.pos[0]&&pos[1]==o.pos[1]&&
                   size[0]==o.size[0]&&size[1]==o.size[1]&&
                   vtx_bytes==o.vtx_bytes&&idx_count==o.idx_count&&cmd_count==o.cmd_count&&
                   h0==o.h0&&h1==o.h1;
        }
    };
    bool last_overlay_valid=false;
    OverlayDigest last_overlay_digest{};
    static OverlayDigest compute_overlay_digest(const ImDrawData *data,bool hud_only,size_t total_vtx_bytes,size_t total_idx,size_t command_count) {
        OverlayDigest d;
        d.hud_only=hud_only;
        d.pos[0]=data->DisplayPos.x;d.pos[1]=data->DisplayPos.y;
        d.size[0]=data->DisplaySize.x;d.size[1]=data->DisplaySize.y;
        d.vtx_bytes=total_vtx_bytes;d.idx_count=total_idx;d.cmd_count=command_count;
        uint64_t a=0x9e3779b97f4a7c15ull^uint64_t(hud_only)^(uint64_t(total_vtx_bytes)<<1);
        uint64_t b=0xbf58476d1ce4e5b9ull^uint64_t(total_idx)^(uint64_t(command_count)<<17);
        auto mix64=[&](uint64_t v) {
            a^=v;a*=0xd6e8feb86659fd93ull;a^=a>>32;
            b+=v+0x9e3779b97f4a7c15ull;b=(b^(b>>30))*0x94d049bb133111ebull;b^=b>>31;
        };
        auto mix_bytes=[&](const void *ptr,size_t n) {
            const auto *p=static_cast<const uint8_t*>(ptr);
            size_t i=0;
            for(;i+8<=n;i+=8){uint64_t w;std::memcpy(&w,p+i,8);mix64(w);}
            if(i<n){uint64_t tail=0;std::memcpy(&tail,p+i,n-i);mix64(tail^(uint64_t(n-i)<<56));}
        };
        uint32_t v_base=0,i_base=0;
        for(const ImDrawList *list:data->CmdLists) {
            const size_t vb=size_t(list->VtxBuffer.Size)*sizeof(ImDrawVert);
            if(vb)mix_bytes(list->VtxBuffer.Data,vb);
            mix64(0x1111111111111111ull^vb);
            const size_t ic=size_t(list->IdxBuffer.Size);
            if(ic)mix_bytes(list->IdxBuffer.Data,ic*sizeof(uint16_t));
            mix64(0x2222222222222222ull^ic);
            for(const ImDrawCmd &command:list->CmdBuffer) {
                if(command.UserCallback||!command.ElemCount)continue;
                uint32_t clip_bits[4];
                std::memcpy(clip_bits,&command.ClipRect.x,16);
                mix64(uint64_t(clip_bits[0])|(uint64_t(clip_bits[1])<<32));
                mix64(uint64_t(clip_bits[2])|(uint64_t(clip_bits[3])<<32));
                mix64(uint64_t(command.GetTexID()));
                mix64(uint64_t(command.ElemCount)|(uint64_t(i_base+command.IdxOffset)<<32));
                mix64(uint64_t(v_base+command.VtxOffset));
            }
            v_base+=uint32_t(list->VtxBuffer.Size);i_base+=uint32_t(list->IdxBuffer.Size);
        }
        d.h0=a;d.h1=b;
        return d;
    }
    // Deep copy of the finished ImGui frame for the presenter thread. Texture
    // requests are honoured here, on the thread that owns the context.
    // Returns nullptr when `allow_skip` is true and the frame matches the last submitted frame.
    std::unique_ptr<gpu::OverlayFrame> snapshot_overlay(bool hud_only,bool allow_skip) {
        ImDrawData *data=ImGui::GetDrawData();
        bool has_texture_work=false;
        if(data->Textures)for(ImTextureData *texture:*data->Textures) {
            if(texture->Status==ImTextureStatus_WantCreate||texture->Status==ImTextureStatus_WantUpdates||
               (texture->Status==ImTextureStatus_WantDestroy&&texture->UnusedFrames>0)){has_texture_work=true;break;}
        }
        const size_t total_vtx_bytes=size_t(data->TotalVtxCount)*sizeof(ImDrawVert);
        const size_t total_idx=size_t(data->TotalIdxCount);
        size_t command_count=0;
        for(const ImDrawList *list:data->CmdLists)
            for(const ImDrawCmd &command:list->CmdBuffer)if(!command.UserCallback&&command.ElemCount)++command_count;
        static_assert(sizeof(ImDrawVert)==20&&sizeof(ImDrawIdx)==2,"overlay hand-over assumes the default ImGui vertex and index layout");
        // Fast path: unchanged static overlay (zero heap allocations, zero presenter lock/upload).
        bool have_digest=false;
        OverlayDigest digest{};
        if(allow_skip&&last_overlay_valid&&!has_texture_work) {
            digest=compute_overlay_digest(data,hud_only,total_vtx_bytes,total_idx,command_count);
            have_digest=true;
            if(digest==last_overlay_digest)return nullptr;
        }
        auto frame=std::make_unique<gpu::OverlayFrame>();
        if(has_texture_work&&data->Textures)for(ImTextureData *texture:*data->Textures) {
            if(texture->Status==ImTextureStatus_OK)continue;
            if(texture->Status==ImTextureStatus_WantCreate||texture->Status==ImTextureStatus_WantUpdates) {
                gpu::OverlayTexture t;
                t.id=texture->Status==ImTextureStatus_WantUpdates&&texture->TexID!=ImTextureID_Invalid?uint64_t(texture->TexID):overlay_texture_id++;
                t.width=uint32_t(texture->Width);t.height=uint32_t(texture->Height);
                t.rgba.resize(size_t(t.width)*t.height);
                const unsigned char *pixels=static_cast<const unsigned char*>(texture->GetPixels());
                if(texture->BytesPerPixel==4)std::memcpy(t.rgba.data(),pixels,t.rgba.size()*4);
                else for(size_t i=0;i<t.rgba.size();++i)t.rgba[i]=0x00ffffffu|(uint32_t(pixels[i])<<24);
                texture->SetTexID(ImTextureID(t.id));texture->SetStatus(ImTextureStatus_OK);
                frame->textures.push_back(std::move(t));
            } else if(texture->Status==ImTextureStatus_WantDestroy&&texture->UnusedFrames>0) {
                gpu::OverlayTexture t;t.id=uint64_t(texture->TexID);
                frame->textures.push_back(std::move(t));
                texture->SetTexID(ImTextureID_Invalid);texture->SetStatus(ImTextureStatus_Destroyed);
            }
        }
        frame->display_pos[0]=data->DisplayPos.x;frame->display_pos[1]=data->DisplayPos.y;
        frame->display_size[0]=data->DisplaySize.x;frame->display_size[1]=data->DisplaySize.y;
        frame->hud_only=hud_only;
        frame->vertices.resize(total_vtx_bytes);
        frame->indices.resize(total_idx);
        frame->commands.reserve(command_count);
        size_t v_off=0,i_off=0;
        uint32_t vertex_base=0,index_base=0;
        for(const ImDrawList *list:data->CmdLists) {
            const size_t vb=size_t(list->VtxBuffer.Size)*sizeof(ImDrawVert);
            if(vb){std::memcpy(frame->vertices.data()+v_off,list->VtxBuffer.Data,vb);v_off+=vb;}
            const size_t ic=size_t(list->IdxBuffer.Size);
            if(ic){std::memcpy(frame->indices.data()+i_off,list->IdxBuffer.Data,ic*sizeof(uint16_t));i_off+=ic;}
            for(const ImDrawCmd &command:list->CmdBuffer) {
                if(command.UserCallback||!command.ElemCount)continue;
                gpu::OverlayCommand c;
                c.clip[0]=command.ClipRect.x;c.clip[1]=command.ClipRect.y;c.clip[2]=command.ClipRect.z;c.clip[3]=command.ClipRect.w;
                c.texture=uint64_t(command.GetTexID());c.index_count=command.ElemCount;
                c.index_offset=index_base+command.IdxOffset;c.vertex_offset=vertex_base+command.VtxOffset;
                frame->commands.push_back(c);
            }
            vertex_base+=uint32_t(list->VtxBuffer.Size);
            index_base+=uint32_t(list->IdxBuffer.Size);
        }
        if(!have_digest)digest=compute_overlay_digest(data,hud_only,total_vtx_bytes,total_idx,command_count);
        last_overlay_digest=digest;
        last_overlay_valid=true;
        return frame;
    }
    unsigned visible_reticles() {
        const bool gameplay=presenter&&!stock_view&&settings.hud_opacity&&
            hero_roster::game_state()==0x400Fu&&!fp::paused.load()&&!movies->active()&&
            !(menu&&menu->is_open())&&!screen&&!front.active()&&!front.transition_active()&&
            !journey_transition.active()&&!loading_text::visible()&&(focused||input_without_focus);
        return fp::reticle_mask(view_mask,fp::active.load(),fp::available.load(),gameplay);
    }
    // Presenter mode: the menu and overlays tick here, from pump(), whether or
    // not the game produces frames (paused, loading, settings-only window).
    void presenter_tick() {
        if(!presenter)return;
        if(!presenter->healthy()){fall_back_to_sdl();return;}
        const auto now=std::chrono::steady_clock::now();
        for(auto capture=captures.begin();capture!=captures.end();) {
            if(std::chrono::duration<double>(now-created).count()<capture->seconds){++capture;continue;}
            const bool saved=presenter->capture_back_buffer(capture->path);
            std::fprintf(stderr,"PRESENTER capture %s: %s\n",capture->path.c_str(),saved?"saved":"failed");
            capture=captures.erase(capture);
        }
        // GDL_PRESENT_REPORT_AT=seconds: an interim statistics report (to difference against the final one).
        if(report_at>0&&std::chrono::duration<double>(now-created).count()>=report_at){report_at=0;std::fprintf(stderr,"PRESENTER interim report%c%s",10,presenter_report().c_str());}
        const double now_s=std::chrono::duration<double>(now.time_since_epoch()).count();
        const uint32_t guest_state=hero_roster::game_state();
        const bool select_on=!stock_view&&hero_overlay::select_wanted();
        // Start the select renderer during boot, even when there is no title
        // overlay to draw (quick start, replays). A live column owns requests.
        // Keep prepare() alive on 0x400A while a host screen is open or before a hero appears (live Options draws select3d directly behind the menu).
        if(!stock_view && (guest_state==0 || (guest_state>=0x8000 && guest_state<=0x8009) ||
                           (guest_state==0x400A && (!hero_overlay::select_wanted() || screen)))) {
            ImGui::SetCurrentContext(imgui);
            uint32_t pw=0,ph=0;window_pixels(pw,ph,settings.window_mode=="borderless");
            select3d::prepare(settings,overlay_side_bands(),start_class,int(pw),int(ph));
        }
        const bool jt_enabled=!stock_view&&!(menu&&menu->is_open())&&!front.active()&&!front.transition_active()&&!screen&&!movies->active();
        gdl::gpu::picture::hold_supported.store(true,std::memory_order_relaxed);   // this is the presenter's overlay path
        journey_transition.update(now_s,guest_state,jt_enabled);
        const uint64_t hud_now=SDL_GetTicks();
        const unsigned reticles=visible_reticles();
        const bool wanted=reticles||(menu&&menu->is_open())||front.active()||front.transition_active()||journey_transition.active()||loading_text::visible()||settings.show_performance||diagnostics.on()||(!focused&&!input_without_focus)||screen||!multiplayer_toasts.empty()||!achievement_queue.empty()||
                          health_hint::wanted(hud_now)||companion_cue.active(hud_now)||split_hud::wanted()||select_on||quality_plaque_active()||movies->active();
        if(!wanted) {
            last_reticles=0;
            if(overlay_shown){presenter->set_overlay(nullptr);overlay_shown=false;last_overlay_valid=false;}
            return;
        }
        // The presenter keeps showing the last overlay every refresh, so the UI needs a new ImGui frame only for a new game
        // picture (HUD anchors follow the game) and otherwise at 120 Hz with a menu, screen, title or movie up (hover and
        // animations), 60 Hz for HUD-only drawing. render() is called at presenter_tick_rate (500 Hz) with the same game
        // picture: when it forced a tick, the whole overlay was built and deep-copied up to 500 times a second (audit
        // c_ui-1, 2026-12-17). The first frame of a shown overlay always draws. "Animated" is every overlay that is not the
        // in-game HUD (the hud_only list below, without the focus condition): menus, screens, title, journey transition,
        // loading text, character select, quality plaque, movies.
        auto animated=[&]{
            return (menu&&menu->is_open())||front.active()||front.transition_active()||journey_transition.active()||
                loading_text::visible()||screen||select_on||quality_plaque_active()||movies->active();
        };
        const auto min_interval=std::chrono::microseconds(animated()?8333:16600);
        const bool new_picture=source_sequence!=ui_tick_source;
        // A pane can change view without a new simulation frame. Replace
        // the cached HUD immediately, even if other overlays remain visible.
        if(overlay_shown&&reticles==last_reticles&&!new_picture&&now-ui_tick_time<min_interval)return;
        ui_tick_time=now;ui_tick_source=source_sequence;
        const perf::CpuZone zone("ui");
        presentation_stats.presentations=presenter->statistics().presents;
        if(draw_ui(false)) {
            // only in-game HUD drawing (Minimal HUD strips, Buy health hint, toasts): the presenter hands it to a frame
            // generator as its UI layer instead of suspending generation as a menu does
            const bool hud_only=!animated()&&(focused||input_without_focus);   // as it stands after draw_ui
            // Identical draw data is not handed over again (the presenter keeps the last overlay); audit c_ui-2.
            auto frame=snapshot_overlay(hud_only,overlay_shown);
            if(frame)presenter->set_overlay(std::move(frame));
            overlay_shown=true;
        } else if(overlay_shown){
            presenter->set_overlay(nullptr);
            overlay_shown=last_overlay_valid=false;
        }
    }
    void apply_window(const PcSettings &next) {
        if(SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN)check(SDL_SetWindowFullscreen(window,false),"leave fullscreen");
        check(SDL_SetWindowFullscreenMode(window,nullptr),"clear fullscreen mode");
        check(SDL_SetWindowSize(window,next.width,next.height),"window size");
        if(next.window_mode=="fullscreen") {
            SDL_DisplayMode mode{};
            // A mode the display does not have (another monitor, a headless or remote session) falls back
            // to borderless fullscreen at the desktop resolution instead of failing (r8c_ui).
            const bool found=SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(window),next.width,next.height,float(next.fullscreen_refresh),true,&mode);
            const bool exact=found&&mode.w==next.width&&mode.h==next.height&&!(next.fullscreen_refresh&&std::abs(mode.refresh_rate-float(next.fullscreen_refresh))>1.f);
            if(exact&&SDL_SetWindowFullscreenMode(window,&mode)&&SDL_SetWindowFullscreen(window,true))return;
            const std::string reason=exact?SDL_GetError():"mode unavailable";
            // Windows may advertise a mode and still reject the actual switch.
            // Clear the failed exclusive request before re-entering fullscreen.
            check(SDL_SetWindowFullscreen(window,false),"leave failed exclusive fullscreen");
            check(SDL_SetWindowFullscreenMode(window,nullptr),"clear failed fullscreen mode");
            std::cout<<"Exclusive fullscreen "<<next.width<<"x"<<next.height
                     <<(next.fullscreen_refresh?" at "+std::to_string(next.fullscreen_refresh)+" Hz":std::string())
                     <<" unavailable ("<<reason<<"), using borderless fullscreen"<<std::endl;
            check(SDL_SetWindowFullscreen(window,true),"borderless fullscreen");
            SDL_SyncWindow(window);
        }else if(next.window_mode=="borderless"){check(SDL_SetWindowFullscreen(window,true),"borderless fullscreen");SDL_SyncWindow(window);}
    }
    void apply(const PcSettings &next) {
        next.validate();
        const auto compiled=compile_keys(next);
        // A changed joystick mode is stored for the next start; this session
        // keeps the mode the game was started with (active_joystick_mode).
        const PcSettings previous=settings;
        const bool video_changed=display_state_dirty||next.width!=previous.width||next.height!=previous.height||next.window_mode!=previous.window_mode||next.fullscreen_refresh!=previous.fullscreen_refresh;
#ifdef _WIN32
        StageState stages=presentation_stage_state(next);
        const bool stages_changed=display_state_dirty||!last_stages||stages!=*last_stages;
#else
        const bool stages_changed=false;
#endif
        const gpu::PresentOptions present=present_options(next);
        const bool present_changed=display_state_dirty||!last_present||!same_present_options(present,*last_present);
        // Without a presenter (other systems, or after fall_back_to_sdl) the retained picture is re-processed by
        // PresentationEffects, which also reads fields neither list covers (anti_aliasing): any change counts there.
        const bool options_changed=video_changed||stages_changed||present_changed||(!presenter&&!(next==previous));
        const bool scale_mode_changed=video_changed||next.integer_scaling!=previous.integer_scaling||next.scaling_filter!=previous.scaling_filter;
        try {
            if(video_changed)apply_window(next);
            if(renderer&&(display_state_dirty||next.vsync!=previous.vsync)) {
                if(!SDL_SetRenderVSync(renderer,next.vsync?1:0))
                    std::fprintf(stderr,"SDL vsync setting unavailable (%s); continuing\n",SDL_GetError());
                query_sdl_vsync();
            }
#ifdef _WIN32
            // stages first: a frame-generation change must be known to the device provider before the presenter
            // re-checks its swap chain kind on the new options
            if(presenter&&stages_changed)push_presentation_stages(std::move(stages));
#endif
            if(presenter){
                if(options_changed){presenter->set_options(present);last_present=present;}
                if(video_changed){uint32_t pw=0,ph=0;window_pixels(pw,ph,next.window_mode=="borderless");if(pw&&ph)presenter->resize(pw,ph);presenter->display_changed();}
            }
            if(texture&&scale_mode_changed)check(SDL_SetTextureScaleMode(texture,(next.integer_scaling||next.scaling_filter=="nearest")?SDL_SCALEMODE_NEAREST:SDL_SCALEMODE_LINEAR),"scaling filter");
        }catch(const std::exception &error) {
            const std::string reason=error.what();
            try {
                if(video_changed)apply_window(previous);
                if(renderer){SDL_SetRenderVSync(renderer,previous.vsync?1:0);query_sdl_vsync();}
#ifdef _WIN32
                if(presenter&&stages_changed)apply_presentation_stages(previous);
#endif
                if(presenter&&options_changed){last_present=present_options(previous);presenter->set_options(*last_present);}
                if(texture&&scale_mode_changed)check(SDL_SetTextureScaleMode(texture,(previous.integer_scaling||previous.scaling_filter=="nearest")?SDL_SCALEMODE_NEAREST:SDL_SCALEMODE_LINEAR),"restore scaling filter");
                display_state_dirty=false;
            }catch(const std::exception &rollback) {display_state_dirty=true;throw std::runtime_error(reason+"; display restore failed: "+rollback.what());}
            throw std::runtime_error(reason);
        }
        display_state_dirty=false;
        settings=next;keys=compiled;rally_bindings.resolve(next);
        gdl::sound_engine_configure(next.audio_sound_design=="enhanced"?sound_design_map():std::string());
        gdl::kill_sound_enabled.store(next.audio_kill_sound=="on",std::memory_order_relaxed);
        textures::select(next.hd_world_textures=="enhanced");
        textures::select_characters(next.character_models=="enhanced");
        textures::select_hud(next.hd_hud_textures=="enhanced");
        movies->set_enabled(next.hd_movies=="enhanced");
        set_prompt_style(next.glyph_style);
        if(next.audio_device!=previous.audio_device){
            SDL_AudioDeviceID chosen=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
            {
                std::lock_guard lock(audio_device_mutex);
                desired_audio_device=next.audio_device;
                ++audio_device_generation;
                chosen=find_audio_device_locked(desired_audio_device);
            }
            // Switch the shared output right away when paused so menu sounds follow without waiting for gameplay to resume.
            if(audio_paused.load(std::memory_order_acquire)&&(SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO)) {
                auto &bus=gdl::MasterBus::get();
                if(!bus.open(chosen)&&chosen!=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)bus.open(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
            }
        }
        desired_gain.store(std::pow(std::clamp(next.volume,0.0f,1.0f),1.5f),std::memory_order_relaxed);
        desired_render_options.store((next.render_workers<<8)|next.arcade_anisotropy(),std::memory_order_release);
        if(options_changed||video_changed){
            uploaded_frame.reset(); // Reapply image effects to the next retained scanout.
            reset_metrics();
            presentation_clock.reset();
        }
        assign_devices();
    }
    // ---- Options menu live preview and performance readout (2026-11-26, agent options_nextgen; runtime/pc_menu.cpp).
    // preview: the scene renderer and the presenter's CRT / HUD stages re-read the menu's preview settings through the same
    // path as Apply (apply_presentation_stages); `settings` and everything else of the session stay as they are, and the
    // menu ends every preview by sending the saved settings again. The paused capture is redrawn by the presenter thread
    // every refresh, so a change shows on the paused game at once (a recreated renderer rebuilds its textures itself).
    void preview_settings(const PcSettings &next) {
        next.validate();
#ifdef _WIN32
        if(!presenter)return;
        apply_presentation_stages(next);   // recorded as the last state pushed: the next Apply compares with the preview
        last_present=present_options(next);
        presenter->set_options(*last_present); // colour assist and HUD opacity preview on the paused game
        textures::select(next.hd_world_textures=="enhanced");
        textures::select_characters(next.character_models=="enhanced");
        textures::select_hud(next.hd_hud_textures=="enhanced");
        movies->set_enabled(next.hd_movies=="enhanced");
#else
        (void)next;
#endif
    }
    // Frame rate in play, sampled once a second while the game runs (not in the menu, the front end or a host screen), so
    // that the menu can show what play looked like before it paused the game.
    std::chrono::steady_clock::time_point play_sample_time{};
    uint64_t play_sample_presents=0;bool play_sample_valid=false;
    double play_fps=0,play_scene_ms=0;
    // [title camera] scene_render/title_camera.h: the 3D scene behind the title drifts only while the title itself is shown
    // over the attract sequence (not starting a game, not idle-hidden, no menu, host screen or confirmation on top).
    void update_title_camera() {
#ifdef _WIN32
        if(!gpu::scene_source_set_title_camera)return;
        const bool shown=!settings_only&&front.screen()==FrontEndScreen::Title&&!front.starting()&&!front.confirming()&&
            front.visibility()>0.5f&&!(menu&&menu->is_open())&&!screen;
        gpu::scene_source_set_title_camera(shown);
#endif
    }
    void sample_play_performance() {
        if(settings_only)return;
        const bool playing=!(menu&&menu->is_open())&&!front.active()&&!screen;
        if(!playing){play_sample_valid=false;return;}
        const auto now=std::chrono::steady_clock::now();
        if(play_sample_valid&&now-play_sample_time<std::chrono::seconds(1))return;
        const uint64_t presents=presenter?presenter->statistics().presents:presentation_stats.presentations;
        if(play_sample_valid) {
            const double dt=std::chrono::duration<double>(now-play_sample_time).count();
            play_fps=presents>=play_sample_presents?double(presents-play_sample_presents)/dt:0;
            double ms=0;
#ifdef _WIN32
            if(gpu::scene_source_frame_stats)gpu::scene_source_frame_stats(&ms,nullptr,nullptr);
#endif
            play_scene_ms=ms;
        }
        play_sample_time=now;play_sample_presents=presents;play_sample_valid=true;
    }
    MenuPerformance menu_performance() {
        MenuPerformance p;
        p.play_fps=play_fps;p.play_scene_gpu_ms=play_scene_ms;
#ifdef _WIN32
        if(gpu::scene_source_frame_stats){double ms=0;uint64_t used=0,budget=0;if(gpu::scene_source_frame_stats(&ms,&used,&budget)){p.scene_gpu_ms=ms;p.vram_used=used;p.vram_budget=budget;}}
        if(gpu::scene_source_rebuilding)p.rebuilding=gpu::scene_source_rebuilding();
#endif
        if(presenter){const auto d=presenter->display();p.refresh_hz=d.refresh_hz;p.gpu_name=d.adapter;}
        else if(const SDL_DisplayMode *mode=SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)))p.refresh_hz=mode->refresh_rate;
        window_pixels(p.output_width,p.output_height,settings.window_mode=="borderless");
        return p;
    }
    bool gameplay_neutral() const {
        for(unsigned p=0;p<raw_input.size();++p) {
            const auto &state=raw_input[p];
            // Diagonal travel can exceed the radial dead zone while neither
            // axis reaches the digital threshold. Wait for actual neutral.
            if(analog_movement(state,settings.smooth_analog,settings.analog_deadzone[cfg_route[p]]).strength>0)return false;
            if(active_joystick_mode=="49way") {
                if(state.digital_buttons||(state.buttons&(Start|Coin)))return false;
                if((calibrate_axis49(state.x,false)>>4)!=3||(calibrate_axis49(state.y,true)>>4)!=3)return false;
            }else if(state.buttons)return false;
        }
        return true;
    }
    void latch_navigation_release(const SDL_Event &event) {
        if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN)nav_releases.push_back({event.gbutton.which,int(event.gbutton.button),-1,1});
        else if(event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION)nav_releases.push_back({event.gaxis.which,-1,int(event.gaxis.axis),event.gaxis.value<0?-1:1});
        nav_release_latch=!nav_releases.empty();
    }
    bool navigation_released() {
        nav_releases.erase(std::remove_if(nav_releases.begin(),nav_releases.end(),[this](const NavRelease &held){
            auto *d=device(held.device);
            if(!d)return true;
            if(held.button>=0)return !SDL_GetGamepadButton(d->pad,static_cast<SDL_GamepadButton>(held.button));
            return int(SDL_GetGamepadAxis(d->pad,static_cast<SDL_GamepadAxis>(held.axis)))*held.direction<4000;
        }),nav_releases.end());
        return nav_releases.empty();
    }
    void latch_menu_controls() {
        nav_releases.clear();keyboard_releases.clear();
        // Ignore the controls already held when opening, until each is released.
        // Unused right sticks and unrelated devices never block game resumption.
        for(const auto &d:devices) {
            for(auto button:{SDL_GAMEPAD_BUTTON_SOUTH,SDL_GAMEPAD_BUTTON_EAST,SDL_GAMEPAD_BUTTON_WEST,SDL_GAMEPAD_BUTTON_NORTH,
                             SDL_GAMEPAD_BUTTON_START,SDL_GAMEPAD_BUTTON_BACK,SDL_GAMEPAD_BUTTON_GUIDE,
                             SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN,SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
                             SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER})
                if(SDL_GetGamepadButton(d.pad,button))nav_releases.push_back({d.id,int(button),-1,1});
            for(auto axis:{SDL_GAMEPAD_AXIS_LEFTX,SDL_GAMEPAD_AXIS_LEFTY}) {
                const int value=SDL_GetGamepadAxis(d.pad,axis);
                if(std::abs(value)>8000)nav_releases.push_back({d.id,-1,int(axis),value<0?-1:1});
            }
        }
        int count=0;const bool *keyboard=SDL_GetKeyboardState(&count);
        for(int k=0;k<count;++k)if(keyboard[k])keyboard_releases.push_back(static_cast<SDL_Scancode>(k));
        nav_release_latch=!nav_releases.empty();
    }
    void open_menu(bool coop=false,unsigned squad_humans=0) {
        ImGui::SetCurrentContext(imgui);
        if(stock_view)toggle_stock_view();   // the menu shows and saves the player's own settings
        auto &io=ImGui::GetIO();io.ClearEventsQueue();io.ClearInputKeys();io.ClearInputMouse();
        ImGui::ClearActiveID();io.AddFocusEvent(focused);
        float mouse_x=0,mouse_y=0;SDL_GetMouseState(&mouse_x,&mouse_y);io.AddMousePosEvent(mouse_x,mouse_y);
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);backend_gamepads_blocked=false;
        latch_menu_controls();
        menu->set_close_label(front.active()?"Back":settings_only?"Close":"Resume game");
        if(squad_humans)menu->open_companions(squad_humans,cfg_route);
        else if(coop)menu->open_coop();else menu->open();
        release_latch=true;
        menu_opened_at=std::chrono::steady_clock::now();
    }
    void reset_metrics(){
        metrics_time=std::chrono::steady_clock::now();metrics_presentations=presentation_stats.presentations;
        metrics_source=source_sequence;metrics_cycles=simulation_cycles.load(std::memory_order_relaxed);
        display_fps=source_fps=game_speed=0;
    }
    void finish_menu_close() {
        reset_metrics();
        ImGui::SetCurrentContext(imgui);
        ImGui::ClearActiveID();
        // Hidden menus do not run ImGui frames. Stop IME now, through the backend
        // callback so its cached request cannot restart text input on reopening.
        ImGuiPlatformImeData inactive;
        inactive.ViewportId=ImGui::GetMainViewport()->ID;
        auto &platform_io=ImGui::GetPlatformIO();
        if(platform_io.Platform_SetImeDataFn)
            platform_io.Platform_SetImeDataFn(imgui,ImGui::GetMainViewport(),&inactive);
        // The SDL backend may have no ImeWindow for a text-only request or an
        // unfocused window. Clear that remaining window state after its cache.
        if(SDL_TextInputActive(window))SDL_StopTextInput(window);
        imgui->PlatformImeData=imgui->PlatformImeDataPrev=inactive;
        imgui->WantTextInputNextFrame=0;
        auto &io=ImGui::GetIO();io.WantTextInput=false;
        io.ClearEventsQueue();io.ClearInputKeys();io.ClearInputMouse();
        release_latch=true;
        if(front.active()){
            if(menu->squad_saved())front.focus_play();
            front.replay_enter();
        }
        if(parked_lobby&&!screen)screen=std::move(parked_lobby);
        parked_lobby.reset();
    }
    void track_rally_event(const SDL_Event &event) {
        if(event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION) {
            if(!focused&&!input_without_focus)return;
            const auto &axis=event.gaxis;
            if(axis.axis!=SDL_GAMEPAD_AXIS_LEFT_TRIGGER&&axis.axis!=SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)return;
            const int p=player_of(axis.which);
            if(p<0||fp_mapped[p])return;
            auto &order=axis.axis==SDL_GAMEPAD_AXIS_LEFT_TRIGGER?rally[p].regroup:rally[p].send;
            order.note_trigger(axis.value,online_seat(p));
        }else if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN||event.type==SDL_EVENT_GAMEPAD_BUTTON_UP) {
            const int p=player_of(event.gbutton.which);
            if(p<0||!fp_mapped[p]||(!focused&&!input_without_focus))return;
            const auto b=event.gbutton.button;
            if(b!=SDL_GAMEPAD_BUTTON_SOUTH&&b!=SDL_GAMEPAD_BUTTON_WEST)return;
            auto &order=b==SDL_GAMEPAD_BUTTON_WEST?rally[p].regroup:rally[p].send;
            order.note_trigger(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN?32767:0,online_seat(p));
        }else if((event.type==SDL_EVENT_KEY_DOWN||event.type==SDL_EVENT_KEY_UP)&&!event.key.repeat&&focused) {
            const auto key=event.key.scancode;
            if(key==SDL_SCANCODE_UNKNOWN)return;
            for(int p=0;p<4;++p) {
                const auto c=cfg_route[p];
                if(key==RallyBindings::codes[c])rally[p].regroup.note_key(event.type==SDL_EVENT_KEY_DOWN,online_seat(p));
                if(key==RallyBindings::send_codes[c])rally[p].send.note_key(event.type==SDL_EVENT_KEY_DOWN,online_seat(p));
            }
        }
    }
    void read_inputs() {
        // Apply completed slot swaps before sampling either controller. The
        // result frame must already use the new player's buttons and bindings.
        service_slot_move();
        int keycount=0;const bool *keyboard=SDL_GetKeyboardState(&keycount);
        // Controller remap (setting start_opens_pause): the physical Start
        // button opens the pause menu and never reaches the game; A (South)
        // gives the arcade START while the game wants one from that player
        // (StatusStartRoute, read from guest RAM by the host).
        const uint32_t status=game_status.load(std::memory_order_relaxed);
        const bool remap=settings.start_opens_pause&&!settings_only;
        // [player camera] (scene_render/player_camera.h) the right stick zooms and slides the view: host only, never a game
        // input. The lowest-numbered human in play controls the shared view.
        const bool own_cameras=split_mode.load(std::memory_order_relaxed)||party_view;
        int cam_shared=0;
        const unsigned humans=((status&Platform::StatusInPlay)>>4)&~unsigned(ai_seats.load(std::memory_order_relaxed));
        if((status&Platform::StatusValid)&&humans)cam_shared=__builtin_ctz(humans);
        float cam_x[4]={},cam_y[4]={};
        const bool host_controls=(focused||input_without_focus)&&!release_latch&&!settings_only&&
            !(menu&&menu->is_open())&&!front.active()&&!screen;
        // Companion orders (LT/RT, R/T): offline play only, a party has no companions to call.
        const bool view_live=host_controls&&(status&Platform::StatusValid)&&!movies->active()&&
            !front.transition_active()&&!journey_transition.active()&&!loading_text::visible();
        const bool rally_live=view_live&&!party_view;
        const unsigned joined=(select_players.load(std::memory_order_relaxed)>>16)&15u;
        const unsigned local=party_view ? gdl::scene_render::split::g_view_mask.load() : 15u;
        const unsigned seats=fp::eligible(humans,joined&~unsigned(ai_seats.load(std::memory_order_relaxed)),own_cameras,local);
        // F10's stock settings have no scene renderer. The player's own decide whether the choice stays.
        const bool playing=((stock_view?stock_mine:settings).scene_source||split_mode.load())&&presenter&&
            (status&Platform::StatusGameRunning);
        const bool session=playing&&!stock_view;
        const bool eligible=session&&hero_roster::game_state()==0x400Fu;
        // Keep the choice across scripted cameras and temporary inactive
        // states. The scene driver only activates an actual gameplay view.
        const unsigned joined_humans=joined&~unsigned(ai_seats.load(std::memory_order_relaxed));
        view_mask &= playing ? fp::eligible(humans|joined_humans,joined_humans,own_cameras,local) : 0u;
        fp::paused.store(!host_controls||movies->active(),std::memory_order_relaxed);
        fp::sensitivity.store(settings.look_sensitivity*.01f,std::memory_order_relaxed);
        fp::vertical_sensitivity.store(settings.look_vertical_sensitivity*.01f,std::memory_order_relaxed);
        fp::deadzone.store(settings.look_deadzone*.01f,std::memory_order_relaxed);
        fp::fov.store(settings.first_person_fov,std::memory_order_relaxed);
        for(unsigned p=0;p<4;++p) {
            auto &s=raw_input[p];s={};
            auto *d=device(assigned[p]);SDL_Gamepad *pad=d?d->pad:nullptr;s.connected=pad!=nullptr;
            const int seat=online_seat(int(p));
            const bool seated=seat>=0&&seat<4;
            const unsigned guest_player=seated?unsigned(seat):0u;
            const unsigned c=cfg_route[p];   // whose controls: a player who changed slot keeps their own
            const bool route=seated&&remap&&(status&Platform::StatusValid)&&((status>>guest_player)&1u);
            const bool south=pad&&SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_SOUTH);
            const bool view_button=pad&&SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_DPAD_UP);
            const bool west=pad&&SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_WEST);
            const int lt=pad?SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFT_TRIGGER):0;
            const int rt=pad?SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER):0;
            const unsigned bit=seated ? 1u<<guest_player : 0u;
            const bool can_view=eligible&&pad&&rally_bindings.view_shortcut[c]&&(seats&bit&fp::available.load());
            // Keep D-pad Up consumed through release even if another player joins mid-press.
            view_reserved[p]=can_view||(view_button&&view_reserved[p]);
            if(can_view&&view_live&&view_button&&!view_held[p])view_mask^=bit;
            if(!pad||!rally_bindings.view_shortcut[c])view_mask&=~bit;
            view_held[p]=view_button;
            const bool viewing=can_view&&(view_mask&bit);
            const bool first=viewing&&rally_bindings.first_layout[c];
            if(party_view && viewing && (fp::active.load()&bit))
                s.eye_heading=fp::encode_heading(fp::views[guest_player].yaw.load());
            if(first!=fp_mapped[p]){
                fp_mapped[p]=first;
                rally[p].regroup.trigger_edge=rally[p].send.trigger_edge=-1;
                rally[p].regroup.trigger_down=first?west:lt>10000;
                rally[p].send.trigger_down=first?south:rt>10000;
            }
            if(!south)south_latch[p]=false;else if(route)south_latch[p]=true;
            // Resolve ordinary button names on Apply. Triggers and stick clicks still use
            // the shared thresholds and menu chord timing in gameplay_binding.
            const auto held_action=[&](unsigned a) {
                const auto [key,button]=keys[c][a];
                if(key!=SDL_SCANCODE_UNKNOWN&&int(key)<keycount&&keyboard[key])return true;
                if(!pad)return false;
                if(first){
                    if(a==4)return rt>9500;
                    if(a==5)return SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_EAST);
                    if(a==6)return lt>9500;
                    if(button==SDL_GAMEPAD_BUTTON_SOUTH||button==SDL_GAMEPAD_BUTTON_WEST||
                       button==SDL_GAMEPAD_BUTTON_EAST||settings.gamepad_bindings[c][a]=="left_trigger"||
                       settings.gamepad_bindings[c][a]=="right_trigger")return false;
                }
                if(view_reserved[p]&&button==SDL_GAMEPAD_BUTTON_DPAD_UP)return false;
                if(button==SDL_GAMEPAD_BUTTON_SOUTH)return south&&(a==9||!south_latch[p]);
                if(button==SDL_GAMEPAD_BUTTON_START&&remap&&a!=9)return false;
                if(button==SDL_GAMEPAD_BUTTON_INVALID||button==SDL_GAMEPAD_BUTTON_LEFT_STICK||button==SDL_GAMEPAD_BUTTON_RIGHT_STICK)
                    return gameplay_binding(d,settings.gamepad_bindings[c][a]);
                return SDL_GetGamepadButton(pad,button);
            };
            for(unsigned a=0;a<9;++a)if(held_action(a))s.buttons|=1u<<a;
            // Start of a player who is not in the game joins (docs/save_game.md); in the game it is the pause menu.
            // On an AI companion's controller, Start takes over the hero instead of opening pause.
            if(route&&(south||(pad&&SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_START)&&!start_pauses(int(p)))))s.buttons|=Start;
            else if(seated&&host_controls&&(ai_seats.load(std::memory_order_relaxed)&(1u<<guest_player))&&
                    pad&&SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_START))s.buttons|=Start;
            // Buy health with gold (action 9, host only: never a game input): this player's bound key or controller
            // button, default H / Keypad 4 and Y. One buy per press, for a player who is alive in a level.
            {
                const bool held=held_action(9);
                if(seated&&!(ai_seats.load(std::memory_order_relaxed)&(1u<<guest_player))&&
                   held&&!buy_held[p]&&host_controls&&front_action==FrontEndAction::None&&
                   (status&Platform::StatusValid)&&((status>>(4+guest_player))&1u)){front.set_player(int(guest_player));front_action=FrontEndAction::BuyHealth;}
                buy_held[p]=held;
            }
            // The controls follow the local profile. Only a playing human may issue orders.
            const auto key_down=[&](SDL_Scancode key){
                return key!=SDL_SCANCODE_UNKNOWN&&int(key)<keycount&&keyboard[key];
            };
            const int caller=rally_live&&seated&&(humans&(1u<<guest_player))?seat:-1;
            rally[p].sample(s,caller,
                {key_down(RallyBindings::codes[c]),focused&&rally_bindings.keys[c],first?(west?32767:0):lt,first||(pad&&rally_bindings.triggers[c])},
                {key_down(RallyBindings::send_codes[c]),focused&&rally_bindings.send_keys[c],first?(south?32767:0):rt,first?!route&&!south_latch[p]:pad&&rally_bindings.send_triggers[c]});
            s.digital_buttons=s.buttons;
            // select3d: the right stick turns this player's 3D hero on the select screen (host-only, never the game's input)
            const float right_x=pad&&host_controls?float(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHTX))/32767.0f:0.0f;
            select3d::set_turn(seat,right_x);
            if(seated&&pad&&host_controls&&(own_cameras||seat==cam_shared)) {
                cam_x[guest_player]=right_x;
                cam_y[guest_player]=float(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHTY))/32767.0f;
            }
            if(pad) {
                s.x=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTX);s.y=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTY);
                // Stick sensitivity (pN_stick_sensitivity): 1.0 is the controller's own travel.
                if(const float k=settings.stick_sensitivity[c];k!=1.0f){
                    s.x=int16_t(std::clamp(float(s.x)*k,-32768.0f,32767.0f));s.y=int16_t(std::clamp(float(s.y)*k,-32768.0f,32767.0f));
                }
                const int deadzone=settings.analog_deadzone[c];
                if(s.x<-deadzone)s.buttons|=Left;
                if(s.x>deadzone)s.buttons|=Right;
                if(s.y<-deadzone)s.buttons|=Up;
                if(s.y>deadzone)s.buttons|=Down;
            }
        }
        fp::split_required.store(own_cameras && (seats & (seats-1)));
        fp::requested.store(session?view_mask:0u);
        gdl::scene_render::camrig::g_shared_player.store(cam_shared,std::memory_order_relaxed);
        for(int k=0;k<4;++k){gdl::scene_render::camrig::g_stick_x[k].store(cam_x[k],std::memory_order_relaxed);gdl::scene_render::camrig::g_stick_y[k].store(cam_y[k],std::memory_order_relaxed);}
        if(slot_move.from>=0)for(int p:{slot_move.from,slot_move.to}) {
            auto &s=raw_input[size_t(p)];const bool connected=s.connected;s={};s.connected=connected;
        }
        if(release_latch&&gameplay_neutral())release_latch=false;
        if(nav_release_latch&&navigation_released())nav_release_latch=false;
        keyboard_releases.erase(std::remove_if(keyboard_releases.begin(),keyboard_releases.end(),[&](SDL_Scancode key){return int(key)>=keycount||!keyboard[key];}),keyboard_releases.end());
        operator_held=0;
        if(!(menu&&menu->is_open())&&!front.active()&&!screen)for(unsigned n=0;n<OperatorSwitchCount;++n) {
            if(operator_names[n]!=settings.operator_keys[n]) {   // an unresolved name stays unresolved: looked up once per change, not per frame
                operator_names[n]=settings.operator_keys[n];
                operator_codes[n]=operator_names[n].empty()?SDL_SCANCODE_UNKNOWN:SDL_GetScancodeFromName(operator_names[n].c_str());
            }
            if(focused&&keyboard&&operator_codes[n]!=SDL_SCANCODE_UNKNOWN&&int(operator_codes[n])<keycount&&keyboard[operator_codes[n]])operator_held|=1u<<n;
            const auto &token=settings.operator_pad[n];
            if(token.empty()||!(focused||input_without_focus))continue;
            for(const auto &d:devices)if(gameplay_binding(&d,token))operator_held|=1u<<n;
        }
        if(operator_pulse_until&&!(menu&&menu->is_open())&&!front.active()&&!screen) {
            // Behind the title the game may still be booting (about 12 s): it reads no switches then, so the press starts after it.
            const uint32_t status=game_status.load(std::memory_order_relaxed);
            if(!(status&Platform::StatusValid)||(status&Platform::StatusBooting))operator_pulse_until=SDL_GetTicks()+1500;
            else if(SDL_GetTicks()<operator_pulse_until)operator_held|=1u<<OperatorTest;
            else operator_pulse_until=0;
        }
        input=raw_input;
        if((!focused&&!input_without_focus)||release_latch||(menu&&menu->is_open())||front.active()||screen)for(auto &s:input){const bool connected=s.connected;s={};s.connected=connected;}
    }
    unsigned presentation_cap() const {
        // Headless (SDL offscreen driver: nothing is ever seen): an uncapped software clear+present here spun a whole core
        // (SDL_FillSurfaceRect ~5000/s), slowing the simulation in every headless measurement (benchmark 2026-12-05).
        static const bool unseen=[]{const char* d=SDL_GetCurrentVideoDriver();return d&&std::string_view(d)=="offscreen";}();
        // Menu navigation stays responsive even with a very low gameplay cap.
        const bool menu_shown=(menu&&menu->is_open())||front.active();
        const unsigned cap=menu_shown?60u:settings.render_cap;
        if(unseen)return cap==0||cap>60u?60u:cap;
        return sdl_vsync_paces(cap)?0u:cap;
    }
    // SDL renderer (Linux, and Windows after a presenter failure) with working VSync: a software cap at or above
    // the display rate only beats against the blocking present. A 60 cap on a 60.05 Hz display skipped one refresh
    // every ~20 s and a 59.95 Hz one drifted the hand-over phase through each refresh (a doubled, then a dropped
    // frame); every new game frame now goes out at the next refresh. Caps below the refresh rate keep the clock.
    bool sdl_vsync_paces(unsigned cap) const {
        if(presenter||!renderer||!settings.vsync||!sdl_vsync_on||sdl_vsync_unreliable)return false;
        float hz=0.f;
        if(const SDL_DisplayMode *mode=SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)))hz=mode->refresh_rate;
        if(!(hz>1.f))hz=60.f;   // unknown refresh (some Wayland compositors): VSync still blocks at the real rate
        return cap==0||float(cap)>=hz-1.5f;
    }
    // VSync that never blocks (some drivers accept the interval and ignore it, a minimised Wayland window...) must
    // not spin the main thread: 30 presents in a row under 2 ms each put the software cap back for this session.
    bool sdl_vsync_on=false,sdl_vsync_unreliable=false;
    unsigned sdl_fast_presents=0;
    void query_sdl_vsync() {
        int interval=0;
        sdl_vsync_on=renderer&&SDL_GetRenderVSync(renderer,&interval)&&interval!=0;
        sdl_fast_presents=0;
    }
    void note_sdl_present(std::chrono::steady_clock::duration took) {
        if(!sdl_vsync_on||sdl_vsync_unreliable)return;
        if(took<std::chrono::milliseconds(2)) {
            if(++sdl_fast_presents>=30) {
                sdl_vsync_unreliable=true;
                std::fprintf(stderr,"SDL VSync does not block on this display; presentation uses the frame-rate cap instead\n");
            }
        }else sdl_fast_presents=0;
    }
    // Presenter mode: how often the main thread hands a frame over / ticks the
    // UI. The presenter thread applies vsync and the render cap itself.
    static constexpr unsigned presenter_tick_rate=500;
    void invalidate_guest_texture() {
        uploaded_frame.reset();
        if(texture)SDL_DestroyTexture(texture);
        texture=nullptr;texture_width=texture_height=0;
        presentation_clock.reset();
    }
    void upload_sdl_image(const void *pixels,int width,int height,int pitch) {
        // Invalidate first, but keep the old storage alive if the raw input aliases it.
        const auto previous=std::move(uploaded_frame);
        try {
            if(!texture||width!=texture_width||height!=texture_height) {
                if(texture)SDL_DestroyTexture(texture);
                texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,width,height);
                if(!texture)throw std::runtime_error(SDL_GetError());
                texture_width=width;texture_height=height;
                check(SDL_SetTextureScaleMode(texture,(settings.integer_scaling||settings.scaling_filter=="nearest")?SDL_SCALEMODE_NEAREST:SDL_SCALEMODE_LINEAR),"scaling filter");
            }
            const auto processed=effects.process(pixels,width,height,pitch,settings);
            check(SDL_UpdateTexture(texture,nullptr,processed,effects.output_pitch()),"frame upload");
            ++presentation_stats.texture_uploads;
        }catch(...) {
            invalidate_guest_texture();
            throw;
        }
    }
    void io_gamepad_nav(bool on) {
        auto &io=ImGui::GetIO();
        if(backend_gamepads_blocked){ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);backend_gamepads_blocked=false;}
        if(on)io.ConfigFlags|=ImGuiConfigFlags_NavEnableGamepad|ImGuiConfigFlags_NavEnableKeyboard;
    }
    // Runs one ImGui frame (menu, or performance / focus overlays) up to
    // ImGui::Render(). Returns false when there is nothing to draw.
    // Starts an ImGui frame; the HD movie frame (if one plays) goes into the background draw list, under every window.
    void new_frame(bool sdl_renderer) {
        if(sdl_renderer)ImGui_ImplSDLRenderer3_NewFrame();
        if(!menu_theme::hud_font_atlas().valid)menu_theme::ensure_loaded(pc_menu_host_info().disk_image);
        ImGui_ImplSDL3_NewFrame();ImGui::NewFrame();
        movies->draw(settings.integer_scaling);
        draw_multiplayer_toasts();
        draw_quality_plaque();
    }
    // Online every player has their own camera (runtime/splitscreen.h party_*, docs/multiplayer.md): while a party runs
    // the scene renderer draws this PC's own seats (split_signal.h g_view_mask), whatever the renderer settings say.
    bool party_view=false;
    void sync_party_view() {
        const auto *m=shared_multiplayer();
        const bool party=m&&(m->active()||m->launched()||m->synchronizing());
        gdl::scene_render::split::g_view_mask.store(party?m->local_player_mask()&0xFu:0u,std::memory_order_relaxed);
        if(party==party_view)return;
        view_mask=0;
        fp::requested.store(0);
        party_view=party;
        if(party) {
            split_off_request.store(false);
            if(split_mode.exchange(true))return;
            if(stock_view){toggle_stock_view();return;}   // back to the player's settings (re-applied with the scene renderer)
            if(presenter)apply_presentation_stages(settings);
        } else if(split_mode.exchange(false)&&presenter)apply_presentation_stages(settings);
    }
    bool draw_ui(bool sdl_renderer) {
        sync_party_view();
        const unsigned aiming=sdl_renderer?0u:visible_reticles();
        last_reticles=aiming;
        if(split_off_request.exchange(false)&&split_mode.exchange(false)&&presenter)apply_presentation_stages(settings);
        ImGui::SetCurrentContext(imgui);
        bool drawn=false;
        const bool movie=movies->active();
        const uint32_t guest_state=hero_roster::game_state();
        gdl::gpu::picture::hold_supported.store(!sdl_renderer&&presenter!=nullptr,std::memory_order_relaxed);
        // Advance once per UI tick. The presenter path has already done this in presenter_tick.
        const float jt_alpha=!sdl_renderer?journey_transition.alpha:journey_transition.update(
            std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
            guest_state,
            !stock_view&&!(menu&&menu->is_open())&&!front.active()&&!front.transition_active()&&!screen&&!movie);
        const uint64_t hud_now=SDL_GetTicks();
        if(companion_cue.active(hud_now)) {
            // A boss finish can carry into the tally. Never replay an old call after a menu or camera transition.
            const bool tally=companion_cue.victory&&guest_state==0x4011u;
            if((guest_state!=0x400Fu&&!tally)||party_view||stock_view||movie||screen||front.active()||front.transition_active()||
               (menu&&menu->is_open())||(!focused&&!input_without_focus)||journey_transition.active()||loading_text::visible())
                companion_cue={};
            else companion_cue.seats&=ai_seats.load(std::memory_order_relaxed);
        }
        if(screen) {
            io_gamepad_nav(true);
            new_frame(sdl_renderer);
            screen->draw(settings.ui_scale);if(diagnostics.on())diagnostics.draw(diagnostic_session());
            ImGui::Render();drawn=true;
            if(screen->done()){
                // The backend polls held buttons even after the screen
                // consumed Back or Recruit. Don't activate the row below.
                if(menu && menu->is_open())latch_menu_controls();
                screen.reset();release_latch=true;auto &io=ImGui::GetIO();io.ClearEventsQueue();io.ClearInputKeys();
            }
        }else if(menu&&menu->is_open()) {
            auto &io=ImGui::GetIO();
            const bool block_gamepads=menu->capturing()||nav_release_latch;
            if(block_gamepads!=backend_gamepads_blocked) {
                ImGui_ImplSDL3_SetGamepadMode(block_gamepads?ImGui_ImplSDL3_GamepadMode_Manual:ImGui_ImplSDL3_GamepadMode_AutoAll);
                backend_gamepads_blocked=block_gamepads;
                if(block_gamepads)for(int key=ImGuiKey_GamepadStart;key<=ImGuiKey_GamepadRStickDown;++key)io.AddKeyEvent(static_cast<ImGuiKey>(key),false);
            }
            if(block_gamepads)io.ConfigFlags&=~ImGuiConfigFlags_NavEnableGamepad;
            else io.ConfigFlags|=ImGuiConfigFlags_NavEnableGamepad;
            new_frame(sdl_renderer);
            int bg_keep=0;
            if(!stock_view && hero_overlay::select_wanted()) {
                const bool side_bands=select_side_bands();
                const unsigned ai_mask=ai_seats.load(std::memory_order_relaxed);
                select3d::draw(settings,side_bands,true,hero_overlay::select_plaque_mask(settings.ui_scale,side_bands,ai_mask));
                bg_keep=ImGui::GetBackgroundDrawList()->VtxBuffer.Size;
            }
            menu->draw();ImGui::Render();fade_menu_draw_data(bg_keep);drawn=true;
            if(!menu->is_open())finish_menu_close();
        }else if(front.active()||front.transition_active()){
            const bool selecting=guest_state==0x400A && settings.scene_source;
            if(sdl_renderer && !stock_view && (guest_state==0 || (guest_state>=0x8000 && guest_state<=0x8009))) {
                uint32_t pw=0,ph=0;window_pixels(pw,ph,settings.window_mode=="borderless");
                select3d::prepare(settings,overlay_side_bands(),start_class,int(pw),int(ph));
            }
            new_frame(sdl_renderer);
            // Build the live slots under the curtain before the first reveal.
            // The guest enters select before publishing the first player.
            const bool side_bands=select_side_bands();
            const unsigned ai_mask=ai_seats.load(std::memory_order_relaxed);
            const bool hero_shown=hero_overlay::select_wanted();
            const bool select_on=!stock_view && hero_shown;
            const uint32_t packed_select=select_players.load(std::memory_order_relaxed);
            // GameRunning can arrive while the roster still shows attract. A
            // profile start must see a selectable hero before revealing it.
            // Manual arcade starts still need to see the entry prompts.
            const bool profile_start=front.awaiting_start_picture() && profile_play::seated(0);
            bool initials_entry=false;
            for(unsigned p=0;p<4;++p){const unsigned st=(packed_select>>(4u*p))&15u;if(st==2u||st==3u)initials_entry=true;}
            const bool models_ready=hero_shown
                ? stock_view || !settings.scene_source || select3d::draw(settings,side_bands,true,
                    hero_overlay::select_plaque_mask(settings.ui_scale,side_bands,ai_mask))
                : !profile_start && (!selecting || stock_view || initials_entry);
            if(front.awaiting_start_picture()) {   // what a start's black waits for: the game's own hero, then his picture
                if(hero_shown&&!start_hero_logged)std::printf("Front end: a hero is on the character select\n");
                if(hero_shown&&models_ready&&!start_model_logged)std::printf("Front end: the hero's picture is ready\n");
                start_hero_logged=start_hero_logged||hero_shown;start_model_logged=start_model_logged||(hero_shown&&models_ready);
            } else start_hero_logged=start_model_logged=false;
            if(!front.active() && front.transition_active() && select_on) {
                float phase_p=1.0f;
                const std::string phase=front.transition_phase(&phase_p);
                if(phase!="start_hold" && phase!="boot_black") {
                    ImDrawList *fg=ImGui::GetForegroundDrawList();
                    const int fg_first=fg->VtxBuffer.Size;
                    hero_overlay::draw_select(settings.ui_scale,side_bands,slot_prompts(),ai_mask);
                    if(phase=="start_lift") {
                        const float k=phase_p*phase_p*(3.0f-2.0f*phase_p);
                        for(int i=fg_first;i<fg->VtxBuffer.Size;++i) {
                            ImU32 &col=fg->VtxBuffer[i].col;
                            col=(col&~IM_COL32_A_MASK)|(ImU32(float(col>>IM_COL32_A_SHIFT)*k+0.5f)<<IM_COL32_A_SHIFT);
                        }
                    }
                }
            }
            front.set_game_ready((game_status.load(std::memory_order_relaxed)&Platform::StatusAttractReady)!=0);
            front.draw(settings.ui_scale,models_ready);
            if(diagnostics.on())diagnostics.draw(diagnostic_session());
            ImGui::Render();drawn=true;
        }else if(aiming||jt_alpha>0.002f||loading_text::visible()||settings.show_performance||diagnostics.on()||(!focused&&!input_without_focus)||!multiplayer_toasts.empty()||!achievement_queue.empty()||
                 health_hint::wanted(hud_now)||companion_cue.active(hud_now)||split_hud::wanted()||(!stock_view&&hero_overlay::select_wanted())||quality_plaque_active()){
            const auto now=std::chrono::steady_clock::now();
            const double dt=std::chrono::duration<double>(now-metrics_time).count();
            if(dt>=.5){
                const uint64_t cycles=simulation_cycles.load(std::memory_order_relaxed);
                display_fps=double(presentation_stats.presentations-metrics_presentations)/dt;
                source_fps=double(source_sequence>=metrics_source?source_sequence-metrics_source:0)/dt;
                game_speed=double(cycles>=metrics_cycles?cycles-metrics_cycles:0)/250000000.0/dt*100.0;
                metrics_presentations=presentation_stats.presentations;metrics_source=source_sequence;metrics_cycles=cycles;metrics_time=now;
            }
            new_frame(sdl_renderer);
            if(aiming){
                const ImVec2 size=ImGui::GetIO().DisplaySize;
                auto* draw=ImGui::GetForegroundDrawList();
                const int alpha=int(2.55f*settings.hud_opacity+.5f);
                if(!aim_texture){
                    aim_texture=IM_NEW(ImTextureData)();
                    aim_texture->Create(ImTextureFormat_RGBA32,64,64);
                    std::memcpy(aim_texture->Pixels,fp::reticle,sizeof fp::reticle);
                    ImGui::RegisterUserTexture(aim_texture);
                }
                for(int k=0;k<4;++k)if(aiming&(1u<<k)){
                    const auto [x,y,width,height]=fp::spot(fp::views[k],size.x,size.y,
                        gdl::scene_render::split::g_picture_aspect.load(std::memory_order_relaxed));
                    const float r=std::round(std::clamp(height*.019f,11.f,36.f));
                    if(2*r>height || 2*r>width)continue;
                    // snapshot_overlay uploads new textures before resolving draw commands.
                    draw->AddImage(aim_texture->GetTexRef(),{x-r,y-r},{x+r,y+r},{0,0},{1,1},IM_COL32(255,255,255,alpha));
                    draw->AddCircleFilled({x,y},2.f,IM_COL32(34,11,4,alpha));
                    draw->AddCircleFilled({x,y},1.f,IM_COL32(255,241,182,alpha));
                }
            }
            if(companion_cue.active(hud_now)) {
                const auto *vp=ImGui::GetMainViewport();
                companion_cue.draw(ImGui::GetForegroundDrawList(),vp->WorkPos,vp->WorkSize,settings.hud_opacity,hud_now);
            }
            // Character select: hero panels beside the arcade's picture (display only, no input).
            if(!stock_view && hero_overlay::select_wanted()) {
                const bool side_bands=select_side_bands();
                const unsigned ai_mask=ai_seats.load(std::memory_order_relaxed);
                select3d::draw(settings,side_bands,false,hero_overlay::select_plaque_mask(settings.ui_scale,side_bands,ai_mask));   // select3d hook: 3D heroes under the panels
                hero_overlay::draw_select(settings.ui_scale,side_bands,slot_prompts(),ai_mask);
            }
            if(jt_alpha>0.002f) {
                const ImVec2 display=ImGui::GetIO().DisplaySize;
                if(display.x>0&&display.y>0) {
                    const int a=std::clamp(int(std::lround(jt_alpha*255.0f)),0,255);
                    if(journey_transition.held()) {
                        // The held picture drifts 3.5% towards the viewer and dims a touch while the game loads,
                        // then dissolves into the new screen.
                        const float k=journey_transition.drift(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
                        const float inset=0.5f*(1.0f-1.0f/(1.0f+0.035f*k));
                        const int v=int(std::lround(255.0f*(1.0f-0.10f*k)));
                        ImGui::GetForegroundDrawList()->AddImage(ImTextureID(gdl::gpu::picture::hold_texture_id),ImVec2(0,0),display,
                                                                 ImVec2(inset,inset),ImVec2(1.0f-inset,1.0f-inset),IM_COL32(v,v,v,a));
                    }else ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0,0),display,IM_COL32(0,0,0,a));
                }
            }
            // The boot's "Loading..." (ui/loading_text.h) finishing its fade-out if the title left early; never shown here.
            loading_text::draw(ImGui::GetIO().DisplaySize,settings.ui_scale,false);
            if(diagnostics.on())diagnostics.draw(diagnostic_session());
            else if(settings.show_performance) {
                ImGui::SetNextWindowPos(ImVec2(12,12));ImGui::SetNextWindowBgAlpha(.78f);
                if(ImGui::Begin("Performance##gdl-overlay",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoInputs)){
                    ImGui::Text("Presentation  %.1f FPS",display_fps);
                    ImGui::Text("Game scanouts %.1f /s",source_fps);
                    ImGui::Text("Game speed    %.1f%%",game_speed);
                }
                ImGui::End();
            }
            if(!focused&&!input_without_focus) {
                // Keyboard and controller input are off without focus. Say so in
                // the picture: fullscreen and borderless windows have no title bar.
                const ImGuiViewport *view=ImGui::GetMainViewport();
                ImGui::SetNextWindowPos(ImVec2(view->WorkPos.x+view->WorkSize.x*.5f,view->WorkPos.y+view->WorkSize.y-24.0f),ImGuiCond_Always,ImVec2(.5f,1.0f));
                ImGui::SetNextWindowBgAlpha(.85f);
                if(ImGui::Begin("Focus##gdl-overlay",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoInputs))
                    ImGui::TextUnformatted("Controls are off: another window is active. Click this window to play.");
                ImGui::End();
            }
            ImGui::Render();drawn=true;
        }else if(movie){
            new_frame(sdl_renderer);
            if(diagnostics.on())diagnostics.draw(diagnostic_session());
            ImGui::Render();drawn=true;
        }
        if(const std::string shot=movies->capture_due();!shot.empty())capture_path=shot;
        return drawn;
    }
    // Diagnostic picture of the window (request_capture): binary PPM.
    void save_capture() {
        const std::string path=std::move(capture_path);capture_path.clear();
        SDL_Surface *shot=SDL_RenderReadPixels(renderer,nullptr);
        SDL_Surface *rgb=shot?SDL_ConvertSurface(shot,SDL_PIXELFORMAT_RGB24):nullptr;
        bool saved=false;
        if(rgb&&SDL_LockSurface(rgb)) {
            if(FILE *out=std::fopen(path.c_str(),"wb")) {
                std::fprintf(out,"P6\n%d %d\n255\n",rgb->w,rgb->h);
                saved=true;
                for(int y=0;y<rgb->h;++y)saved=saved&&std::fwrite(static_cast<const uint8_t*>(rgb->pixels)+size_t(y)*rgb->pitch,1,size_t(rgb->w)*3,out)==size_t(rgb->w)*3;
                saved=std::fclose(out)==0&&saved;
            }
            SDL_UnlockSurface(rgb);
        }
        if(rgb)SDL_DestroySurface(rgb);
        if(shot)SDL_DestroySurface(shot);
        std::cout<<"UI capture "<<path<<": "<<(saved?"saved":"failed")<<std::endl;
    }
    void render() {
        if(presenter) {
            if(!capture_path.empty()) {
                const std::string path=std::move(capture_path);capture_path.clear();
                std::cout<<"UI capture "<<path<<": "<<(presenter->capture_back_buffer(path)?"saved":"failed")<<std::endl;
            }
            // The presenter thread presents; this thread only ticks the UI.
            hud_overlay::presenting.store(false,std::memory_order_relaxed);
            presentation_clock.begin_frame(std::chrono::steady_clock::now(),presenter_tick_rate);
            presenter_tick();
            return;
        }
        // Reserve the next presentation at frame START. SDL_RenderPresent may
        // block on VSync; its elapsed time already counts toward the cap.
        const auto frame_start=std::chrono::steady_clock::now();
        presentation_clock.begin_frame(frame_start,presentation_cap());
#if defined(__linux__)
        repeat_clock.begin_frame(frame_start,60);
#endif
        ImGui::SetCurrentContext(imgui);
        check(SDL_SetRenderDrawColor(renderer,0,0,0,255),"clear color");
        check(SDL_RenderClear(renderer),"clear");
        if(texture) {
            int out_w=0,out_h=0;check(SDL_GetRenderOutputSize(renderer,&out_w,&out_h),"output size");
            const auto fit=presentation_rect(out_w,out_h,texture_width,texture_height,settings);
            SDL_FRect destination{fit.x,fit.y,fit.width,fit.height};
            check(SDL_RenderTexture(renderer,texture,nullptr,&destination),"frame draw");
            // HD HUD textures over the arcade picture (runtime/hud_overlay.h): not in the stock arcade view.
            hud_overlay::presenting.store(!stock_view,std::memory_order_relaxed);
            if(!stock_view&&hud_overlay::draw_hook)hud_overlay::draw_hook(renderer,fit.x,fit.y,fit.width,fit.height,texture_width,texture_height);
        } else hud_overlay::presenting.store(false,std::memory_order_relaxed);
        if(draw_ui(true))ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),renderer);
        // GDL_SDL_SHOTS=PREFIX,EVERY,COUNT (diagnostic, headless checks of the SDL presenter): every EVERY-th presented
        // frame is saved as PREFIX<n>.ppm, COUNT pictures in all.
        if(static const char *shots=std::getenv("GDL_SDL_SHOTS");shots&&*shots&&capture_path.empty()) {
            static std::string prefix;static unsigned every=0,count=0,frames=0,taken=0;
            if(!every){const std::string s(shots);const auto a=s.find(','),b=s.find(',',a==std::string::npos?a:a+1);
                prefix=s.substr(0,a);every=a==std::string::npos?60u:std::max(1u,unsigned(std::atoi(s.c_str()+a+1)));
                count=b==std::string::npos?10u:unsigned(std::atoi(s.c_str()+b+1));}
            if(taken<count&&++frames%every==0)capture_path=prefix+std::to_string(taken++)+".ppm";
        }
        if(!capture_path.empty())save_capture();
        const auto present_start=std::chrono::steady_clock::now();
        check(SDL_RenderPresent(renderer),"frame present");
        note_sdl_present(std::chrono::steady_clock::now()-present_start);
        if(perf::on())perf::hub().present(perf::now_seconds());
        ++presentation_stats.presentations;
    }
};
// GDL_BOOT_PROBE (tools/boot/measure_boot_phases.py): time spent in each start-up step of the platform layer.
static void probe_mark(const char *name){
    static const bool on=[]{const char *v=std::getenv("GDL_BOOT_PROBE");return v&&*v&&std::string(v)!="0";}();
    if(!on)return;
    static auto last=std::chrono::steady_clock::now();const auto now=std::chrono::steady_clock::now();
    std::printf("Timing: platform %s +%lld ms\n",name,(long long)std::chrono::duration_cast<std::chrono::milliseconds>(now-last).count());std::fflush(stdout);last=now;
}
Platform::Platform(const PcSettings &settings,SaveSettings save,bool settings_only,bool wait_for_frame):impl(std::make_unique<Impl>()) {
    probe_mark("begin");
    settings.validate();impl->settings=settings;Impl::repair_keys(impl->settings);impl->active_joystick_mode=settings.joystick_mode;impl->desired_gain.store(std::pow(std::clamp(settings.volume,0.0f,1.0f),1.5f));
    gdl::sound_engine_configure(settings.audio_sound_design=="enhanced"?Impl::sound_design_map():std::string());
    gdl::kill_sound_enabled.store(settings.audio_kill_sound=="on",std::memory_order_relaxed);
    impl->desired_render_options.store((settings.render_workers<<8)|settings.arcade_anisotropy());
    // Choose the packs before the first renderer takes its texture revision.
    // A change during compilation would discard that entire build.
    textures::select(settings.hd_world_textures=="enhanced");
    textures::select_characters(settings.character_models=="enhanced");
    textures::select_hud(settings.hd_hud_textures=="enhanced");
    // Initialize video first so the window and D3D12 presenter (which starts SceneRenderer pipeline
    // compilation on its worker thread) come up immediately, overlapping with the slower gamepad/audio
    // subsystem enumeration (WGI/DirectInput/HIDAPI/WASAPI) below.
    check(SDL_Init(SDL_INIT_VIDEO),"SDL video initialization");
    probe_mark("sdl_video");
    impl->keys=impl->compile_keys(impl->settings);
    impl->rally_bindings.resolve(settings);
    impl->wait_for_frame=wait_for_frame;
    impl->window=SDL_CreateWindow("Gauntlet Dark Legacy \xE2\x80\x94 native PC port",settings.width,settings.height,SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY|(wait_for_frame?SDL_WINDOW_HIDDEN:0));
    if(!impl->window)throw std::runtime_error(SDL_GetError());
#ifdef _WIN32
    const auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(impl->window),
        SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
    if(hwnd) {
        const auto module=GetModuleHandleW(nullptr);
        const auto icon_name=MAKEINTRESOURCEW(GDL_GAME_ICON);
        const auto large=LoadImageW(module,icon_name,IMAGE_ICON,0,0,LR_SHARED|LR_DEFAULTSIZE);
        const auto small=LoadImageW(module,icon_name,IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED);
        if(large)SendMessageW(hwnd,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(large));
        if(small)SendMessageW(hwnd,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(small));
    }
#else
    if(const char *base=SDL_GetBasePath()) {
        const std::string icon_path=std::string(base)+"GauntletDL.bmp";
        if(SDL_Surface *icon=SDL_LoadBMP(icon_path.c_str())) {
            SDL_SetWindowIcon(impl->window,icon);
            SDL_DestroySurface(icon);
        }
    }
#endif
    // A hidden window has no focus yet but has not lost it either: input stays live until the first focus event.
    impl->focused=wait_for_frame||(SDL_GetWindowFlags(impl->window)&SDL_WINDOW_INPUT_FOCUS)!=0;
    impl->focus_known=impl->focused&&!wait_for_frame;
    if(!impl->focus_known)SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    if(settings.window_mode!="windowed")impl->apply_window(settings);
    probe_mark("window");
    // Presentation: the Direct3D 12 presenter when it is linked (Windows), the
    // SDL renderer otherwise or with GDL_PRESENTER=sdl. A flip-model swap chain
    // and an SDL renderer cannot share one window, so it is one or the other.
    {
        const char *choice=std::getenv("GDL_PRESENTER");
        const gpu::PresenterApi *api=gpu::presenter_api.load();
        if(api&&!(choice&&std::string(choice)=="sdl")) {
            gpu::PresenterCreate create;
            create.hwnd=SDL_GetPointerProperty(SDL_GetWindowProperties(impl->window),SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr);
            impl->window_pixels(create.width,create.height,settings.window_mode=="borderless");
            create.options=Impl::present_options(settings);
            std::string error;
#ifdef _WIN32
            // Upscaler and CRT stages (GDL_UPSCALER, GDL_CRT): registered before the presenter starts.
            if(create.hwnd&&gpu::install_presenter_stages) {
                try{gpu::install_presenter_stages();}
                catch(const std::exception &e){std::fprintf(stderr,"Presenter stages unavailable (%s)\n",e.what());}
            }
#endif
#ifdef _WIN32
            // GDL_HEADLESS_PRESENTER=1 (diagnostic, --headless): the SDL offscreen window has no native handle, so give
            // the presenter a never-shown native window; GDL_PRESENT_CAPTURE then saves the real picture with the overlay.
            if(!create.hwnd&&std::getenv("GDL_HEADLESS_PRESENTER")) {
                create.hwnd=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,L"STATIC",L"GDL headless presenter",WS_POPUP,
                                            -32000,-32000,int(create.width),int(create.height),nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            }
#endif
            if(create.hwnd)impl->presenter=api->create(create,&error);
            if(!impl->presenter)std::fprintf(stderr,"Direct3D 12 presenter unavailable (%s); using the SDL renderer\n",error.empty()?"no window handle":error.c_str());
            else if(std::getenv("GDL_PRESENT_LOG")) {
                const auto d=impl->presenter->display();
                std::fprintf(stderr,"PRESENTER attached: %s on %s, %ux%u at %.0f Hz, HDR %s (capable %d), tearing %d, output %s%s%s, %s\n",d.adapter.c_str(),d.output.c_str(),d.width,d.height,d.refresh_hz,d.hdr_active?"on":"off",int(d.hdr_supported),int(d.tearing_supported),
                             d.output_mode.c_str(),d.output_note.empty()?"":" - ",d.output_note.empty()?"":d.output_note.c_str(),d.fullscreen.c_str());
            }
        }
        // GDL_PRESENT_CAPTURE="file.ppm@seconds;other.ppm@seconds": save the presented back buffer (diagnostic).
        if(const char *list=std::getenv("GDL_PRESENT_CAPTURE")) {
            std::stringstream entries(list);std::string entry;
            while(std::getline(entries,entry,';')) {
                const auto at=entry.rfind('@');
                if(at!=std::string::npos)impl->captures.push_back({entry.substr(0,at),std::strtod(entry.c_str()+at+1,nullptr)});
            }
        }
    }
    if(!impl->presenter){
        if(gpu::picture::scene_startup.load()==gpu::picture::SceneStartup::Preparing)
            gpu::picture::scene_startup.store(gpu::picture::SceneStartup::Failed);
        impl->create_sdl_renderer();
    }
    probe_mark("presenter");
    check(SDL_InitSubSystem(SDL_INIT_GAMEPAD|SDL_INIT_AUDIO),"SDL gamepad/audio initialization");
    probe_mark("sdl_init");
    IMGUI_CHECKVERSION();impl->imgui=ImGui::CreateContext();
    auto &io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard|ImGuiConfigFlags_NavEnableGamepad;
    if(!(impl->presenter?ImGui_ImplSDL3_InitForD3D(impl->window):ImGui_ImplSDL3_InitForSDLRenderer(impl->window,impl->renderer)))throw std::runtime_error("ImGui SDL3 initialization failed");
    impl->imgui_sdl=true;
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
    if(impl->presenter) {
        // The presenter thread draws snapshots of the draw data (Impl::snapshot_overlay).
        io.BackendRendererName="gdl_presenter_d3d12";
        io.BackendFlags|=ImGuiBackendFlags_RendererHasTextures|ImGuiBackendFlags_RendererHasVtxOffset;
    } else {
        if(!ImGui_ImplSDLRenderer3_Init(impl->renderer))throw std::runtime_error("ImGui renderer initialization failed");
        impl->imgui_renderer=true;
    }
    ui::set_dark(true);ui::load_fonts();ui::apply_style(settings.ui_scale);
    probe_mark("fonts");
    int count=0;SDL_JoystickID *ids=SDL_GetGamepads(&count);
    for(int i=0;i<count;++i)impl->add(ids[i]);
    SDL_free(ids);
    probe_mark("gamepads");
    PcMenuCallbacks callbacks;
    callbacks.apply=[this](const PcSettings &next){impl->apply(next);};
    callbacks.save=[save](const PcSettings &next){if(!save)throw std::runtime_error("Settings cannot be saved in this session.");save(next);};
    callbacks.close_label=settings_only?"Close":"Resume game";
    if(!settings_only)callbacks.companion_humans=[this]{return impl->companion_humans();};
    impl->settings_only=settings_only;
    callbacks.devices=[this] {
        std::vector<MenuGamepad> result;
        for(const auto &d:impl->devices) {
            MenuGamepad m;m.id=d.key;m.name=d.name;m.instance_id=d.id;
            for(unsigned p=0;p<4;++p)if(impl->assigned[p]==d.id)m.assigned_player=int(p);
            result.push_back(std::move(m));
        }
        return result;
    };
    callbacks.live_inputs=[this] {
        std::array<MenuInputSnapshot,4> result{};
        for(unsigned p=0;p<4;++p){const auto &s=impl->raw_input[p];result[p]={s.buttons,s.x,s.y,s.connected};}
        return result;
    };
    callbacks.display_capabilities=[this] {
        MenuDisplayCapabilities result;
        if(impl->presenter){const auto d=impl->presenter->display();result.hdr=d.hdr_supported;result.vrr=d.tearing_supported;result.hdr_known=true;}
        int count=0;
        if(SDL_DisplayMode **modes=SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(impl->window),&count)) {
            for(int i=0;i<count;++i)result.modes.push_back({modes[i]->w,modes[i]->h,modes[i]->refresh_rate});
            SDL_free(modes);
        }
        return result;
    };
    callbacks.technique_status=[](const std::string &name){return hardware_technique_status(name);};
    callbacks.host_action=[this](const std::string &action){impl->host_action(action);};
    callbacks.companion_bestiary=[this](unsigned seat,int id,std::function<void(int)> choose){
        if(seat>=4 || impl->screen || multiplayer_active() || multiplayer_launched() || multiplayer_synchronizing())return;
        impl->screen=std::make_shared<BestiaryScreen>(seat,id,std::move(choose),
            [this](UiSound s){impl->ui_sounds.play(s,impl->settings.volume);});
        impl->release_latch=true;
    };
    // Options menu performance readout: game sessions only (the live preview was removed 2026-11-29).
    if(!settings_only) {
        callbacks.performance=[this]{return impl->menu_performance();};
    }
    callbacks.audio_devices=[] {
        std::vector<std::string> names;int count=0;
        if(SDL_AudioDeviceID *ids=SDL_GetAudioPlaybackDevices(&count)) {
            for(int i=0;i<count;++i)if(const char *name=SDL_GetAudioDeviceName(ids[i]))names.emplace_back(name);
            SDL_free(ids);
        }
        return names;
    };
    impl->movies->load_pack(movies::enhanced_folder());
    impl->movies->set_enabled(settings.hd_movies=="enhanced");
    probe_mark("movies");
    set_prompt_style(settings.glyph_style);
    impl->desired_audio_device=settings.audio_device;
    impl->menu_callbacks=callbacks;
    // impl->settings, with the bad key names of a hand-edited file taken out (repair_keys): the menu's draft kept them,
    // and every Apply of any page was then refused ("Unknown keyboard binding").
    impl->menu=std::make_unique<PcMenu>(impl->settings,std::move(callbacks));
    probe_mark("menu");
    impl->render();
    probe_mark("render");
}
void Platform::wait_for_scene_renderer(){
    namespace pic=gpu::picture;
    if(pic::scene_startup.load()==pic::SceneStartup::Inactive)return;
    std::cout<<"Preparing the graphics cache for the current settings..."<<std::endl;
    // The presenter compiles and installs independently. Service window
    // messages without accepting player input in this hidden process.
    while(pic::scene_startup.load()==pic::SceneStartup::Preparing){
        if(!impl->presenter||!impl->presenter->healthy())throw std::runtime_error("Graphics presenter stopped during preparation");
        SDL_PumpEvents();
        SDL_Delay(16);
    }
    if(pic::scene_startup.load()!=pic::SceneStartup::Installed)throw std::runtime_error("Scene renderer preparation failed");
    std::cout<<"Graphics cache prepared"<<std::endl;
}
Platform::~Platform(){
    // The audio feeder reaches Impl through `impl`, which unique_ptr clears before ~Impl runs (libc++ reset): join it
    // first, or a feeder still starting up (a short-lived Platform) reads through a null pointer.
    if(impl)impl->stop_audio_feeder();
}
#ifdef _WIN32
// Diagnostic (r9_raytrace): GDL_TEST_APPLY_RT="SECONDS:LEVEL,..." sends the menu's Apply of ray_traced_lighting=LEVEL
// to the scene source at those host seconds after the first pump, as the options menu does, for headless checks of
// the live switch.
static void test_apply_rt() {
    static std::vector<std::pair<double,std::string>> plan;
    static bool parsed=false;
    static uint64_t t0=0;
    if(!parsed) {
        parsed=true;t0=SDL_GetTicks();
        if(const char *e=std::getenv("GDL_TEST_APPLY_RT")) {
            std::string list=e;size_t pos=0;
            while(pos<list.size()) {
                const size_t end=std::min(list.find(',',pos),list.size()),colon=list.find(':',pos);
                if(colon<end)plan.emplace_back(std::atof(list.substr(pos,colon-pos).c_str()),list.substr(colon+1,end-colon-1));
                pos=end+1;
            }
        }
    }
    if(plan.empty())return;
    const double now=(SDL_GetTicks()-t0)/1000.0;
    if(now<plan.front().first)return;
    const std::string level=plan.front().second;plan.erase(plan.begin());
    std::cout<<"TEST APPLY ray_traced_lighting="<<level<<" at "<<now<<" s"<<std::endl;
    if(gpu::scene_source_apply)gpu::scene_source_apply({{"GDL_SCENE_RT",level}});
}
#endif
#ifdef _WIN32
// The scene renderer's device check (gdl::rt::device_supported) is the only place that knows whether this card can trace
// rays. Once the scene source has made its first renderer, tell the menu, so that it greys the ray-tracing options with the
// reason. Polled from the UI thread until the answer is known; nothing is greyed before that.
static void report_ray_tracing_support() {
    static bool reported=false;
    if(reported||!gpu::scene_source_ray_tracing)return;
    std::string reason;
    int state=gpu::scene_source_ray_tracing(&reason);
    // With the scene renderer off (arcade renderer) nothing has asked yet: ask the presenter's device, so that the
    // ray-tracing rows are greyed before the player can switch one on.
    if(state<0&&gpu::presentation_technique_status)state=gpu::presentation_technique_status("ray_tracing",&reason);
    if(state<0)return;
    reported=true;
    set_pc_menu_ray_tracing(state==1,reason);
    if(state==0)std::cout<<"Ray tracing is not available: "<<reason<<std::endl;
}
#endif
// Every menu screen shows the prompts of the device used last (ui_layout::last_input), whichever screen saw it.
static void note_menu_input(const SDL_Event &event){
    namespace L=gdl::ui_layout;
    if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN||(event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION&&std::abs(int(event.gaxis.value))>16000)){
        const SDL_JoystickID id=event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN?event.gbutton.which:event.gaxis.which;
        menu_theme::Pad pad;
        switch(SDL_GetGamepadTypeForID(id)){
        case SDL_GAMEPAD_TYPE_PS3:case SDL_GAMEPAD_TYPE_PS4:case SDL_GAMEPAD_TYPE_PS5:pad=menu_theme::Pad::PlayStation;break;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:pad=menu_theme::Pad::Nintendo;break;
        default:pad=menu_theme::Pad::Xbox;break;
        }
        if(const int forced=gdl::prompt_style_override();forced>=0)pad=forced==1?menu_theme::Pad::PlayStation:forced==2?menu_theme::Pad::Nintendo:menu_theme::Pad::Xbox;
        L::note_gamepad(pad);
    }else if((event.type==SDL_EVENT_KEY_DOWN&&!event.key.repeat)||event.type==SDL_EVENT_MOUSE_BUTTON_DOWN||event.type==SDL_EVENT_MOUSE_WHEEL)L::note_keyboard();
}

bool Platform::pump() {
    static const bool named=(perf::name_thread("window_ui"),true);(void)named;   // the F8 overlay's thread list
    ImGui::SetCurrentContext(impl->imgui);
#ifdef _WIN32
    test_apply_rt();
    report_ray_tracing_support();
#endif
    impl->refresh_join_context();
    impl->update_title_music();
    SDL_Event event;
    while(SDL_PollEvent(&event)) {
        if(event.type==SDL_EVENT_AUDIO_DEVICE_REMOVED||event.type==SDL_EVENT_AUDIO_DEVICE_ADDED) {
            // Reuse the settings-change path. Re-enumerate on the next
            // audio block without losing the player's preferred device.
            std::lock_guard lock(impl->audio_device_mutex);
            impl->audio_devices_dirty=true;
            if(gdl::MasterBus::get().output_changed(event.adevice,impl->desired_audio_device))
                ++impl->audio_device_generation;
        }
        if(event.type==SDL_EVENT_QUIT){impl->quit=true;return false;}
        if(event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED&&event.window.windowID==SDL_GetWindowID(impl->window)){impl->quit=true;return false;}
        if((event.type==SDL_EVENT_RENDER_DEVICE_RESET||event.type==SDL_EVENT_RENDER_TARGETS_RESET)&&
           event.render.windowID==SDL_GetWindowID(impl->window)) {
            impl->invalidate_guest_texture();
            if(event.type==SDL_EVENT_RENDER_DEVICE_RESET){ImGui_ImplSDLRenderer3_DestroyDeviceObjects();hud_overlay::device_reset.store(true,std::memory_order_relaxed);}
        }
        if(impl->presenter&&event.window.windowID==SDL_GetWindowID(impl->window)) {
            if(event.type==SDL_EVENT_WINDOW_MINIMIZED)impl->presenter->set_minimised(true);
            if(event.type==SDL_EVENT_WINDOW_RESTORED||event.type==SDL_EVENT_WINDOW_MAXIMIZED||event.type==SDL_EVENT_WINDOW_SHOWN||
               event.type==SDL_EVENT_WINDOW_EXPOSED||event.type==SDL_EVENT_WINDOW_FOCUS_GAINED)impl->presenter->set_minimised(false);
            if(event.type==SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED||event.type==SDL_EVENT_WINDOW_RESIZED||event.type==SDL_EVENT_WINDOW_ENTER_FULLSCREEN||
               event.type==SDL_EVENT_WINDOW_LEAVE_FULLSCREEN||event.type==SDL_EVENT_WINDOW_RESTORED||event.type==SDL_EVENT_WINDOW_MAXIMIZED) {
                uint32_t w=0,h=0;impl->window_pixels(w,h);
                if(w&&h)impl->presenter->resize(w,h);   // a minimised window reports 0x0: keep the last real size
            }
            if(event.type==SDL_EVENT_WINDOW_DISPLAY_CHANGED||event.type==SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED||event.type==SDL_EVENT_WINDOW_HDR_STATE_CHANGED)impl->presenter->display_changed();
        }
        if(impl->presenter&&(event.type==SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED||event.type==SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED))impl->presenter->display_changed();
        if(event.type==SDL_EVENT_GAMEPAD_ADDED)impl->add(event.gdevice.which);
        if(event.type==SDL_EVENT_GAMEPAD_REMOVED){impl->remove(event.gdevice.which);impl->stick_clicks.erase(event.gdevice.which);}
        impl->track_stick_click(event);
        note_menu_input(event);
        if(event.type==SDL_EVENT_WINDOW_FOCUS_LOST&&event.window.windowID==SDL_GetWindowID(impl->window))impl->focus_event(false);
        if(event.type==SDL_EVENT_WINDOW_FOCUS_GAINED&&event.window.windowID==SDL_GetWindowID(impl->window))impl->focus_event(true);
        // Keyboard and controller input are ignored while another window has
        // focus. Say so where a player holding only a controller will see it.
        if(event.type==SDL_EVENT_WINDOW_FOCUS_LOST||event.type==SDL_EVENT_WINDOW_FOCUS_GAINED)
            SDL_SetWindowTitle(impl->window,impl->focused?"Gauntlet Dark Legacy":"Gauntlet Dark Legacy - click this window to play (controls are off while it is not focused)");
        // F8: the diagnostic overlay (GPU time per pass, processor time per thread). Under the options it stays as it is.
        if(event.type==SDL_EVENT_KEY_DOWN&&!event.key.repeat&&event.key.scancode==SDL_SCANCODE_F8&&!impl->settings_only&&
           !impl->menu->capturing()&&!impl->menu->is_open()) {
            impl->diagnostics.toggle();
            continue;
        }
        // [stock view] F10: the player's settings <-> the stock arcade picture (toggle_stock_view).
        if(event.type==SDL_EVENT_KEY_DOWN&&!event.key.repeat&&event.key.scancode==SDL_SCANCODE_F10&&!impl->settings_only&&
           !impl->menu->capturing()&&!impl->menu->is_open()&&!impl->screen&&!Impl::split_mode.load()&&!impl->party_view) {
            impl->toggle_stock_view();   // not in a party: each player's own camera needs the scene renderer
            continue;
        }
        // Options from the lobby, as from everywhere else: the lobby steps aside (the room is kept) and returns after.
        if(impl->screen&&!impl->settings_only&&!impl->menu->is_open()) {
            if(auto *lobby=dynamic_cast<MultiplayerScreen*>(impl->screen.get())) {
                const bool wants=(event.type==SDL_EVENT_KEY_DOWN&&!event.key.repeat&&event.key.scancode==SDL_SCANCODE_F1)||
                    (event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&event.gbutton.button==SDL_GAMEPAD_BUTTON_GUIDE)||is_menu_chord(event);
                if(wants&&!lobby->modal()){impl->parked_lobby=std::move(impl->screen);impl->open_menu();continue;}
            }
        }
        if(impl->screen) {
            // A host screen takes every event (the game and the menu underneath get none).
            if(!impl->screen->process_event(event))ImGui_ImplSDL3_ProcessEvent(&event);
            continue;
        }
        const bool capturing=impl->menu->capturing();
        const bool consumed=impl->menu->is_open()&&impl->menu->process_event(event);
        if(capturing&&!impl->menu->capturing())impl->latch_navigation_release(event);
        if(consumed){
            if(!impl->menu->is_open())impl->finish_menu_close();
            continue;
        }
        // Title faded away for idleness: only a controller button or direction, a mouse button, the arrow
        // keys, Enter or Escape bring it back (and do nothing else); other keys, the mouse moving and the
        // wheel are ignored while the attract fly-overs play.
        if(!impl->menu->is_open()&&impl->front.screen()==FrontEndScreen::Title&&impl->front.asleep()) {
            const int wake=title_wake_input(event);
            if(wake>0){impl->front.wake();continue;}
            if(wake<0)continue;
        }
        if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&event.gbutton.button==SDL_GAMEPAD_BUTTON_START&&impl->multiplayer&&impl->multiplayer->active()&&
           !impl->menu->is_open()&&!impl->front.active()&&impl->player_of(event.gbutton.which)>0&&
           impl->multiplayer->controller_seat(unsigned(impl->player_of(event.gbutton.which)))<0) {
            impl->join_as_guest(impl->player_of(event.gbutton.which));continue;   // a local guest takes a seat of the party
        }
        const bool key_down=event.type==SDL_EVENT_KEY_DOWN&&!event.key.repeat;
        const bool f1=key_down&&event.key.scancode==SDL_SCANCODE_F1,escape=key_down&&event.key.scancode==SDL_SCANCODE_ESCAPE;
        // Controller: both sticks pressed in (L3 + R3), or Guide where Windows
        // does not keep it for the Game Bar.
        const bool gamepad_toggle=(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&event.gbutton.button==SDL_GAMEPAD_BUTTON_GUIDE)||is_menu_chord(event);
        // F1, L3 + R3 and Guide open and close the settings (Options) from
        // anywhere; closing returns to the title or pause screen they came from.
        // In the game, Escape and (setting start_opens_pause) a controller Start
        // open the pause menu.
        const bool open_pause=!impl->settings_only&&!impl->menu->is_open()&&!impl->front.active()&&
            (escape||(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&event.gbutton.button==SDL_GAMEPAD_BUTTON_START&&impl->settings.start_opens_pause&&
                      impl->start_pauses(impl->player_of(event.gbutton.which))));
        if(open_pause) {
            impl->open_pause(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN?impl->player_of(event.gbutton.which):0);
            impl->latch_navigation_release(event);continue;
        }
        if(f1||gamepad_toggle||(escape&&(impl->menu->is_open()||impl->settings_only))) {
            if(impl->menu->is_open()) {
                if(impl->menu->close())impl->finish_menu_close();
            }else impl->open_menu();
            impl->release_latch=true;impl->latch_navigation_release(event);continue;
        }
        if(!impl->menu->is_open()&&impl->front.active()&&impl->front.process_event(event)){impl->handle_front_action();continue;}
        if(event.type==SDL_EVENT_KEY_DOWN&&std::find(impl->keyboard_releases.begin(),impl->keyboard_releases.end(),event.key.scancode)!=impl->keyboard_releases.end())continue;
        if(event.type==SDL_EVENT_TEXT_INPUT&&!impl->keyboard_releases.empty())continue;
        if(!impl->menu->is_open()&&!impl->front.active())impl->track_rally_event(event);
        // Every event goes to the SDL backend, menu open or not: it keeps its own button state (a mouse button released
        // after the menu closed must still clear the backend's capture bit, SDL_CaptureMouse in its NewFrame) and window
        // bookkeeping. With the menu closed the io queue is emptied so gameplay input never reaches a later menu frame.
        // Withholding gameplay events from the backend saved nothing measurable and left the mouse captured (audit c_ui-6,
        // 2026-12-17).
        ImGui_ImplSDL3_ProcessEvent(&event);
        if(!impl->menu->is_open())ImGui::GetIO().ClearEventsQueue();
    }
    impl->menu->tick();
    // Couch join / transitions: an action can come without an event (Exit to Menu after its fade).
    if(impl->front.active()&&!impl->menu->is_open())impl->handle_front_action();
    impl->front.update_join(impl->title_joining,impl->game_status.load(std::memory_order_relaxed));
    impl->service_online_presence();
    impl->service_update_check();
    {   // Headless party test (tools/net/party_test.py): GDL_PARTY_TEST=host:N hosts a LAN room and starts the game
        // with N players in it; GDL_PARTY_TEST=join:ADDRESS joins the room at ADDRESS. GDL_PARTY_TEST_PORT: own port.
        static const char *spec=std::getenv("GDL_PARTY_TEST");
        static int stage=0;static Uint64 next=0,since=0;
        if(spec&&*spec&&stage<3&&SDL_GetTicks()>=next&&(impl->game_status.load(std::memory_order_relaxed)&StatusValid)) {
            next=SDL_GetTicks()+500;
            impl->ensure_multiplayer();
            auto &m=*impl->multiplayer;
            const std::string text=spec;const bool host=text.rfind("host:",0)==0;
            // GDL_PARTY_TEST_HOST_PLAYERS=N: the host opens its room once N heroes (its own and AI companions) play a
            // level of its own game, so the party starts from a game with companions in it.
            static const unsigned own_game=[]{const char *v=std::getenv("GDL_PARTY_TEST_HOST_PLAYERS");return v?unsigned(std::atoi(v)):0u;}();
            const unsigned playing=unsigned(__builtin_popcount((impl->game_status.load(std::memory_order_relaxed)&StatusInPlay)>>4));   // in a level
            // GDL_PARTY_TEST_HOST_WAIT=S: and only S seconds after that, so the level is under way (its intro waits for a press).
            static const Uint64 own_wait=[]{const char *v=std::getenv("GDL_PARTY_TEST_HOST_WAIT");return v?Uint64(std::atoi(v))*1000u:0u;}();
            static Uint64 own_since=0;
            if(playing<own_game)own_since=0;else if(!own_since)own_since=SDL_GetTicks();
            if(stage==0&&host&&(playing<own_game||SDL_GetTicks()-own_since<own_wait)) {
                static unsigned shown=~0u;
                if(shown!=playing){shown=playing;std::cout<<"Party test: host's own game has "<<playing<<" of "<<own_game<<" heroes"<<std::endl;}
            } else if(stage==0) {
                if(host&&own_game)std::cout<<"Party test: host's own game has "<<playing<<" heroes, AI seats 0x"<<std::hex<<unsigned(impl->ai_seats.load())<<std::dec<<std::endl;
                if(const char *port=std::getenv("GDL_PARTY_TEST_PORT");port&&*port)m.set_lan_port(std::uint16_t(std::atoi(port)));
                m.set_player_name(host?"TestHost":"TestGuest");
                const bool ok=host?m.host_lan():m.join_endpoint(text.size()>5?text.substr(5):std::string());
                std::cout<<"Party test: "<<(host?"hosting":"joining")<<(ok?" started":" failed")<<" - "<<m.snapshot().status<<std::endl;
                if(ok){stage=1;since=SDL_GetTicks();}
            } else if(stage==1) {
                const auto state=m.snapshot();
                const size_t wanted=host?size_t(std::max(1,std::atoi(text.c_str()+5))):0;
                if(host&&state.members.size()>=wanted&&SDL_GetTicks()-since>=2000) {
                    std::cout<<"Party test: launching with "<<state.members.size()<<" players - "<<(m.launch()?"ok":"refused")<<std::endl;
                    stage=3;
                } else if(!host&&!state.room_id.empty()) {
                    std::cout<<"Party test: in room "<<state.room_id<<std::endl;stage=3;
                } else if(!host&&SDL_GetTicks()-since>=8000) {
                    std::cout<<"Party test: join got no answer ("<<state.status<<"), trying again"<<std::endl;stage=0;
                }
            }
        }
        // Local guests (docs/multiplayer.md): GDL_PARTY_TEST_GUESTS=N seats controllers 2..N+1 of this PC
        // GDL_PARTY_TEST_GUEST_AT seconds (default 6) after its game runs; GDL_PARTY_TEST_GUEST_DROP=S drops the last
        // one again S seconds after that.
        static const unsigned guests=[]{const char *g=std::getenv("GDL_PARTY_TEST_GUESTS");return g?std::min(3u,unsigned(std::atoi(g))):0u;}();
        static Uint64 active_since=0;static unsigned guest_stage=0;
        if(spec&&*spec&&guests&&impl->multiplayer) {
            auto &m=*impl->multiplayer;
            if(!m.active()||m.synchronizing())active_since=0;
            else if(!active_since)active_since=SDL_GetTicks();
            const auto env_s=[](const char *n,int d){const char *v=std::getenv(n);return Uint64(1000)*Uint64(v?std::atoi(v):d);};
            if(active_since&&guest_stage==0&&SDL_GetTicks()-active_since>=env_s("GDL_PARTY_TEST_GUEST_AT",6)) {
                for(unsigned c=1;c<=guests;++c)std::cout<<"Party test: controller "<<c+1<<" asks for a seat - "<<(m.request_guest_seat(c)?"sent":"refused")<<std::endl;
                guest_stage=1;
            } else if(guest_stage==1&&m.controller_seat(guests)>=0) {
                std::cout<<"Party test: local players 0x"<<std::hex<<m.local_player_mask()<<std::dec<<std::endl;guest_stage=2;active_since=SDL_GetTicks();
            } else if(guest_stage==2&&std::getenv("GDL_PARTY_TEST_GUEST_DROP")&&SDL_GetTicks()-active_since>=env_s("GDL_PARTY_TEST_GUEST_DROP",0)) {
                std::cout<<"Party test: controller "<<guests+1<<" drops out - "<<(m.drop_guest_seat(guests)?"sent":"refused")<<std::endl;guest_stage=3;
            } else if(guest_stage==3&&m.controller_seat(guests)<0) {
                std::cout<<"Party test: local players 0x"<<std::hex<<m.local_player_mask()<<std::dec<<" after the drop"<<std::endl;guest_stage=4;
            }
        }
    }
    if(impl->multiplayer) {
        impl->multiplayer->pump(SDL_GetTicks());
        const bool launched=impl->multiplayer->launched();
        if(impl->multiplayer_was_launched&&!launched&&!impl->multiplayer->synchronizing()) {
            impl->front_action=FrontEndAction::ExitToMenu;impl->screen.reset();impl->parked_lobby.reset();
        }
        impl->multiplayer_was_launched=launched;
    }
    impl->update_multiplayer_toasts();
    impl->update_achievement_toasts();
    impl->play_rumble();
    impl->read_inputs();
    impl->update_cursor();
    impl->sample_play_performance();
    impl->autodetect_tick();
    impl->update_title_camera();   // [title camera]
    // Presenter mode: the menu's own tick. main.cpp presents only while the
    // game delivers frames; the menu must also work when it does not.
    impl->presenter_tick();
    return !impl->quit;
}
const std::array<PadState,4> &Platform::pads()const{return impl->input;}
unsigned Platform::operator_switches()const{return impl->operator_held;}
PlatformInputDiagnostics Platform::input_diagnostics()const {
    PlatformInputDiagnostics result;
    result.raw_input=impl->raw_input;result.guest_input=impl->input;
    result.focused=impl->focused;result.settings_open=impl->menu->is_open();
    result.gameplay_release_pending=impl->release_latch;
    result.navigation_release_pending=impl->nav_release_latch;
    result.binding_capture_active=impl->menu->capturing();
    return result;
}
const PcSettings &Platform::settings()const{return impl->settings;}
uint64_t Platform::controller_revision()const{return impl->controller_revision;}
std::vector<ControllerInfo> Platform::controllers()const {
    std::vector<ControllerInfo> result;
    result.reserve(impl->devices.size());
    for(const auto &d:impl->devices) {
        ControllerInfo info;info.id=d.key;info.name=d.name;info.instance_id=d.id;
        for(unsigned p=0;p<4;++p)if(impl->assigned[p]==d.id)info.assigned_player=int(p);
        result.push_back(std::move(info));
    }
    return result;
}
bool Platform::settings_open()const{return impl->menu->is_open();}
void Platform::open_settings(){impl->open_menu();impl->read_inputs();}
void Platform::start_quality_autodetect(){impl->start_quality_autodetect();}
void Platform::menu_apply_and_save_for_test(const PcSettings &draft){
    ImGui::SetCurrentContext(impl->imgui);
    if(impl->stock_view)impl->toggle_stock_view();   // the menu applies and saves the player's own settings
    std::string error;
    if(!impl->menu->apply_and_save_for_test(draft,error))throw std::runtime_error("menu Apply & save failed: "+error);
}
void Platform::apply_settings(const PcSettings &settings){
    ImGui::SetCurrentContext(impl->imgui);
    if(impl->menu->is_open())throw std::runtime_error("Use the open settings transaction to apply changes.");
    impl->stock_view=false;impl->native_grid_view=false;
    impl->apply(settings);
    impl->menu=std::make_unique<PcMenu>(settings,impl->menu_callbacks);
}
void Platform::present_rgba(const void *pixels,int width,int height,int pitch) {
    if(!pixels||width<=0||height<=0||pitch<width*4)throw std::runtime_error("invalid guest framebuffer");
    if(impl->presenter) {
        if(pitch!=width*4)throw std::runtime_error("padded guest framebuffer rows are not supported by the presenter");
        impl->uploaded_frame.reset();
        impl->presenter->submit_cpu_image(static_cast<const uint32_t*>(pixels),uint32_t(width),uint32_t(height),++impl->source_sequence);
        ++impl->presentation_stats.texture_uploads;
        impl->render();
        return;
    }
    // Raw pixels may change in place and rows may be padded. Always upload them.
    impl->upload_sdl_image(pixels,width,height,pitch);
    impl->render();
}
void Platform::present_frame(const std::shared_ptr<const VideoFrame>& frame) {
    if(frame)impl->source_sequence=frame->sequence;
    if(impl->presenter&&frame&&frame->width&&frame->height) {
        // The picture is already on the GPU when the Direct3D 12 renderer draws
        // it (the frame then carries no pixels, or pixels only kept for capture).
        if(frame!=impl->uploaded_frame) {
            if(!frame->rgba.empty()&&!impl->presenter->gpu_source_active()&&uint64_t(frame->width)*frame->height==frame->rgba.size()) {
                impl->presenter->submit_cpu_image(frame->rgba.data(),frame->width,frame->height,frame->sequence);
                ++impl->presentation_stats.texture_uploads;
            }
            impl->uploaded_frame=frame;
        }
        impl->render();
        impl->reveal_frame();
        return;
    }
    // After the presenter was lost (fall_back_to_sdl) the Direct3D 12 renderer's frames still carry no pixels (the
    // picture stayed on the GPU): keep the window, the menu and the last software picture alive instead of throwing.
    if(impl->presenter_lost&&frame&&frame->width&&frame->height&&frame->rgba.empty()){impl->render();return;}
    if(!frame||!frame->width||!frame->height||frame->width>16384||frame->height>16384||
       uint64_t(frame->width)*frame->height!=frame->rgba.size())
        throw std::runtime_error("invalid immutable guest framebuffer");
    // Several arcade scanouts can carry the same picture in separate buffers.
    // Compare every pixel before reusing the filtered texture across owners.
    if(frame!=impl->uploaded_frame||!impl->texture) {
        if(!impl->texture||!impl->uploaded_frame||frame->width!=impl->uploaded_frame->width||
           frame->height!=impl->uploaded_frame->height||frame->rgba!=impl->uploaded_frame->rgba)
            impl->upload_sdl_image(frame->rgba.data(),int(frame->width),int(frame->height),int(frame->width*4));
        // A menu Apply during render() must be able to invalidate this upload.
        impl->uploaded_frame=frame;
    }
    impl->render();
    impl->reveal_frame();
}
bool Platform::waiting_for_first_frame() const{return impl->wait_for_frame;}
void Platform::present_idle(){impl->render();}
PlatformPresentationDiagnostics Platform::presentation_diagnostics()const{
    auto stats=impl->presentation_stats;
    if(impl->presenter)stats.presentations=impl->presenter->statistics().presents;
    return stats;
}
uint32_t Platform::requested_render_options()const{return impl->desired_render_options.load(std::memory_order_acquire);}
void Platform::set_simulation_cycles(uint64_t cycles){impl->simulation_cycles.store(cycles,std::memory_order_relaxed);}
double Platform::audio_queue_ms() const {
    const int64_t at=impl->audio_queue_at.load(std::memory_order_relaxed);
    if(!at||gdl::gpu::picture::now_ns()-at>250000000)return -1.0;
    return double(impl->audio_queue_smooth.load(std::memory_order_relaxed));
}
void Platform::set_audio_reserve_ms(double ms){impl->audio_reserve_ms.store(float(std::clamp(ms,0.0,400.0)),std::memory_order_relaxed);}
std::chrono::steady_clock::duration Platform::presentation_delay([[maybe_unused]] const VideoFrame* frame)const {
    const auto now=std::chrono::steady_clock::now();
    const unsigned cap=impl->presenter?Impl::presenter_tick_rate:impl->presentation_cap();
    const auto delay=impl->presentation_clock.delay(now,cap);
#if defined(__linux__)
    // An uncapped SDL loop can spend a core drawing the same scanout
    // while the simulation falls behind. Under audio pressure only, let
    // the UI redraw at 60 Hz. A new frame bypasses this extra wait on
    // the very next event poll (at most 1 ms), even on fast displays.
    if(frame && frame==impl->uploaded_frame.get() && !impl->presenter && (!cap||cap>60) &&
       (!impl->sdl_vsync_on||impl->sdl_vsync_unreliable) && !impl->audio_paused.load(std::memory_order_relaxed)) {
        const double queue=audio_queue_ms();
        if(queue>=0 && queue<85)return std::max(delay,impl->repeat_clock.delay(now,60));
    }
#endif
    return delay;
}
void Platform::submit_audio(const float *stereo,size_t frames,unsigned source_rate,float frequency_ratio,unsigned channels) {
    if(!stereo||!frames)return;
    if(channels!=2&&channels!=6&&channels!=8)throw std::runtime_error("invalid audio channel count");
    const uint64_t bpf=uint64_t(channels)*4;
    if(source_rate<8000||source_rate>192000||frames>std::numeric_limits<int>::max()/bpf||
       !std::isfinite(frequency_ratio)||frequency_ratio<0.01f||frequency_ratio>100.0f)throw std::runtime_error("invalid audio buffer/rate");
    uint32_t header[4]={uint32_t(frames),source_rate,channels,0};
    std::memcpy(&header[3],&frequency_ratio,4);
    push_audio_record(header,4,reinterpret_cast<const uint32_t*>(stereo),size_t(frames)*channels);
}
void Platform::push_audio_record(const uint32_t *header,size_t header_words,const uint32_t *payload,size_t payload_words) {
    if(impl->audio_failed.load(std::memory_order_acquire)){std::lock_guard lock(impl->audio_error_mutex);throw std::runtime_error(impl->audio_error);}
    if(!impl->audio_ring) {
        impl->audio_ring=std::make_unique<gdl::SpscWordRing>(size_t(1)<<21); // 8 MiB: over ten seconds of 48 kHz stereo
        impl->audio_feeder=std::thread([this]{audio_feeder_main();});
    }
    // A full ring means the feeder has been stuck in the audio driver for over ten seconds (a device that hangs while it is
    // unplugged or reopened). The game goes on without sound and the blocks play again once the driver answers.
    const bool stored=impl->audio_ring->push(header,header_words,payload,payload_words);
    if(!stored&&!impl->audio_ring_full)std::cerr<<"Host audio driver does not answer; sound is dropped until it does.\n";
    impl->audio_ring_full=!stored;
}
void Platform::audio_feeder_main() {
    gdl::perf::name_thread("audio");
#ifdef _WIN32
    // Keep audio feeding above normal/background texture & shader workers so transitions never starve playback.
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);
#else
    // Linux/macOS: SDL asks rtkit (or setpriority where allowed) for a raised priority; refused quietly elsewhere.
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
#endif
#if defined(__SSE__)||defined(_M_X64)
    // Flush denormals to zero on THIS thread only: idle reverb/filter tails otherwise run on the slow denormal path. This thread
    // plays host sound; the arcade-exact PCM capture (audio_output.cpp) takes int16 samples on the simulation thread and never
    // passes through here, and the simulation thread's MXCSR (guest floating point) is untouched.
    _mm_setcsr(_mm_getcsr()|0x8040u);   // FTZ (bit 15) | DAZ (bit 6)
#endif
    auto &I=*impl;std::vector<float> block;uint32_t header[4];
    auto next_silence_check=std::chrono::steady_clock::now();
    for(;;) {
        if(I.audio_ring->available()>=4) {
            I.audio_ring->peek(header,4);
            try{
                if(header[2]==0) { // enhancement record: run the chain here, then feed its output
                    uint32_t full[gdl::AudioEnhanceRecord::kHeaderWords];
                    I.audio_ring->peek(full,gdl::AudioEnhanceRecord::kHeaderWords);
                    const auto record=gdl::AudioEnhanceRecord::decode(full);
                    const size_t words=record.payload_words();block.resize(words);
                    I.audio_ring->peek(reinterpret_cast<uint32_t*>(block.data()),words,gdl::AudioEnhanceRecord::kHeaderWords);
                    I.audio_ring->pop(gdl::AudioEnhanceRecord::kHeaderWords+words);
                    record.run(I.enhancer,block.data(),I.enhanced);
                    const unsigned channels=I.enhancer.output_channels();
                    const size_t out_frames=I.enhanced.size()/channels;
                    if(!out_frames)continue;
                    std::lock_guard lock(I.audio_feed_mutex);
                    if(I.enhancer.resamples())feed_audio(I.enhanced.data(),out_frames,I.enhancer.device_rate(),1.0f,channels);
                    else feed_audio(I.enhanced.data(),out_frames,record.nominal_hz,record.frequency_ratio,channels);
                    continue;
                }
                const size_t words=size_t(header[0])*header[2];block.resize(words);
                I.audio_ring->peek(reinterpret_cast<uint32_t*>(block.data()),words,4);I.audio_ring->pop(4+words);
                float ratio;std::memcpy(&ratio,&header[3],4);
                std::lock_guard lock(I.audio_feed_mutex);feed_audio(block.data(),header[0],header[1],ratio,header[2]);
            }
            catch(const std::exception &e){
                {std::lock_guard lock(I.audio_error_mutex);I.audio_error=e.what();}
                I.audio_failed.store(true,std::memory_order_release);return;
            }
            continue;
        }
        if(I.audio_feeder_stop.load(std::memory_order_acquire))return;
        // A stalled producer cannot refill the queue from feed_audio().
        // Catch an impending missed device read even when the simulation
        // is still rendering. Long stalls still fade out into silence.
        if(I.audio_watch_stalls) {
            const auto now=std::chrono::steady_clock::now();
            const auto gap=now-I.audio_last_feed;
            if(now>=next_silence_check && gap>=std::chrono::milliseconds(I.audio_recovery.stall_check_ms())) {
                next_silence_check=now+std::chrono::milliseconds(5);
                std::lock_guard lock(I.audio_feed_mutex);
                if(I.audio && !I.audio_paused.load()) {
                    const int queued=SDL_GetAudioStreamQueued(I.audio);
                    const size_t frames=I.source_rate/25, samples=frames*I.source_channels;
                    const size_t low_water_bytes=size_t(I.source_rate*I.audio_recovery.low_water_ms()/1000)*I.source_channels*sizeof(float);
                    // Reuse the priming buffer, with no allocation on the idle path.
                    if(queued>=0 && size_t(queued)<low_water_bytes && I.audio_silence_buf.size()>=samples) {
                        if(queued>0 && I.audio_has_last && gap<std::chrono::milliseconds(100)) {
                            const size_t bridge=I.audio_recovery.bridge(I.audio_silence_buf.data(),I.source_channels,I.source_rate);
                            if(bridge && SDL_PutAudioStreamData(I.audio,I.audio_silence_buf.data(),int(bridge*I.source_channels*sizeof(float))))
                                continue;
                        }
                        if(gap<std::chrono::milliseconds(45))continue;
                        gdl::audio_cushion(I.audio_silence_buf.data(),frames,I.source_channels,I.source_rate,
                                           queued && I.audio_has_last ? I.audio_last_frame : nullptr);
                        if(SDL_PutAudioStreamData(I.audio,I.audio_silence_buf.data(),int(samples*sizeof(float)))) {
                            I.audio_stats.silence_ms+=1000.0*double(frames)/I.source_rate;
                            I.audio_has_last=false;
                            I.audio_stall_faded=true;
                        }
                    }
                }
            }
        }
        SDL_DelayNS(2500000); // 2.5 ms poll: the simulation thread never signals (no kernel call on its side)
    }
}
void Platform::feed_audio(const float *stereo,size_t frames,unsigned source_rate,float frequency_ratio,unsigned channels) {
    if(!stereo||!frames)return;
    if(channels!=2&&channels!=6&&channels!=8)throw std::runtime_error("invalid audio channel count");
    const uint64_t bpf=uint64_t(channels)*4; // bytes per float frame (8 for stereo)
    if(source_rate<8000||source_rate>192000||frames>std::numeric_limits<int>::max()/bpf||
       !std::isfinite(frequency_ratio)||frequency_ratio<0.01f||frequency_ratio>100.0f)throw std::runtime_error("invalid audio buffer/rate");
    SDL_AudioSpec spec{};spec.format=SDL_AUDIO_F32;spec.channels=int(channels);spec.freq=int(source_rate);
    if(impl->audio&&impl->opened_audio_generation!=impl->audio_device_generation.load()) {
        gdl::MasterBus::get().remove(impl->audio);
        SDL_DestroyAudioStream(impl->audio);impl->audio=nullptr;impl->dev_rate.store(0);impl->next_audio_open_attempt={};
        if(impl->engine_audio){gdl::MasterBus::get().remove(impl->engine_audio);SDL_DestroyAudioStream(impl->engine_audio);impl->engine_audio=nullptr;}
        impl->audio_stall_faded=false;
        impl->audio_watch_stalls=false;
        impl->audio_has_last=false;
        impl->audio_recovery.reset();
    }
    if(!impl->audio) {
        const auto now=std::chrono::steady_clock::now();
        if(now<impl->next_audio_open_attempt){++impl->audio_stats.dropped_blocks;return;}
        SDL_AudioDeviceID chosen=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        {
            std::lock_guard lock(impl->audio_device_mutex);
            impl->opened_audio_generation=impl->audio_device_generation.load();
            if(!impl->desired_audio_device.empty()) {
                chosen=impl->find_audio_device_locked(impl->desired_audio_device);
                std::cout<<"Audio output: "<<(chosen==SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK?"system default (\""+impl->desired_audio_device+"\" is not connected)":impl->desired_audio_device)<<std::endl;
            }
        }
        // Every host sound plays through the master bus (audio_master_bus.h): one device, the sum of all streams, one final limiter.
        auto &bus=gdl::MasterBus::get();
        SDL_AudioDeviceID dev=bus.open(chosen);
        if(!dev&&chosen!=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)dev=bus.open(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
        impl->engine_device=dev?dev:SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        SDL_AudioSpec mix_dst{};
        if(dev&&bus.mix_spec(mix_dst))impl->audio=SDL_CreateAudioStream(&spec,&mix_dst);
        if(impl->audio)bus.add(impl->audio,true);
        if(!impl->audio) {
            if(!impl->audio_unavailable_warned) {
                std::cerr<<"Host audio playback unavailable: "<<SDL_GetError()
                         <<". Original DSP execution and PCM capture continue; playback blocks are discarded until a device opens.\n";
                impl->audio_unavailable_warned=true;
            }
            impl->next_audio_open_attempt=now+std::chrono::seconds(1);++impl->audio_stats.dropped_blocks;return;
        }
        impl->source_rate=source_rate;impl->source_channels=channels;impl->applied_gain=-1.0f;impl->applied_ratio=-1.0f;impl->audio_trim=1.0f;impl->audio_has_last=false;
        const size_t stall_samples=size_t(source_rate/25)*channels;
        if(impl->audio_silence_buf.size()<stall_samples)impl->audio_silence_buf.resize(stall_samples);
        impl->audio_stats.device_opened=true;
        impl->take_device_format();
        bus.set_paused(impl->audio_paused.load());
        if(impl->audio_unavailable_warned) {
            std::cerr<<"Host audio playback recovered; playing current DSP output without an outage backlog.\n";
            impl->audio_unavailable_warned=false;
        }
        impl->next_audio_open_attempt={};
    }else if(source_rate!=impl->source_rate||channels!=impl->source_channels) {
        impl->audio_recovery.reset();
        check(SDL_SetAudioStreamFormat(impl->audio,&spec,nullptr),"audio source rate");impl->source_rate=source_rate;impl->source_channels=channels;impl->audio_has_last=false;
        const size_t stall_samples=size_t(source_rate/25)*channels;
        if(impl->audio_silence_buf.size()<stall_samples)impl->audio_silence_buf.resize(stall_samples);
    }
    if(impl->seen_format_serial!=gdl::MasterBus::get().format_serial())impl->take_device_format();
    const float gain=impl->game_gain();
    if(gain!=impl->applied_gain){check(SDL_SetAudioStreamGain(impl->audio,gain),"audio volume");impl->applied_gain=gain;}
    int queued=SDL_GetAudioStreamQueued(impl->audio);
    if(queued<0)throw std::runtime_error(SDL_GetError());
    if(uint64_t(queued)+frames*bpf>uint64_t(source_rate)*bpf*10) {
        // The device stopped draining (unplugged, suspended, stalled driver). Host playback only: drop the backlog and
        // carry on (the feeder used to die here for good); the arcade-exact capture does not pass through this stream.
        check(SDL_ClearAudioStream(impl->audio),"audio overflow resync");++impl->audio_stats.resyncs;queued=0;impl->audio_has_last=false;
        if(!impl->audio_overflow_warned){impl->audio_overflow_warned=true;std::cerr<<"Host audio queue exceeded ten seconds; backlog dropped, playback continues.\n";}
    }
    auto &stats=impl->audio_stats;
    const double queue_ms=double(queued)/double(bpf)*1000.0/double(source_rate);
    if(!impl->audio_mode_checked) {
        impl->audio_mode_checked=true;
        // For before/after measurements: "legacy" = the fixed 60 ms cushion; "plain" = the rate control without slow mode
        // (below), as before 2026-12-17.
        const char *mode=std::getenv("GDL_AUDIO_CUSHION");
        impl->audio_legacy=mode&&std::string(mode)=="legacy";
        impl->audio_plain=mode&&std::string(mode)=="plain";
    }
    // Host playback only (captures and the guest are untouched): keep sound
    // seamless and pitch-stable across menu, disk-load, and level transitions.
    //  - Target ~110 ms queued so brief transition stalls are absorbed without
    //    ever running dry or inserting silence mid-playback.
    //  - Smooth, slew-limited dynamic rate control (within +/-0.4%, inaudible)
    //    gently refills a drained queue or drains excess queue back to 110 ms
    //    without abrupt pitch steps or resampling discontinuities.
    //  - Recover short deficits with matched waveform overlaps. Longer
    //    stalls get a faded cushion before the next device period runs dry.
    // Outside play the pacing keeps the game a little ahead of real time (set_audio_reserve_ms): the queue holds that
    // much more, so the half-second slow spells at every screen change no longer run it dry. The targets move with it.
    const double reserve=double(impl->audio_reserve_ms.load(std::memory_order_relaxed));
    {
        const float before=impl->audio_queue_smooth.load(std::memory_order_relaxed);
        impl->audio_queue_smooth.store(before<0.0f?float(queue_ms):before+0.1f*(float(queue_ms)-before),std::memory_order_relaxed);
        impl->audio_queue_at.store(gdl::gpu::picture::now_ns(),std::memory_order_relaxed);
    }
    const uint64_t backlog_bytes=uint64_t(source_rate)*bpf*3/4+uint64_t(double(source_rate)*reserve/1000.0)*bpf;
    const bool backlog=uint64_t(queued)>backlog_bytes;
    if(backlog){check(SDL_ClearAudioStream(impl->audio),"audio resync");++stats.resyncs;impl->audio_has_last=false;}
    // The DCS program runs in lockstep with board time: below 100% game speed its PCM arrives slower than real time and
    // the +/-0.4% rate control cannot hold the queue. The stream then ran dry on nearly every block (80% speed: 4,643
    // underrun blocks in a 30 s window, audit s_pacing-4, 2026-12-17), a crackle on every device period. The missing
    // share of real time has to be filled; following the game's rate would drop music and voices in pitch (20% at 80%
    // speed, almost four semitones) and leave them out of step with the host spot sounds, which play at real time. So
    // the pitch stays: measure the production rate against the nominal one (0.5 s windows: block timing jitter stays
    // near 1%); after 1 s below 97% ("slow mode") the low-queue slowdown may reach 2% (a third of a semitone, which
    // absorbs a game at 98% or more without any gap), and a depleted queue gets a faded silence cushion
    // sized to the deficit when the bounded overlap budget runs out.
    // After 1 s above 99% the usual control takes over. Slow mode at full speed is harmless: the queue
    // then holds its 110 ms and no cushion goes in.
    // A gap of more than 100 ms between blocks (pause, menu, load) is a stall, not a slow game: the window starts again.
    {
        const auto now=std::chrono::steady_clock::now();
        const double gap=impl->audio_last_feed==std::chrono::steady_clock::time_point{}?1.0:std::chrono::duration<double>(now-impl->audio_last_feed).count();
        impl->audio_last_feed=now;
        if(gap>0.1||!impl->audio_has_last||backlog)impl->audio_recovery.reset();
        if(gap>0.1||backlog||impl->audio_legacy||impl->audio_plain){impl->audio_window_frames=0;impl->audio_window_s=0;}
        else {
            impl->audio_window_frames+=double(frames);impl->audio_window_s+=gap;
            if(impl->audio_window_s>=0.5) {
                const double ratio=impl->audio_window_frames/(impl->audio_window_s*double(source_rate)*double(frequency_ratio));
                impl->audio_window_frames=0;impl->audio_window_s=0;
                impl->audio_production=impl->audio_follow?0.5*impl->audio_production+0.5*ratio:ratio;
                if(ratio<0.97){++impl->audio_slow_windows;impl->audio_fast_windows=0;}
                else{impl->audio_slow_windows=0;impl->audio_fast_windows=ratio>0.99?impl->audio_fast_windows+1:0;}
                if(!impl->audio_follow&&impl->audio_slow_windows>=2) {
                    impl->audio_follow=true;
                    std::cerr<<"Host audio: the game runs at "<<int(ratio*100.0+0.5)<<"% of real time; audio recovery active\n";
                }else if(impl->audio_follow&&impl->audio_fast_windows>=2) {
                    impl->audio_follow=false;
                    std::cerr<<"Host audio: the game is back at full speed\n";
                }
            }
        }
    }
    // SDL can retain a few resampler frames even when the device has run dry.
    // Keep the guard threshold to a single period so AudioRecovery::extend() bridges < 65 ms deficits smoothly.
    // Never stretch a replay running at an explicitly altered frequency.
    const bool slow=!impl->audio_legacy&&!impl->audio_plain&&impl->audio_follow;
    const bool recover=!impl->audio_legacy&&!impl->audio_plain&&frequency_ratio==1.0f;
    const double guard_ms=reserve>0 ? 18.0 : 12.0;
    const bool dry=!queued||(recover&&queue_ms<guard_ms)||(slow&&queue_ms<10.0);
    impl->audio_watch_stalls=recover;
    const bool resume=impl->audio_stall_faded;
    impl->audio_stall_faded=false;
    float target_trim=1.0f;
    const float max_step=0.0003f;
    if(!impl->audio_legacy) {
        const double q_eff=backlog?0.0:queue_ms-reserve;
        if(q_eff<85.0) {
            const double t=std::clamp((85.0-q_eff)/60.0,0.0,1.0);
            target_trim=float(1.0-(slow?0.02:0.0035)*t);
        }else if(q_eff>135.0) {
            const double t=std::clamp((q_eff-135.0)/105.0,0.0,1.0);
            target_trim=float(1.0+0.0040*t);
            if(q_eff>240.0)target_trim=float(std::min(1.0060,1.0040+0.0020*(q_eff-240.0)/120.0));
        }
        impl->audio_trim+=std::clamp(target_trim-impl->audio_trim,-max_step,max_step);
        if(std::abs(impl->audio_trim-1.0f)<1e-5f)impl->audio_trim=1.0f;
        if(impl->audio_trim!=1.0f)++stats.trimmed_blocks;
    }else {
        impl->audio_trim=1.0f;
    }
    const float desired_ratio=frequency_ratio*impl->audio_trim;
    if(std::abs(desired_ratio-impl->applied_ratio)>1e-6f) {
        check(SDL_SetAudioStreamFrequencyRatio(impl->audio,desired_ratio),"audio frequency ratio");
        impl->applied_ratio=desired_ratio;
    }
    // Prime on start or resync. Suppress a duplicate cushion when resuming from a stall-watcher cushion that still has queued data.
    const bool need_cushion=backlog||(dry&&!(resume&&queued>0));
    if(need_cushion) {
        // Slow mode: the queue drains at (playback rate - production rate) of real time, so a cushion of half a second
        // of that deficit lasts about half a second (80% speed with the 2% slowdown: 90 ms of silence twice a second; a
        // plain 40 ms cushion would run out about five times a second); 40-150 ms.
        const double slow_pad=std::clamp(500.0*(double(impl->audio_trim)-impl->audio_production),40.0,150.0);
        const double pad_ms=impl->audio_legacy?60.0:((!stats.blocks||backlog||gain<0.005f)?impl->cushion_ms:slow?slow_pad:40.0);
        const size_t cushion_frames=size_t(double(source_rate)*pad_ms/1000.0);
        const size_t need_samples=cushion_frames*channels;
        if(need_samples>0) {
            if(impl->audio_silence_buf.size()<need_samples)impl->audio_silence_buf.resize(need_samples);
            gdl::audio_cushion(impl->audio_silence_buf.data(),cushion_frames,channels,source_rate,
                               !backlog && queued && impl->audio_has_last ? impl->audio_last_frame : nullptr);
            impl->audio_has_last=false;
            check(SDL_PutAudioStreamData(impl->audio,impl->audio_silence_buf.data(),int(need_samples*4)),"audio cushion");
        }
        stats.silence_ms+=pad_ms;
    }
    // Apply a 12 ms raised-cosine fade-in after a dry underrun or backlog resync so resuming audio never clicks.
    const float *submit_ptr=stereo;
    if((resume||backlog||(dry&&stats.blocks))&&frames>0) {
        const size_t total_samples=frames*channels;
        impl->audio_ramp_buf.assign(stereo,stereo+total_samples);
        const size_t ramp_frames=std::min<size_t>(frames,std::max<size_t>(1,size_t(source_rate)*12/1000));
        for(size_t f=0;f<ramp_frames;++f) {
            const float u=float(f)/float(ramp_frames);
            const float k=0.5f-0.5f*std::cos(3.14159265358979323846f*u);
            for(unsigned c=0;c<channels;++c)impl->audio_ramp_buf[f*channels+c]*=k;
        }
        submit_ptr=impl->audio_ramp_buf.data();
    }
    size_t play_frames=frames;
    if(recover&&!resume&&!need_cushion&&frames+source_rate/50<=std::numeric_limits<int>::max()/bpf)
        play_frames=impl->audio_recovery.extend(submit_ptr,frames,channels,source_rate,queue_ms);
    else impl->audio_recovery.reset();
    check(SDL_PutAudioStreamData(impl->audio,submit_ptr,int(play_frames*bpf)),"audio queue");
    if(frames>0) {
        const unsigned cap_ch=std::min<unsigned>(channels,8u);
        const size_t last_base=(play_frames-1)*channels;
        for(unsigned c=0;c<cap_ch;++c) {
            const float v=submit_ptr[last_base+c];
            impl->audio_last_frame[c]=std::isfinite(v)?v:0.0f;
        }
        impl->audio_has_last=true;
    }
    stats.cushion_ms=impl->cushion_ms;
    if(stats.blocks) {
        if(queue_ms<2.0){++stats.dry_blocks;if(!impl->was_dry)++stats.dry_episodes;}
        impl->was_dry=queue_ms<2.0;
        if(!queued)++stats.empty_queue_blocks;
        if(stats.blocks==1||queue_ms<stats.min_queue_ms)stats.min_queue_ms=queue_ms;
        if(queue_ms>stats.max_queue_ms)stats.max_queue_ms=queue_ms;
    }
    stats.last_queue_ms=queue_ms;stats.source_rate=source_rate;++stats.blocks;stats.frames+=frames;
    impl->sync_engine_audio(impl->engine_device,queue_ms);
    if(!impl->audio_trace_checked) {
        impl->audio_trace_checked=true;
        if(const char *path=std::getenv("GDL_AUDIO_TRACE"))if(*path)impl->audio_trace=std::fopen(path,"w");
    }
    if(impl->audio_trace)std::fprintf(impl->audio_trace,"%.3f %.3f %zu %.3f\n",
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-impl->audio_trace_origin).count(),queue_ms,frames,
        double(impl->simulation_cycles.load(std::memory_order_relaxed))/250000.0);
}
void Platform::submit_dcs_audio(const int16_t *samples,size_t frames,uint32_t numerator,uint32_t denominator,const int16_t *music,const int16_t *voice) {
    const auto rate=host_audio_rate(numerator,denominator);
    const auto options=host_audio_enhancement();
    if(!options.active()) { // the original path, unchanged
        auto stereo=host_pcm_to_stereo(samples,frames,double(numerator)/denominator);
        submit_audio(stereo.data(),frames,rate.nominal_hz,rate.frequency_ratio);
        return;
    }
    // Enhancement chain (docs/AUDIO_ENHANCEMENTS.md): needs the device format;
    // before the stream opens, ask SDL for the default device's.
    int device_rate=impl->dev_rate.load(),device_channels=device_rate>0?impl->dev_channels.load():0;
    SDL_AudioFormat format=device_rate>0?SDL_AudioFormat(impl->dev_format.load()):SDL_AUDIO_UNKNOWN;
    if(device_rate<=0) {
        SDL_AudioSpec probe{};
        if(SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&probe,nullptr)){device_rate=probe.freq;device_channels=probe.channels;format=probe.format;}
    }
    if(device_rate<8000||device_rate>192000)device_rate=48000;
    const unsigned dither=(format==SDL_AUDIO_S16LE||format==SDL_AUDIO_S16BE)?16u:0u;
    // This thread does the conversion (it mixes the combat contact voices and counts the input level) and snapshots
    // every shared value the chain reads; the feeder thread runs the chain itself (resampler and effects) on that
    // snapshot (audio_enhance_record.h), so the sound is bit-identical to running it here.
    gdl::AudioEnhanceRecord record;
    record.frames=uint32_t(frames);record.source_rate=double(numerator)/denominator;
    if(!(record.source_rate>=8000&&record.source_rate<=192000))throw std::invalid_argument("audio source rate out of range");
    if(frames>std::numeric_limits<uint32_t>::max()/8)throw std::runtime_error("invalid audio buffer/rate");
    record.options=options;record.device_rate=unsigned(device_rate);record.device_channels=unsigned(std::max(device_channels,2));
    record.dither=dither;record.nominal_hz=rate.nominal_hz;record.frequency_ratio=rate.frequency_ratio;
    auto stereo=host_pcm_to_stereo_unity(samples,frames,record.source_rate);
    const float *m_ptr=nullptr,*v_ptr=nullptr;
    if(options.stems()&&(music||voice)) {
        record.flags|=gdl::AudioEnhanceRecord::kStems;
        auto convert_stem=[frames](const int16_t *src,std::vector<float> &dst){
            dst.resize(frames*2);
            for(size_t i=0;i<frames;++i){
                dst[i*2]=float(src[i*2+1])*(1.0f/32768.0f);
                dst[i*2+1]=float(src[i*2])*(1.0f/32768.0f);
            }
        };
        if(music&&options.wants_music_stem()&&frames){convert_stem(music,impl->dcs_music_buf);m_ptr=impl->dcs_music_buf.data();record.flags|=gdl::AudioEnhanceRecord::kMusic;}
        if(voice&&options.wants_voice_stem()&&frames){convert_stem(voice,impl->dcs_voice_buf);v_ptr=impl->dcs_voice_buf.data();record.flags|=gdl::AudioEnhanceRecord::kVoice;}
    }
    record.gain_db=host_output_gain_db();
    record.inputs=gdl::AudioEnhanceInputs::current();
    record.encode(stereo.data(),m_ptr,v_ptr,impl->enhance_record);
    push_audio_record(impl->enhance_record.data(),impl->enhance_record.size(),nullptr,0);
}
void Platform::set_title_playlist(std::function<std::vector<int16_t>(size_t)> load,size_t tracks) {
    impl->theme_loader=std::move(load);impl->theme_tracks=tracks;impl->theme_track=0;
}
void Platform::set_title_music(std::vector<int16_t> pcm,unsigned rate,float normal) {
    if(pcm.size()<4||rate<8000)return;
    impl->theme_cap.store(Impl::prepare_theme(pcm,rate));   // never clip the loudest moment
    impl->theme_normal=normal;
    impl->theme=std::move(pcm);impl->theme_rate=rate;impl->theme_pos.store(0);
    impl->theme_loaded.store(true,std::memory_order_release);
}
void Platform::set_audio_paused(bool paused) {
    if(impl->audio_paused.load(std::memory_order_acquire)==paused)return;
    std::lock_guard feed_lock(impl->audio_feed_mutex);
    if(impl->audio_paused.load(std::memory_order_relaxed)==paused)return;
    if(impl->audio) {
        if(paused)impl->audio_recovery.reset();
        // The bus skips the game's streams (DCS and HD engine) while paused, so their queues freeze; menu sounds keep playing.
        if(!paused) {
            const float gain=impl->game_gain();
            if(gain!=impl->applied_gain){check(SDL_SetAudioStreamGain(impl->audio,gain),"audio volume");impl->applied_gain=gain;}
        }
        gdl::MasterBus::get().set_paused(paused);
    }
    impl->audio_paused.store(paused,std::memory_order_release);
}
void Platform::title(const std::string &text){check(SDL_SetWindowTitle(impl->window,text.c_str()),"window title");}
void Platform::set_input_without_focus(bool enabled) {
    impl->input_without_focus=enabled;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,enabled||!impl->focus_known?"1":"0");
}
void Platform::hide(){SDL_HideWindow(impl->window);}
void Platform::leave(){
    gdl::MasterBus::get().silence_for_exit();
    hide();
}
void Platform::request_focus() {
    // Windows refuses a plain raise from a process that does not own the
    // foreground (for example when a launcher script started the game); the
    // hint makes SDL use the supported forced path. Failure is not fatal.
    SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW,"1");
    SDL_RaiseWindow(impl->window);
#ifdef _WIN32
    // Still not in front (the player clicked or typed elsewhere while the game loaded, so the launch's foreground
    // right lapsed): one synthesized Alt tap makes this process the last to receive input, which Windows accepts.
    if(const auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(impl->window),SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
       hwnd&&GetForegroundWindow()!=hwnd) {
        INPUT alt[2]{};
        alt[0].type=alt[1].type=INPUT_KEYBOARD;alt[0].ki.wVk=alt[1].ki.wVk=VK_MENU;alt[1].ki.dwFlags=KEYEVENTF_KEYUP;
        SendInput(2,alt,sizeof(INPUT));
        SetForegroundWindow(hwnd);
    }
#endif
}
PlatformAudioDiagnostics Platform::audio_diagnostics()const{std::lock_guard lock(impl->audio_feed_mutex);return impl->audio_stats;}
void Platform::show_error(const std::string &title,const std::string &text) noexcept {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,title.c_str(),text.c_str(),nullptr);
}
uint32_t Platform::attach_virtual_gamepad() {
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id=0xf00d;desc.product_id=0x52d3;
    desc.naxes=SDL_GAMEPAD_AXIS_COUNT;desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
    desc.axis_mask=(1u<<SDL_GAMEPAD_AXIS_COUNT)-1;desc.button_mask=(1u<<SDL_GAMEPAD_BUTTON_COUNT)-1;
    desc.name="GDL diagnostic virtual controller";
    const SDL_JoystickID id=SDL_AttachVirtualJoystick(&desc);
    if(!id)throw std::runtime_error(std::string("attach virtual controller: ")+SDL_GetError());
    SDL_Joystick *joystick=SDL_OpenJoystick(id);
    if(!joystick){const std::string reason=SDL_GetError();SDL_DetachVirtualJoystick(id);throw std::runtime_error("open virtual controller: "+reason);}
    impl->virtual_pads.emplace_back(id,joystick);
    for(int axis=0;axis<SDL_GAMEPAD_AXIS_COUNT;++axis) {
        const bool trigger=axis==SDL_GAMEPAD_AXIS_LEFT_TRIGGER||axis==SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
        SDL_SetJoystickVirtualAxis(joystick,axis,trigger?Sint16(-32768):Sint16(0));
    }
    return id;
}
void Platform::detach_virtual_gamepad(uint32_t id) {
    auto &pads=impl->virtual_pads;
    for(auto it=pads.begin();it!=pads.end();++it)if(it->first==id){
        if(it->second)SDL_CloseJoystick(it->second);
        SDL_DetachVirtualJoystick(it->first);
        pads.erase(it);return;
    }
    throw std::runtime_error("detach: unknown virtual controller");
}
void Platform::set_virtual_button(uint32_t id,int button,bool down) {
    for(auto &v:impl->virtual_pads)if(v.first==id){check(SDL_SetJoystickVirtualButton(v.second,button,down),"virtual button");return;}
    throw std::runtime_error("unknown virtual controller");
}
void Platform::set_game_status(uint32_t status){impl->game_status.store(status,std::memory_order_relaxed);}
void Platform::set_select_players(uint32_t packed){impl->select_players.store(packed,std::memory_order_relaxed);}
unsigned Platform::config_player(unsigned slot)const{return slot<4?impl->cfg_route[slot]:0u;}
void Platform::set_hint_players(const std::array<int,4> &health,unsigned in_level,unsigned cards){
    for(size_t p=0;p<4;++p)impl->player_health[p].store(health[p],std::memory_order_relaxed);
    impl->level_players.store(in_level&15u,std::memory_order_relaxed);
    impl->card_players.store(cards&15u,std::memory_order_relaxed);
}
void Platform::note_health_refusal(int player,int price,int gold){
    impl->refusal_player.store(player,std::memory_order_relaxed);impl->refusal_price.store(price,std::memory_order_relaxed);
    impl->refusal_gold.store(gold,std::memory_order_relaxed);impl->refusal_serial.fetch_add(1,std::memory_order_release);
}
void Platform::set_health_offer(int price,const std::array<int,4> &gold){
    impl->health_price.store(price,std::memory_order_relaxed);
    for(size_t p=0;p<4;++p)impl->player_gold[p].store(gold[p],std::memory_order_relaxed);
}
uint32_t Platform::game_status()const{return impl->game_status.load(std::memory_order_relaxed);}
void Platform::show_title(){
    if(impl->menu->is_open()&&impl->menu->close())impl->finish_menu_close();
    impl->front.show_title();impl->release_latch=true;
    std::cout<<"Front end: title screen shown"<<std::endl;
}
void Platform::hide_front_end(){if(impl->front.active()){impl->front.hide();impl->release_latch=true;}}
FrontEndScreen Platform::front_end_screen()const{return impl->front.screen();}
bool Platform::title_menu_shown()const{return impl->front.screen()==FrontEndScreen::Title&&!impl->front.asleep();}
bool Platform::front_end_confirming()const{return impl->front.confirming();}
std::string Platform::front_end_selection()const{return impl->front.selected_label();}
void Platform::set_front_end_status(const std::string &text){impl->front.set_status(text);}
FrontEndAction Platform::take_front_end_action(){const auto action=impl->front_action;impl->front_action=FrontEndAction::None;return action;}
int Platform::front_end_player()const{return impl->front.player();}
// ---- Couch join and transitions (agent frontend_join).
std::vector<JoinRequest> Platform::take_title_joins(){auto joins=std::move(impl->title_joins);impl->title_joins.clear();return joins;}
void Platform::set_title_join_progress(int joining){impl->title_joining=joining;}
void Platform::release_title_join(int player){impl->front.release_join(player);}
void Platform::hold_title_start(bool on){impl->front.hold_start(on);}
void Platform::request_split_off(){Impl::split_off_request.store(true);}
void Platform::set_split_mode(bool on) {
    Impl::split_off_request.store(false);   // this later choice supersedes a pending request
    if(Impl::split_mode.exchange(on)==on)return;
    if(on&&impl->stock_view){impl->toggle_stock_view();return;}   // back to the player's settings (re-applied with the scene renderer)
    if(impl->presenter)impl->apply_presentation_stages(impl->settings);
}
bool Platform::front_end_start_black()const{return impl->front.start_black();}
std::string Platform::front_end_transition(float *progress)const{return impl->front.transition_phase(progress);}
std::array<JoinSlot,4> Platform::title_join_slots()const{return impl->front.join_slots();}
bool Platform::multiplayer_synchronizing()const{const auto *m=impl->shared_multiplayer();return m&&m->synchronizing();}
void Platform::multiplayer_checkpoint_work(const std::function<std::vector<uint8_t>()>& capture,
                                          const std::function<void(const std::vector<uint8_t>&)>& restore) {
    if(auto *m=impl->shared_multiplayer())m->checkpoint_work(capture,restore);
}
bool Platform::multiplayer_active()const{const auto *m=impl->shared_multiplayer();return m&&m->active();}
bool Platform::multiplayer_launched()const{const auto *m=impl->shared_multiplayer();return m&&m->launched();}
unsigned Platform::multiplayer_local_player()const{const auto *m=impl->shared_multiplayer();return m?m->local_player():0;}
std::uint16_t Platform::multiplayer_local_players()const{const auto *m=impl->shared_multiplayer();return m?m->local_player_mask():0;}
int Platform::seat_of_controller(int controller)const{return impl->online_seat(controller);}
int Platform::controller_of_seat(unsigned seat)const{return impl->controller_of_seat(seat);}
bool Platform::multiplayer_hosting()const{const auto *m=impl->shared_multiplayer();return m&&m->hosting();}
void Platform::note_companions_leaving(){impl->companions_leaving_note.store(true);}
void Platform::set_ai_seats(std::uint8_t seats){impl->ai_seats.store(seats&0xFu,std::memory_order_relaxed);}
void Platform::companion_cues(unsigned rally_mask,unsigned victory_mask,bool directed) {
    if((rally_mask||victory_mask)&&!impl->stock_view)
        impl->companion_cue.signal(rally_mask,victory_mask,SDL_GetTicks(),directed);
}
unsigned Platform::local_human_seats()const{
    const unsigned local=multiplayer_active()?multiplayer_local_players():0xFu;
    return local&~unsigned(impl->ai_seats.load(std::memory_order_relaxed));
}
bool Platform::take_multiplayer_launch() {
    if(!impl->multiplayer)return false;
    const bool requested=impl->multiplayer->take_launch_request();
    if(requested)impl->screen.reset();
    return requested;
}
std::optional<std::array<PadState,4>> Platform::multiplayer_inputs(
    std::uint64_t tick,const std::array<PadState,4>& local_pads,std::uint16_t *active_players) {
    auto *m=impl->shared_multiplayer();
    if(!m||!m->active())return std::array<PadState,4>{};
    const auto inputs=m->advance(tick,local_pads);
    if(!inputs)return std::nullopt;
    if(active_players)*active_players=inputs->active_players;
    return inputs->pads;
}
std::int64_t Platform::multiplayer_take_clock_nudge_us(){auto *m=impl->shared_multiplayer();return m?m->take_clock_nudge_us():0;}
void Platform::request_capture(const std::string &path){impl->capture_path=path;}
void Platform::set_movie_shown(const MovieShown &shown){impl->movies->submit(shown);}
std::string Platform::movie_showing() const {return impl->movies->showing();}
void Platform::set_title_continue(const std::string &name){impl->front.set_continue(name);}
void Platform::open_multiplayer_screen(){impl->open_multiplayer();}
void Platform::play_ui_sound(UiSound sound){impl->ui_sounds.play(sound,impl->settings.volume);}
void Platform::set_multiplayer_wake(std::function<void()> wake){
    impl->multiplayer_wake=std::move(wake);
    if(impl->multiplayer)impl->multiplayer->set_network_wake(impl->multiplayer_wake);
}
void Platform::set_multiplayer_seat_sink(std::function<void(const std::vector<uint8_t>&)> sink){
    impl->seat_sink=std::move(sink);
    if(impl->multiplayer)impl->multiplayer->set_seat_table_sink(impl->seat_sink);
}
void Platform::show_screen(std::shared_ptr<HostScreen> screen){
    ImGui::SetCurrentContext(impl->imgui);
    auto &io=ImGui::GetIO();io.ClearEventsQueue();io.ClearInputKeys();io.ClearInputMouse();ImGui::ClearActiveID();
    impl->screen=std::move(screen);impl->release_latch=true;
}
bool Platform::screen_active()const{return bool(impl->screen);}
bool Platform::bestiary_open()const{return dynamic_cast<BestiaryScreen*>(impl->screen.get())!=nullptr;}
void Platform::set_data_folder(const std::string &folder){
    impl->data_folder=folder;
}
uint32_t Platform::attach_virtual_gamepad(const std::string &style) {
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
    // Vendor/product of real pads, so SDL reports their type (prompts, players screen).
    if(style=="xbox"){desc.vendor_id=0x045e;desc.product_id=0x02ea;desc.name="GDL virtual Xbox controller";}
    else if(style=="playstation"){desc.vendor_id=0x054c;desc.product_id=0x09cc;desc.name="GDL virtual PlayStation controller";}
    else if(style=="nintendo"){desc.vendor_id=0x057e;desc.product_id=0x2009;desc.name="GDL virtual Nintendo controller";}
    else return attach_virtual_gamepad();
    desc.naxes=SDL_GAMEPAD_AXIS_COUNT;desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
    desc.axis_mask=(1u<<SDL_GAMEPAD_AXIS_COUNT)-1;desc.button_mask=(1u<<SDL_GAMEPAD_BUTTON_COUNT)-1;
    const SDL_JoystickID id=SDL_AttachVirtualJoystick(&desc);
    if(!id)throw std::runtime_error(std::string("attach virtual controller: ")+SDL_GetError());
    SDL_Joystick *joystick=SDL_OpenJoystick(id);
    if(!joystick){const std::string reason=SDL_GetError();SDL_DetachVirtualJoystick(id);throw std::runtime_error("open virtual controller: "+reason);}
    impl->virtual_pads.emplace_back(id,joystick);
    for(int axis=0;axis<SDL_GAMEPAD_AXIS_COUNT;++axis) {
        const bool trigger=axis==SDL_GAMEPAD_AXIS_LEFT_TRIGGER||axis==SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
        SDL_SetJoystickVirtualAxis(joystick,axis,trigger?Sint16(-32768):Sint16(0));
    }
    return id;
}
void Platform::open_host_screen(const std::string &action){
    if(action=="close"){SDL_Event e{};e.type=SDL_EVENT_QUIT;SDL_PushEvent(&e);return;}   // scripted tests: the player closes the window
    impl->host_action(action);
}
std::string Platform::players_screen_slots()const{
    if(auto *ps=dynamic_cast<PlayersScreen*>(impl->screen.get())){std::string s;for(auto &x:ps->slots())s+=(x.empty()?"-":"x");return s;}
    return {};
}
void *Platform::native_window()const{return impl->window;}
void Platform::pulse_operator_test(unsigned ms){impl->operator_pulse_until=SDL_GetTicks()+ms;std::cout<<"Operator test switch pressed for "<<ms<<" ms (Gameplay page)"<<std::endl;}
void Platform::rumble(int player,float low,float high,unsigned ms,RumbleKind kind){
    // Any thread (the simulation thread reports game events): queued, played by pump() on the UI thread.
    if(player<0||player>3||!(impl->rumble_kinds.load(std::memory_order_relaxed)&uint32_t(kind)))return;
    const uint32_t l=uint32_t(std::clamp(low,0.0f,1.0f)*255.0f),h=uint32_t(std::clamp(high,0.0f,1.0f)*255.0f),t=std::min(ms,65535u);
    auto &slot=impl->rumble_requests[size_t(player)];
    uint32_t old=slot.load(std::memory_order_relaxed),packed;
    do {   // merge with a request not yet played: the stronger of each motor, the longer time
        packed=(std::max(l,old>>24)<<24)|(std::max(h,(old>>16)&255u)<<16)|std::max(t,old&0xFFFFu);
    } while(!slot.compare_exchange_weak(old,packed?packed:1u,std::memory_order_acq_rel,std::memory_order_relaxed));
}
void Platform::set_virtual_axis(uint32_t id,int axis,int16_t value) {
    for(auto &v:impl->virtual_pads)if(v.first==id){check(SDL_SetJoystickVirtualAxis(v.second,axis,value),"virtual axis");return;}
    throw std::runtime_error("unknown virtual controller");
}
}
