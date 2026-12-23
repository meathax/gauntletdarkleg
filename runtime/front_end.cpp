#include "front_end.h"
#include "attract_director.h"
#include "gpu/presenter_picture.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "ui.h"
#include "ui/layout.h"
#include "ui/loading_text.h"
#include "imgui.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace gdl {
namespace {
namespace theme=menu_theme;
int style_of(SDL_JoystickID id){
    switch(SDL_GetGamepadTypeForID(id)){
    case SDL_GAMEPAD_TYPE_PS3:case SDL_GAMEPAD_TYPE_PS4:case SDL_GAMEPAD_TYPE_PS5:return 1;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:return 2;
    case SDL_GAMEPAD_TYPE_XBOX360:case SDL_GAMEPAD_TYPE_XBOXONE:return 0;
    default:return 3;
    }
}
ImU32 alpha(ImU32 color,float a){
    const unsigned value=unsigned(std::clamp(a,0.0f,1.0f)*float((color>>IM_COL32_A_SHIFT)&0xFF)+0.5f);
    return (color&~IM_COL32_A_MASK)|(value<<IM_COL32_A_SHIFT);
}
bool inside(const std::array<float,4> &r,float x,float y){return x>=r[0]&&x<r[2]&&y>=r[1]&&y<r[3];}
double now_seconds(){return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
// Input that counts as "someone is there" (a stick resting off-centre or a still mouse does not).
bool is_activity(const SDL_Event &event){
    switch(event.type){
    case SDL_EVENT_KEY_DOWN:case SDL_EVENT_GAMEPAD_BUTTON_DOWN:case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:case SDL_EVENT_FINGER_DOWN:return true;
    case SDL_EVENT_MOUSE_MOTION:return event.motion.xrel!=0||event.motion.yrel!=0;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:return std::abs(int(event.gaxis.value))>=8000;
    default:return false;
    }
}
bool is_input(const SDL_Event &event){
    switch(event.type){
    case SDL_EVENT_KEY_DOWN:case SDL_EVENT_KEY_UP:case SDL_EVENT_TEXT_INPUT:case SDL_EVENT_TEXT_EDITING:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:case SDL_EVENT_GAMEPAD_BUTTON_UP:case SDL_EVENT_GAMEPAD_AXIS_MOTION:
    case SDL_EVENT_MOUSE_MOTION:case SDL_EVENT_MOUSE_BUTTON_DOWN:case SDL_EVENT_MOUSE_BUTTON_UP:case SDL_EVENT_MOUSE_WHEEL:return true;
    default:return false;
    }
}
// Transition lengths in seconds (short on purpose: nothing waits on them).
constexpr double kEnter=0.22,kLeave=0.16,kStartBlack=0.26,kLift=0.45,kExitBlack=0.28,kStaleReady=4.0;
// Count only real scene presents. The renderer also produces black holds
// between installation and the first prepared capture.
constexpr double kBootSettle=0.35,kBootLift=1.0,kCaptureWait=10.0;
// Start Game lift: at most this long in black waiting for the new screen's picture.
constexpr double kAwaitPicture=2.5;
// Quick Join's sparkle when it lights up: this long, and never again within the cooldown.
constexpr float kSparkleLength=1.1f;
constexpr double kSparkleCooldown=45.0;
// A glint sweeping across the word and a few four-point stars twinkling around it (t 0..1).
void sparkle(ImDrawList *list,const ImRect &r,float t,float s,float k){
    const float w=r.GetWidth(),h=r.GetHeight();
    // The sweep: a soft slanted band of light crossing left to right in the first 60%.
    const float sweep=std::clamp(t/0.6f,0.0f,1.0f);
    if(sweep<1.0f){
        const float x=r.Min.x-h+(w+2*h)*sweep,bw=std::max(6.0f,h*0.45f);
        const float a=std::sin(sweep*3.14159f)*0.55f*k;
        const ImU32 on=IM_COL32(255,246,214,int(255*a)),off=IM_COL32(255,246,214,0);
        list->PushClipRect(ImVec2(r.Min.x-4*s,r.Min.y),ImVec2(r.Max.x+4*s,r.Max.y),true);
        list->AddRectFilledMultiColor(ImVec2(x-bw,r.Min.y),ImVec2(x,r.Max.y),off,on,on,off);
        list->AddRectFilledMultiColor(ImVec2(x,r.Min.y),ImVec2(x+bw,r.Max.y),on,off,off,on);
        list->PopClipRect();
    }
    // Stars: fixed spots around the word, each popping in turn.
    static const float spots[6][3]={{0.04f,0.10f,0.00f},{0.30f,-0.18f,0.12f},{0.55f,1.05f,0.22f},{0.78f,0.05f,0.30f},{0.98f,0.70f,0.42f},{0.18f,0.92f,0.50f}};
    for(const auto &p:spots){
        const float u=(t-p[2])/0.45f;
        if(u<=0.0f||u>=1.0f)continue;
        const float g=std::sin(u*3.14159f),R=std::round((4.0f+5.0f*g)*s),r2=std::max(1.0f,R*0.22f);
        const ImVec2 c(r.Min.x+w*p[0],r.Min.y+h*p[1]);
        const ImU32 col=IM_COL32(255,240,196,int(235*g*k)),glow=IM_COL32(255,200,110,int(70*g*k));
        list->AddCircleFilled(c,R*0.75f,glow);
        list->AddQuadFilled(ImVec2(c.x,c.y-R),ImVec2(c.x+r2,c.y),ImVec2(c.x,c.y+R),ImVec2(c.x-r2,c.y),col);
        list->AddQuadFilled(ImVec2(c.x-R,c.y),ImVec2(c.x,c.y-r2),ImVec2(c.x+R,c.y),ImVec2(c.x,c.y+r2),col);
    }
}
// Continuous ambient sparkle while Quick Join is active on the main menu:
// softly twinkling gold stars around the word and a gentle glint sweep every few seconds.
void ambient_sparkle(ImDrawList *list,const ImRect &r,double clock,float s,float k){
    const float w=r.GetWidth(),h=r.GetHeight();
    // Periodic soft glint sweep across the word (1.1s sweep every 3.8s).
    const float cycle=float(std::fmod(clock,3.8));
    if(cycle<1.1f){
        const float sweep=cycle/1.1f;
        const float x=r.Min.x-h+(w+2*h)*sweep,bw=std::max(5.0f,h*0.42f);
        const float a=std::sin(sweep*3.14159f)*0.36f*k;
        const ImU32 on=IM_COL32(255,244,204,int(255*a)),off=IM_COL32(255,244,204,0);
        list->PushClipRect(ImVec2(r.Min.x-4*s,r.Min.y),ImVec2(r.Max.x+4*s,r.Max.y),true);
        list->AddRectFilledMultiColor(ImVec2(x-bw,r.Min.y),ImVec2(x,r.Max.y),off,on,on,off);
        list->AddRectFilledMultiColor(ImVec2(x,r.Min.y),ImVec2(x+bw,r.Max.y),on,off,off,on);
        list->PopClipRect();
    }
    // Gentle twinkling four-point gold stars at staggered phases around the word.
    static const float spots[6][3]={{0.02f,0.14f,0.00f},{0.26f,-0.16f,0.45f},{0.52f,1.02f,0.95f},
                                    {0.76f,0.04f,1.40f},{0.98f,0.68f,1.85f},{0.18f,0.90f,2.20f}};
    for(const auto &p:spots){
        const float phase=float(std::fmod(clock+p[2],2.6))/2.6f;
        if(phase>=0.48f)continue;
        const float g=std::sin((phase/0.48f)*3.14159f);
        const float R=std::round((3.0f+4.2f*g)*s),r2=std::max(1.0f,R*0.22f);
        const ImVec2 c(r.Min.x+w*p[0],r.Min.y+h*p[1]);
        const ImU32 col=IM_COL32(255,242,196,int(215*g*k)),glow=IM_COL32(255,204,108,int(65*g*k));
        list->AddCircleFilled(c,R*0.85f,glow);
        list->AddQuadFilled(ImVec2(c.x,c.y-R),ImVec2(c.x+r2,c.y),ImVec2(c.x,c.y+R),ImVec2(c.x-r2,c.y),col);
        list->AddQuadFilled(ImVec2(c.x-R,c.y),ImVec2(c.x,c.y-r2),ImVec2(c.x+R,c.y),ImVec2(c.x,c.y+r2),col);
    }
}
float smooth(float t){t=std::clamp(t,0.0f,1.0f);return t*t*(3.0f-2.0f*t);}
float ease_out(float t){t=std::clamp(t,0.0f,1.0f);const float u=1.0f-t;return 1.0f-u*u*u;}
// Multiplies the alpha of vertices [first,end) by k and moves them down by dy.
void fade_vertices(ImDrawList *list,int first,float k,float dy){
    if(k>=1.0f&&dy==0.0f)return;
    k=std::clamp(k,0.0f,1.0f);
    for(int i=first;i<list->VtxBuffer.Size;++i){
        auto &v=list->VtxBuffer[i];
        v.col=(v.col&~IM_COL32_A_MASK)|(ImU32(float(v.col>>IM_COL32_A_SHIFT)*k+0.5f)<<IM_COL32_A_SHIFT);
        v.pos.y+=dy;
    }
}
// The four heroes' colours as the arcade uses them for players 1-4: yellow, blue, red, green.
constexpr ImU32 kHero[4]={IM_COL32(232,192,72,255),IM_COL32(86,132,226,255),IM_COL32(212,70,58,255),IM_COL32(82,178,98,255)};
}

double FrontEnd::slowmo(){
    static const double value=[]{const char *v=std::getenv("GDL_FRONT_END_SLOWMO");return v&&*v?std::clamp(std::atof(v),1.0,60.0):1.0;}();
    return value;
}
float FrontEnd::Ramp::value(double now) const {
    if(length<=0||now>=t0+length)return to;
    if(now<=t0)return from;
    return from+(to-from)*smooth(float((now-t0)/length));
}
double FrontEnd::idle_seconds(){
    static const double value=[]{const char *v=std::getenv("GDL_FRONT_END_IDLE");return v&&*v?std::max(0.0,std::atof(v)):0.0;}(); // 0 = menus never fade away for idleness (user, 2026-12-04)
    return value;
}
bool FrontEnd::idle_hidden() const {
    const double limit=idle_seconds();
    return limit>0&&screen_==FrontEndScreen::Title&&ready_&&!confirm_&&!starting_&&!join_.any_claimed()&&(boot_asleep_||now_seconds()-last_input_>=limit);
}
void FrontEnd::set_game_ready(bool ready){
    const double now=now_seconds();
    if(ready&&!ready_&&screen_==FrontEndScreen::Title){
        visible_=1;
        last_input_=last_draw_=now;
        if(!hold_black_)enter_at_=now;
    }
    if(!ready)seen_not_ready_=true;
    ready_=ready;
    // Black until the arcade shows its attract (start-up, Exit to Menu), then lift it.
    if(hold_black_&&ready_&&(seen_not_ready_||now-hold_since_>kStaleReady*slowmo())){
        if(boot_gate_){
            namespace pic=gpu::picture;
            const auto scene=pic::scene_startup.load();
            if(boot_ready_at_<=0){boot_ready_at_=now;boot_b_=pic::shown_b.load(std::memory_order_acquire);}
            if(scene==pic::SceneStartup::Preparing){
                boot_installed_at_=boot_b_seen_=0;
                return;
            }
            if(scene==pic::SceneStartup::Installed){
                if(boot_installed_at_<=0)boot_installed_at_=now;
                const uint64_t b=pic::shown_b.load(std::memory_order_acquire);
                if(b!=boot_b_&&boot_b_seen_<=0)boot_b_seen_=now;
                if(boot_b_seen_<=0||now-boot_b_seen_<kBootSettle||b<boot_b_+3||
                   pic::shown_scene.load(std::memory_order_acquire).captures<3){
                    // No captures after installation: keep Options accessible
                    // over the presenter's hold. Never time out a shader build.
                    if(now-boot_installed_at_<kCaptureWait)return;
                    std::fprintf(stderr,"Front end: no steady scene picture after %.0f s, releasing menu\n",kCaptureWait);
                }
            }
            boot_gate_=false;
            std::printf("Front end: launch picture ready after %.0f ms (%s); fading in\n",(now-boot_ready_at_)*1000.0,
                        scene==pic::SceneStartup::Installed?"scene renderer":scene==pic::SceneStartup::Failed?"renderer failed":"arcade");std::fflush(stdout);
        }
        const double lift=(boot_lift_pending_?kBootLift:kLift)*slowmo();boot_lift_pending_=false;
        hold_black_=false;
        curtain_.start(1.0f,0.0f,now,lift);
        enter_at_=now+0.12*slowmo();
        last_input_=last_draw_=now;
    }
}
void FrontEnd::touch(){last_input_=now_seconds();boot_asleep_=false;}
void FrontEnd::show_title(){
    const double now=now_seconds();
    const bool from_black=exiting_||curtain_.value(now)>0.5f||!ready_;
    screen_=FrontEndScreen::Title;split_picker_=false;confirm_=false;cursor_=0;highlight_=0;player_=0;in_play_=false;
    status_.clear();pending_=FrontEndAction::None;
    visible_=1;last_input_=last_draw_=now;
    rects_.clear();confirm_rects_.clear(); // hit boxes of another screen's items
    stick_held_.clear();update_rect_={};update_hot_=false;
    join_.reset();menu_pad_=0;starting_=false;leaving_=FrontEndScreen::None;await_picture_=false;
    enter_at_=now;
    if(from_black){
        // Exit to Menu: the status word still says "attract ready" until the restart is seen.
        hold_black_=true;hold_since_=now;seen_not_ready_=!exiting_;
        curtain_.set(1.0f);
    }
    exiting_=false;
}
void FrontEnd::show_pause(int player,bool in_play){
    const double now=now_seconds();
    screen_=FrontEndScreen::Pause;confirm_=false;cursor_=0;highlight_=0;player_=std::clamp(player,0,3);in_play_=in_play;
    status_.clear();pending_=FrontEndAction::None;
    visible_=1;last_input_=last_draw_=now;
    rects_.clear();confirm_rects_.clear();
    stick_held_.clear();update_rect_={};update_hot_=false;
    leaving_=FrontEndScreen::None;exiting_=false;starting_=false;enter_at_=now;
    curtain_.set(0.0f);hold_black_=false;await_picture_=false;
}
void FrontEnd::hide(){
    const double now=now_seconds();
    if(screen_!=FrontEndScreen::None&&!exiting_){
        leaving_=screen_;left_at_=now;leaving_starting_=starting_;
        if(starting_){
            // Start Game: the arcade reports its new screen before it has drawn it; the presenter shows the frozen attract
            // frame meanwhile (measured 0.5 s, build/agent_transitions). The black stays until the new picture is there.
            await_picture_=true;await_since_=now;await_takes_=gpu::picture::shown_b.load(std::memory_order_acquire);
            lift_when_ready(now);
        }else if(hold_black_)curtain_.start(curtain_.value(now),0.0f,now,kLift*slowmo());
    }else leaving_=FrontEndScreen::None;
    hold_black_=false;screen_=FrontEndScreen::None;confirm_=false;starting_=false;
}
void FrontEnd::replay_enter(){stick_held_.clear();enter_at_=now_seconds();}
void FrontEnd::skip_launch_gate(){boot_loading_=false;boot_gate_=false;boot_asleep_=false;boot_lift_pending_=false;hold_black_=false;curtain_.set(0.0f);ready_=true;visible_=1;enter_at_=last_input_=now_seconds();}
bool FrontEnd::launch_revealed() const {
    return screen_==FrontEndScreen::Title&&ready_&&!hold_black_&&!boot_gate_&&curtain_.value(now_seconds())<0.98f;
}
bool FrontEnd::title_menu_revealed() const {
    return screen_==FrontEndScreen::Title&&ready_&&!hold_black_&&!boot_gate_&&now_seconds()>=enter_at_;
}
// The title has no player-slot plaques: nothing reserves space beside the picture.
FrontEnd::SlotArea FrontEnd::slot_area(float) const {return {};}
bool FrontEnd::transition_active() const {
    const double now=now_seconds();
    if(hold_black_||await_picture_||curtain_.value(now)>0.002f)return true;
    if(leaving_==FrontEndScreen::None)return false;
    return now-left_at_<(leaving_starting_?kLift:kLeave)*slowmo();
}
bool FrontEnd::picture_ready(double now) const {
    namespace pic=gpu::picture;
    const double waited=now-await_since_;
    if(waited>=kAwaitPicture*slowmo())return true;
    const int64_t t=pic::now_ns(),since_ns=t-int64_t(waited*1e9);
    // A load can leave the last capture over a second old. While the scene
    // source owns presentation, wait for it even across that silence. Require
    // an in-game screen (not an attract screen such as the high-score table) other than the one Start Game was chosen
    // on. Repeated presents of the same capture or of the outgoing attract do not count.
    if(pic::b_suppresses_a.load(std::memory_order_acquire)||pic::taken_ns.load(std::memory_order_relaxed)>since_ns-1000000000){
        const auto shown=pic::shown_scene.load(std::memory_order_acquire);
        return (shown.state&0xC000u)==0x4000u&&shown.state!=start_picture_state_&&shown.captures>=2&&
               pic::shown_b.load(std::memory_order_acquire)>=await_takes_+2;
    }
    // The arcade scanout only (source A): the game stops drawing while it loads the new screen (attract frames still
    // arrive for up to a quarter second after the request, measured): the first new frame after that pause.
    if(pic::a_content_ns.load(std::memory_order_relaxed)>since_ns-1000000000)return pic::a_resume_ns.load(std::memory_order_relaxed)>since_ns;
    return true;   // no presenter information (SDL renderer path): lift at once, as before
}
void FrontEnd::lift_when_ready(double now){
    if(!await_picture_||!picture_ready(now))return;
    await_picture_=false;
    std::printf("Front end: the new screen is on the picture after %.0f ms; the black lifts\n",(now-await_since_)*1000.0);std::fflush(stdout);
    left_at_=now;
    curtain_.start(curtain_.value(now),0.0f,now,kLift*slowmo());
}
std::string FrontEnd::transition_phase(float *progress) const {
    const double now=now_seconds();
    auto ramp=[&](const Ramp &r){return r.length>0?float(std::clamp((now-r.t0)/r.length,0.0,1.0)):1.0f;};
    float p=1;std::string name;
    if(exiting_){name="exit_black";p=ramp(curtain_);}
    else if(hold_black_){name="boot_black";p=0;}
    else if(active()&&starting_){name=curtain_.done(now)?"start_hold":"start_black";p=ramp(curtain_);}
    else if(await_picture_){name="start_hold";p=1;}
    else if(!active()&&leaving_!=FrontEndScreen::None&&transition_active()){
        name=leaving_starting_?"start_lift":"leave";
        p=float(std::clamp((now-left_at_)/((leaving_starting_?kLift:kLeave)*slowmo()),0.0,1.0));
    }
    else if(active()&&!curtain_.done(now)){name="lift";p=ramp(curtain_);}
    else if(active()&&now-enter_at_<kEnter*slowmo()){name="enter";p=float(std::clamp((now-enter_at_)/(kEnter*slowmo()),0.0,1.0));}
    if(progress)*progress=p;
    return name;
}
FrontEndAction FrontEnd::take_action(){
    // Exit to Menu: the board reset is asked for once the picture is black.
    if(exiting_&&pending_==FrontEndAction::None&&screen_==FrontEndScreen::Pause&&curtain_.done(now_seconds())&&curtain_.to==1.0f)
        {pending_=FrontEndAction::ExitToMenu;curtain_.to=1.001f;} // asked once; show_title() follows
    const auto action=pending_;pending_=FrontEndAction::None;return action;
}
std::vector<FrontEnd::Item> FrontEnd::items() const {
    std::vector<Item> list;
    const FrontEndScreen which=active()?screen_:leaving_;
    if(which==FrontEndScreen::Title){
        if(split_picker_){
            if(!continue_.empty())list.push_back({FrontEndAction::ContinueSplit,"Play Split Screen",continue_});
            list.push_back({FrontEndAction::NewSplit,"New Profile","Split Screen"});
            list.push_back({FrontEndAction::LoadSplit,"Load Profile","Split Screen"});
            list.push_back({FrontEndAction::SplitBack,"Back",""});
            return list;
        }
        // The single save (docs/save_game.md): Play (Continue: the last hero played) left of New Profile.
        if(!continue_.empty())list.push_back({FrontEndAction::Continue,"Play",continue_});
        // Split screen (experimental): Play with one camera and one pane per local player (runtime/splitscreen.h).
        // Its views are drawn by the scene renderer: not offered where the build has none (Linux, macOS), where it would
        // run the per-player cameras behind one shared picture.
        list.push_back({FrontEndAction::NewGame,"New Profile",""});
        list.push_back({FrontEndAction::LoadGame,"Load Profile",""});
        if(pc_menu_host_info().gpu_pipeline)list.push_back({FrontEndAction::SplitPicker,"Split Screen","Beta"});
        list.push_back({FrontEndAction::Companions,"Companions",!companion_capacity_?"Full":companion_count_?
            std::to_string(companion_count_)+" of "+std::to_string(companion_capacity_)+" ready":"Add heroes"});
        list.push_back({FrontEndAction::Multiplayer,"Multiplayer",""});
        list.push_back({FrontEndAction::QuickJoin,"Quick Join","",quick_join_ready()});
        list.push_back({FrontEndAction::HallOfHeroes,"Hall of Heroes",""});
        list.push_back({FrontEndAction::Achievements,"Achievements",""});
        list.push_back({FrontEndAction::Options,"Options",""});
        list.push_back({FrontEndAction::Exit,"Exit",""});
    }else if(which==FrontEndScreen::Pause){
        list.push_back({FrontEndAction::Resume,"Resume",""});
        // AI companions play offline only: a party's pause menu has no row, shortcut or prompt for them.
        if(!party_)list.push_back({FrontEndAction::Companions,"Companions",
            companion_capacity_?"("+std::to_string(companion_count_)+"/"+std::to_string(companion_capacity_)+")":"(Full)"});
        list.push_back({FrontEndAction::Achievements,"Achievements",""});
        list.push_back({FrontEndAction::Options,"Options",""});
        if(split_&&!party_)list.push_back({FrontEndAction::CoopOptions,"Local Co-op",""});
        if(party_&&guest_controller_>0) {   // a local guest: their own seat only; the PC's player keeps the party
            list.push_back({FrontEndAction::DropOut,"Drop Out",""});
        } else {
            list.push_back({FrontEndAction::ExitToMenu,party_?"Leave Party":"Exit to Menu",""});
            list.push_back({FrontEndAction::Multiplayer,"Multiplayer Party",""});
        }
    }
    return list;
}
void FrontEnd::set_continue(std::string name){
    // Play comes and goes at the top of the title's list (the first hero made, the last one deleted): the cursor stays on
    // its item instead of slipping to the neighbour. On the top item it stays at the top.
    const bool shifts=active()&&screen_==FrontEndScreen::Title&&continue_.empty()!=name.empty();
    const auto before=shifts?items():std::vector<Item>{};
    continue_=std::move(name);
    if(!shifts||cursor_<=0||cursor_>=int(before.size()))return;
    const auto chosen=before[size_t(cursor_)].action;
    const auto after=items();
    for(size_t i=0;i<after.size();++i)if(after[i].action==chosen){cursor_=int(i);highlight_=float(i);break;}
}
void FrontEnd::focus_play(){
    if(screen_==FrontEndScreen::Title||screen_==FrontEndScreen::Pause){
        cursor_=0;highlight_=0;status_.clear();
    }
}
int FrontEnd::start_item() const {
    if(screen_!=FrontEndScreen::Title)return -1;
    const auto list=items();
    for(size_t i=0;i<list.size();++i)if(list[i].action==FrontEndAction::StartGame)return int(i);
    return -1;
}
std::string FrontEnd::selected_label() const {
    if(confirm_)return confirm_cursor_==0?"Exit to Menu (confirm)":"Keep Playing (confirm)";
    const auto list=items();
    if(cursor_<0||cursor_>=int(list.size()))return {};
    const auto &item=list[size_t(cursor_)];
    return (item.action==FrontEndAction::Continue||item.action==FrontEndAction::ContinueSplit)&&!item.detail.empty()?item.label+"  \xC2\xB7  "+item.detail:item.label;
}
void FrontEnd::move(int direction){
    if(confirm_){
        const int next=direction<0?0:1;
        if(next!=confirm_cursor_)play(UiSound::Move);
        confirm_cursor_=next;return;
    }
    const auto entries=items();
    const int count=int(entries.size());
    if(!count)return;
    if(cursor_>=0&&cursor_<count&&entries[size_t(cursor_)].action==FrontEndAction::QuickJoin)status_.clear();
    cursor_=(cursor_+direction+count)%count;
    moved_at_=ImGui::GetCurrentContext()?ImGui::GetTime():0.0;
    play(UiSound::Move);
}
const JoinPadInfo *FrontEnd::pad_info(uint32_t id) const {
    for(const auto &p:join_context_.pads)if(p.id==id)return &p;
    return nullptr;
}
void FrontEnd::begin_start(){
    pending_=FrontEndAction::StartGame;status_.clear();
    if(starting_)return;
    starting_=true;
    const double now=now_seconds();
    const float from=std::max(curtain_.value(now),std::clamp(attract_curtain().value(),0.0f,1.0f));
    curtain_.start(from,1.0f,now,from>=0.999f?0.0:kStartBlack*slowmo());
    start_picture_state_=gpu::picture::state.load(std::memory_order_relaxed);await_picture_=false;
    start_hold_id_=from<0.05f?gpu::picture::request_hold():0;start_hold_at_=now;   // seamless start: the fly-over is held, not blacked out
}
bool FrontEnd::join_pad(uint32_t id){
    const JoinPadInfo *info=pad_info(id);
    const auto result=join_.claim_pad(join_context_.devices,id,info?info->key:std::string(),info?info->name:std::string("Controller"),now_seconds(),info?info->short_name:std::string());
    if(result.slot<0){
        status_="Every player slot is taken or kept for another controller.";
        play(UiSound::Back);
        return true;
    }
    if(result.fresh){play(UiSound(int(UiSound::Join1)+result.slot));begin_start();}
    return true;
}
bool FrontEnd::join_keyboard(int player){
    const auto result=join_.claim_keyboard(player,now_seconds());
    if(result.slot<0)return false;
    if(result.fresh){play(UiSound(int(UiSound::Join1)+result.slot));begin_start();}
    return true;
}
void FrontEnd::hold_start(bool on){
    const double now=now_seconds();
    if(on){
        status_.clear();
        if(starting_)return;
        starting_=true;
        const float from=std::max(curtain_.value(now),std::clamp(attract_curtain().value(),0.0f,1.0f));
        curtain_.start(from,1.0f,now,from>=0.999f?0.0:kStartBlack*slowmo());
        start_picture_state_=gpu::picture::state.load(std::memory_order_relaxed);await_picture_=false;
        start_hold_id_=from<0.05f?gpu::picture::request_hold():0;start_hold_at_=now;   // seamless start: the fly-over is held, not blacked out
        return;
    }
    if(starting_&&!join_.any_claimed()){
        starting_=false;
        curtain_.start(curtain_.value(now),0.0f,now,kLift*slowmo());
        enter_at_=now;
    }
}
bool FrontEnd::start_black() const {
    return !starting_||(curtain_.done(now_seconds())&&curtain_.to>=1.0f);
}
void FrontEnd::update_join(int joining,uint32_t status){join_.update(joining,status,now_seconds());}
void FrontEnd::release_join(int player){
    join_.release(player,now_seconds());
    // Nobody left joining: the title comes back out of the black.
    if(starting_&&!join_.any_claimed()){
        starting_=false;
        const double now=now_seconds();
        curtain_.start(curtain_.value(now),0.0f,now,kLift*slowmo());
        enter_at_=now;
    }
}
void FrontEnd::choose(FrontEndAction action,uint32_t pad,bool from_pad){
    if(action==FrontEndAction::SplitBack){back();return;}
    if(action==FrontEndAction::SplitPicker){
        split_picker_=true;cursor_=0;highlight_=0;rects_.clear();status_.clear();
        moved_at_=ImGui::GetCurrentContext()?ImGui::GetTime():0.0;play(UiSound::Select);return;
    }
    if(confirm_){
        confirm_=false;
        if(confirm_cursor_==0){
            // Fade to black, then the board reset (take_action).
            exiting_=true;play(UiSound::Select);
            const double now=now_seconds();
            curtain_.start(curtain_.value(now),1.0f,now,kExitBlack*slowmo());
        }else play(UiSound::Back);
        return;
    }
    if(action==FrontEndAction::ExitToMenu){confirm_=true;confirm_cursor_=1;play(UiSound::Select);return;}
    if(action==FrontEndAction::QuickJoin&&!quick_join_ready()){
        // Greyed: nothing happens but a word on why (it lights up by itself once a game is open).
        status_=presence_.shown?"No open online games right now.":"Online play is not connected.";
        play(UiSound::Back);return;
    }
    if(action==FrontEndAction::QuickJoin||(action==FrontEndAction::Multiplayer&&screen_==FrontEndScreen::Title)){status_.clear();chooser_pad_=from_pad?pad:0;}
    if(action==FrontEndAction::StartGame&&join_context_.enabled){
        // Start Game is a join: by the controller that chose it, else keyboard player 1.
        if(from_pad)join_pad(pad);else join_keyboard(0);
        return;
    }
    if(action==FrontEndAction::Continue||action==FrontEndAction::ContinueSplit||action==FrontEndAction::NewGame||action==FrontEndAction::LoadGame||
       action==FrontEndAction::NewSplit||action==FrontEndAction::LoadSplit)
        chooser_pad_=from_pad?pad:0;
    if(action==FrontEndAction::Resume)play(UiSound::Back);
    else if(action!=FrontEndAction::None)play(UiSound::Select);
    pending_=action;
}
void FrontEnd::back(){
    if(confirm_){confirm_=false;play(UiSound::Back);return;}
    if(screen_==FrontEndScreen::Title&&split_picker_){
        split_picker_=false;rects_.clear();status_.clear();
        const auto entries=items();
        for(size_t i=0;i<entries.size();++i)if(entries[i].action==FrontEndAction::SplitPicker)cursor_=int(i);
        highlight_=float(cursor_);moved_at_=ImGui::GetCurrentContext()?ImGui::GetTime():0.0;play(UiSound::Back);return;
    }
    if(screen_==FrontEndScreen::Pause){pending_=FrontEndAction::Resume;play(UiSound::Back);return;}
    // Title: Back moves to Exit (it never quits by itself).
    const auto list=items();
    for(size_t i=0;i<list.size();++i)if(list[i].action==FrontEndAction::Exit&&cursor_!=int(i)){cursor_=int(i);play(UiSound::Back);}
}
// Y / U / click on the title's update card: the release's page in the player's browser.
void FrontEnd::open_update_page(){
    if(screen_!=FrontEndScreen::Title||!update_available_||confirm_||starting_||exiting_)return;
    if(update_url_.rfind("https://github.com/",0)!=0)return; // only ever the project's own release page
    const double now=now_seconds();
    if(now-update_opened_at_<1.5)return;                     // one page per press, not one per double tap
    update_open_ok_=SDL_OpenURL(update_url_.c_str());
    update_opened_at_=now;
    play(update_open_ok_?UiSound::Select:UiSound::Back);
}

bool FrontEnd::process_event(const SDL_Event &event){
    if(!active())return false;
    // Do not activate invisible title choices while the first scene loads.
    if(screen_==FrontEndScreen::Title&&boot_gate_&&hold_black_&&
       gpu::picture::scene_startup.load()!=gpu::picture::SceneStartup::Inactive)return is_input(event);
    // Fading to black for Exit to Menu: the choice is made, nothing else is taken.
    if(exiting_)return is_input(event);
    if(is_activity(event)){
        const bool asleep=idle_hidden();
        touch();
        if(asleep)return true; // the first input only brings the title back
    }
    const bool title=screen_==FrontEndScreen::Title;
    const bool joining=title&&!confirm_&&join_context_.enabled;
    const auto list=items();
    const bool squad=!confirm_&&std::any_of(list.begin(),list.end(),[](const Item& item){
        return item.action==FrontEndAction::Companions;
    });
    auto confirm_current=[&](uint32_t pad,bool from_pad){
        if(confirm_){choose(FrontEndAction::None);return;}
        if(cursor_>=0&&cursor_<int(list.size()))choose(list[size_t(cursor_)].action,pad,from_pad);
    };
    switch(event.type){
    case SDL_EVENT_KEY_DOWN:{
        gamepad_last_=false;
        const auto key=event.key.scancode;
        // A keyboard player's Start key joins that player. Player 1's key (Enter by default)
        // still chooses the item under the cursor when the cursor is not on Start Game.
        if(joining&&!event.key.repeat)for(int p=0;p<4;++p)if(join_context_.start_keys[size_t(p)]&&join_context_.start_keys[size_t(p)]==int(key)){
            if(p==0&&cursor_!=start_item()&&!starting_)break;
            if(join_keyboard(p))return true;
        }
        if(starting_)return true;
        if(key==SDL_SCANCODE_UP||key==SDL_SCANCODE_W||((confirm_||title)&&(key==SDL_SCANCODE_LEFT||key==SDL_SCANCODE_A)))move(-1);
        else if(key==SDL_SCANCODE_DOWN||key==SDL_SCANCODE_S||((confirm_||title)&&(key==SDL_SCANCODE_RIGHT||key==SDL_SCANCODE_D)))move(1);
        else if(!event.key.repeat&&(key==SDL_SCANCODE_RETURN||key==SDL_SCANCODE_KP_ENTER||key==SDL_SCANCODE_SPACE))confirm_current(0,false);
        else if(!event.key.repeat&&(key==SDL_SCANCODE_ESCAPE||key==SDL_SCANCODE_BACKSPACE))back();
        else if(!event.key.repeat&&squad&&key==SDL_SCANCODE_C)choose(FrontEndAction::Companions);
        else if(!event.key.repeat&&event.key.key==SDLK_U)open_update_page(); // the key labelled U on any layout
        return true;
    }
    case SDL_EVENT_KEY_UP:case SDL_EVENT_TEXT_INPUT:case SDL_EVENT_TEXT_EDITING:return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:{
        gamepad_last_=true;pad_style_=prompt_style_override()>=0?prompt_style_override():style_of(event.gbutton.which);
        const auto button=event.gbutton.button;
        // A / Start on the title: that controller joins. The controller that moved the cursor
        // to another item keeps A for choosing it.
        if(joining&&(button==SDL_GAMEPAD_BUTTON_SOUTH||button==SDL_GAMEPAD_BUTTON_START)){
            const bool menu_owner=event.gbutton.which==menu_pad_&&cursor_!=start_item()&&!starting_;
            if(!menu_owner&&join_pad(event.gbutton.which))return true;
        }
        if(starting_)return true;
        switch(button){
        case SDL_GAMEPAD_BUTTON_DPAD_UP:move(-1);menu_pad_=event.gbutton.which;break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:move(1);menu_pad_=event.gbutton.which;break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT:if(confirm_||title){move(-1);menu_pad_=event.gbutton.which;}break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:if(confirm_||title){move(1);menu_pad_=event.gbutton.which;}break;
        case SDL_GAMEPAD_BUTTON_SOUTH:confirm_current(event.gbutton.which,true);break;
        case SDL_GAMEPAD_BUTTON_EAST:back();break;
        case SDL_GAMEPAD_BUTTON_WEST:if(squad)choose(FrontEndAction::Companions);break;
        case SDL_GAMEPAD_BUTTON_NORTH:open_update_page();break;
        case SDL_GAMEPAD_BUTTON_START:
            // Title: Start chooses, like the arcade's start button. Pause: Start resumes.
            if(screen_==FrontEndScreen::Pause&&!confirm_){pending_=FrontEndAction::Resume;play(UiSound::Back);}
            else confirm_current(event.gbutton.which,true);
            break;
        default:break;
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_UP:return true;
    case SDL_EVENT_GAMEPAD_REMOVED:
        stick_held_.erase(event.gdevice.which);
        return false;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:{
        if(starting_)return true;
        const bool vertical=event.gaxis.axis==SDL_GAMEPAD_AXIS_LEFTY,horizontal=event.gaxis.axis==SDL_GAMEPAD_AXIS_LEFTX;
        if(!vertical&&!horizontal)return true;
        // Each controller must return to neutral independently. A second
        // player's stick must neither lock nor rearm the first player's.
        auto &held=stick_held_[event.gaxis.which][vertical?1:0];
        const int value=event.gaxis.value;
        if(std::abs(value)<8000){held=false;return true;}
        if(held||std::abs(value)<16000)return true;
        held=true;gamepad_last_=true;pad_style_=prompt_style_override()>=0?prompt_style_override():style_of(event.gaxis.which);
        if(vertical){move(value<0?-1:1);menu_pad_=event.gaxis.which;}
        else if(confirm_||title){move(value<0?-1:1);menu_pad_=event.gaxis.which;}
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION:{
        if(starting_)return true;
        update_hot_=inside(update_rect_,event.motion.x,event.motion.y);
        const auto &rects=confirm_?confirm_rects_:rects_;
        for(size_t i=0;i<rects.size();++i)if(inside(rects[i],event.motion.x,event.motion.y)){
            if(confirm_){if(confirm_cursor_!=int(i))play(UiSound::Move);confirm_cursor_=int(i);}
            else if(i<list.size()&&cursor_!=int(i)){
                if(cursor_>=0&&cursor_<int(list.size())&&list[size_t(cursor_)].action==FrontEndAction::QuickJoin)status_.clear();
                cursor_=int(i);moved_at_=ImGui::GetTime();play(UiSound::Move);
            }
        }
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:{
        gamepad_last_=false;
        if(starting_)return true;
        if(event.button.button==SDL_BUTTON_RIGHT){back();return true;}
        if(event.button.button!=SDL_BUTTON_LEFT)return true;
        if(inside(update_rect_,event.button.x,event.button.y)){open_update_page();return true;}
        const auto &rects=confirm_?confirm_rects_:rects_;
        for(size_t i=0;i<rects.size();++i)if(inside(rects[i],event.button.x,event.button.y)){
            if(confirm_){confirm_cursor_=int(i);choose(FrontEndAction::None);}
            else if(i<list.size()){cursor_=int(i);choose(list[i].action);}
            break;
        }
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:case SDL_EVENT_MOUSE_WHEEL:return true;
    default:return false;
    }
}

std::string online_presence_text(const OnlinePresence &p){
    if(!p.shown)return {};
    const auto count=[](unsigned n,const char *one,const char *many){return std::to_string(n)+" "+(n==1?one:many);};
    if(p.joinable_games)return count(p.players,"player","players")+" online  \xC2\xB7  "+count(p.joinable_games,"game","games")+" to join";
    if(p.players)return count(p.players,"player","players")+" online";
    return "Online  \xC2\xB7  host a game for others to join";
}

void FrontEnd::draw_screen(FrontEndScreen which,float ui_scale,float fade,float slide,bool interactive){
    const ImVec2 display=ImGui::GetIO().DisplaySize;
    namespace L=ui_layout;
    const bool title=which==FrontEndScreen::Title;
    const bool confirm=interactive&&confirm_;
    const float s=L::menu_scale_for(display,ui_scale)*(title&&confirm?0.85f:1.0f);
    ui::apply_style(s);
    const auto &c=ui::palette();
    const float in=1.0f; // the whole screen is faded and slid afterwards (fade_vertices)
    ImDrawList *bg=ImGui::GetBackgroundDrawList(),*list=ImGui::GetForegroundDrawList();
    const int bg_first=bg->VtxBuffer.Size,list_first=list->VtxBuffer.Size;
    std::vector<std::array<float,4>> rects,confirm_rects;
    if(title&&!confirm){
        // The title: the attract fly-over stays the picture; a shaded column on the left holds the logo and a
        // vertical list in the game's lettering. Embers drift over everything; the items cascade in.
        const auto entries=items();
        const double clock=now_seconds();
        const float age=float((clock-enter_at_)/slowmo());
        {
            const ImU32 ink=IM_COL32(5,3,4,232),mid=IM_COL32(5,3,4,150),clear=IM_COL32(5,3,4,0);
            const float w0=std::round(display.x*0.30f),w1=std::round(display.x*0.54f);
            bg->AddRectFilled(ImVec2(0,0),ImVec2(w0*0.5f,display.y),ink);
            bg->AddRectFilledMultiColor(ImVec2(w0*0.5f,0),ImVec2(w0,display.y),ink,mid,mid,ink);
            bg->AddRectFilledMultiColor(ImVec2(w0,0),ImVec2(w1,display.y),mid,clear,clear,mid);
            const ImU32 floor=IM_COL32(0,0,0,150);
            bg->AddRectFilledMultiColor(ImVec2(0,display.y*0.78f),display,clear,clear,floor,floor);
            theme::atmosphere(bg,display,clock,0.85f);
        }
        const L::Frame f=L::make_frame(display,s,0,40);
        const float left=std::round(f.safe.Min.x+display.x*0.02f);
        const float col_w=std::round(std::min(display.x*0.38f,620.0f*s));
        // ---- Logo: the game's own, pixel-exact, with a warm halo behind it; else the name in its lettering.
        float y=std::round(f.safe.Min.y+display.y*0.04f);
        {
            const float max_h=std::round(display.y*0.30f);
            const float logo_in=ease_out(std::clamp(age/0.6f,0.0f,1.0f));
            const ImVec2 top(std::round(left+col_w*0.5f),y+std::round((1.0f-logo_in)*-10.0f*s));
            const theme::Image logo=theme::image(theme::Art::Logo);
            ImVec2 lmin,lmax;bool drawn=false;
            // A warm flare as the title first appears, then a slow breathing glow.
            const float flare=smooth(age/0.35f)*std::exp(-std::max(0.0f,age-0.35f)*1.6f);
            const float halo=(0.6f+0.4f*float(std::sin(clock*1.3)))*(1.0f+2.2f*flare);
            const ImVec2 hc(top.x,top.y+max_h*0.5f);
            for(int i=4;i>=1;--i)list->AddCircleFilled(hc,col_w*0.16f*float(i),IM_COL32(255,150,50,int(10*halo*logo_in)),48);
            if(logo.valid&&theme::draw_logo_pixel_perfect(list,top,col_w,max_h,alpha(IM_COL32_WHITE,logo_in),&lmin,&lmax))drawn=true;
            else if(logo.valid){
                const float w=std::min(max_h*logo.width/logo.height,col_w),h=w*logo.height/logo.width;
                lmin=ImVec2(top.x-w*0.5f,top.y);lmax=ImVec2(top.x+w*0.5f,top.y+h);
                theme::draw_image(list,logo,lmin,lmax,alpha(IM_COL32_WHITE,logo_in));drawn=true;
            }
            if(drawn){L::item("body","logo",ImRect(lmin,lmax));y=lmax.y;}
            else{
                const float px=std::round(46*s);
                const ImVec2 e=L::heading(list,"body","name",top.x,y,"Gauntlet Dark Legacy",px,col_w);
                y+=e.y;
            }
            y+=std::round(30*s);
            const float rk=ease_out(std::clamp((age-0.3f)/0.55f,0.0f,1.0f)),mid=left+col_w*0.5f;   // drawn out from the middle
            if(rk>0.0f)L::rule(list,mid-col_w*0.5f*rk,mid+col_w*0.5f*rk,y,0.55f*logo_in);
            y+=std::round(26*s);
        }
        // ---- The choices: one column, the game's lettering, gold under the cursor.
        const float list_top=y;
        const float status_h=std::round(32*s);
        const float base_h=std::round(52*s),avail_h=std::max(1.0f,f.footer.Min.y-list_top-std::round(12*s)-status_h);
        const float item_h=entries.empty()?base_h:std::clamp(std::floor(avail_h/float(entries.size())),1.0f,std::max(1.0f,base_h));
        const float item_px=std::max(1.0f,std::round(33.0f*s*std::min(1.0f,item_h/std::max(1.0f,base_h)))),text_x=left+std::round(40*s);
        const float hero_px=ui::size::kLead;
        // The focus band is as wide as the longest choice plus room for the gem, the same on every row.
        float widest=0;
        for(const auto &entry:entries){
            float w=theme::title_font()->CalcTextSizeA(item_px,FLT_MAX,0,entry.label.c_str()).x;
            if(!entry.detail.empty())w+=std::round(14*s)+ui::text_size(entry.detail.c_str(),ui::Font::Semibold,hero_px).x;
            widest=std::max(widest,w);
        }
        const float band_w=std::min(col_w,text_x-left+widest+std::round(56*s));
        if(interactive){
            highlight_+=(float(cursor_)-highlight_)*(1.0f-std::exp(-20.0f*ImGui::GetIO().DeltaTime));
            if(std::fabs(highlight_-float(cursor_))<0.01f)highlight_=float(cursor_);
        }
        const float list_h=float(entries.size())*item_h;
        L::region("body",ImRect(ImVec2(left-std::round(8*s),f.safe.Min.y),ImVec2(left+col_w+std::round(8*s),list_top+list_h+status_h)));
        {
            const float hy=list_top+highlight_*item_h;
            L::focus_bar(list,ImRect(ImVec2(left,hy+std::round(5*s)),ImVec2(left+band_w,hy+item_h-std::round(5*s))),s,1.0f);
        }
        ImFont *font=theme::title_font();
        if(interactive){
            // Quick Join has just lit up: sparkle, unless it already did within the cooldown.
            const bool ready=quick_join_ready();const double now=now_seconds();
            if(ready&&!quick_join_was_ready_&&now-sparkle_at_>=kSparkleCooldown)sparkle_at_=now;
            quick_join_was_ready_=ready;
        }
        for(size_t i=0;i<entries.size();++i){
            const float iy=list_top+float(i)*item_h;
            const float k=ease_out((age-0.08f-0.025f*float(i))/0.32f);
            const float dx=std::round((1.0f-k)*-36.0f*s);
            rects.push_back({left,iy+slide,left+band_w,iy+item_h+slide});

            const bool chosen=int(i)==cursor_;
            const float nudge=chosen?std::round(8*s*ease_out(std::clamp(float(ImGui::GetTime()-moved_at_)/0.18f,0.0f,1.0f))):0.0f;
            const std::string &label=entries[i].label;
            const ImVec2 e=font->CalcTextSizeA(item_px,FLT_MAX,0,label.c_str());
            const ImVec2 at(text_x+dx+nudge,std::round(iy+(item_h-e.y)*0.5f));
            const bool enabled=entries[i].enabled;
            const bool quick_lit=entries[i].action==FrontEndAction::QuickJoin&&enabled;
            if(!enabled){
                // Inactive (Quick Join without an open game): still readable, plainly greyed, no gold.
                if(chosen)theme::gem(list,ImVec2(left+std::round(20*s)+dx,iy+item_h*0.5f),std::round(6*s),alpha(IM_COL32(150,144,136,255),0.6f*k));
                L::title(list,"body","item:"+label,at,label.c_str(),item_px,alpha(IM_COL32(150,144,136,255),(chosen?0.72f:0.46f)*k),col_w-(at.x-left));
            }else if(chosen){
                const float gy=iy+item_h*0.5f;
                theme::gem(list,ImVec2(left+std::round(20*s)+dx,gy),std::round(6*s),alpha(c.accent,k));
                const int first=list->VtxBuffer.Size;
                L::title(list,"body","item:"+label,at,label.c_str(),item_px,alpha(IM_COL32_WHITE,k),col_w-(at.x-left));
                const int n=list->VtxBuffer.Size-first;
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(list,first+n/2,list->VtxBuffer.Size,ImVec2(0,at.y+e.y*0.2f),ImVec2(0,at.y+e.y*0.95f),
                                                              IM_COL32(255,238,190,255),IM_COL32(226,160,62,255));
            }else if(quick_lit){
                // Active Quick Join with an open public lobby: lit in warm gold even when not selected.
                const float pulse=0.84f+0.16f*float(std::sin(clock*3.0)*0.5+0.5);
                const float gy=iy+item_h*0.5f;
                list->AddCircleFilled(ImVec2(left+std::round(20*s)+dx,gy),std::round(8.5f*s),alpha(c.accent,0.22f*pulse*k));
                theme::gem(list,ImVec2(left+std::round(20*s)+dx,gy),std::round(4.5f*s),alpha(c.accent,0.85f*pulse*k));
                const int first=list->VtxBuffer.Size;
                L::title(list,"body","item:"+label,at,label.c_str(),item_px,alpha(IM_COL32_WHITE,0.94f*pulse*k),col_w-(at.x-left));
                const int n=list->VtxBuffer.Size-first;
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(list,first+n/2,list->VtxBuffer.Size,ImVec2(0,at.y+e.y*0.2f),ImVec2(0,at.y+e.y*0.95f),
                                                              IM_COL32(255,236,178,255),IM_COL32(220,154,54,255));
            }else{
                L::title(list,"body","item:"+label,at,label.c_str(),item_px,alpha(IM_COL32(222,208,186,255),0.78f*k),col_w-(at.x-left));
            }
            // Active Quick Join: gentle ambient sparkle while an open public lobby is live,
            // plus a brighter burst when it first lights up.
            if(quick_lit){
                const ImRect qr(at,ImVec2(at.x+e.x,at.y+e.y));
                ambient_sparkle(list,qr,clock,s,k);
                const float t=float(now_seconds()-sparkle_at_)/kSparkleLength;
                if(t>=0.0f&&t<1.0f)sparkle(list,qr,t,s,k);
            }
            // Continue: the hero's name beside it, quietly.
            if(!entries[i].detail.empty()){
                const ImVec2 de=ui::text_size(entries[i].detail.c_str(),ui::Font::Semibold,hero_px);
                const float dxp=at.x+e.x+std::round(14*s),room=left+col_w-dxp-std::round(10*s);
                if(room>de.x*0.5f)L::text(list,"body","detail:"+label,ImVec2(dxp,std::round(iy+(item_h-de.y)*0.5f+e.y*0.08f)),entries[i].detail,ui::Font::Semibold,hero_px,
                                          alpha(chosen?c.accent:c.tertiary,k),room);
            }
        }
        if(!status_.empty())L::text(list,"body","detail",ImVec2(text_x,list_top+list_h+std::round(8*s)),status_,ui::Font::Regular,ui::size::kBody,alpha(c.secondary,1.0f),col_w-(text_x-left));
        // ---- Prompts: bottom left, under the column.
        L::Device d=L::current_device();
        L::forced_device(d);
        std::vector<L::Prompt> prompts{{theme::Prompt::Confirm,-1,"Enter",nullptr,"Select"},
            {theme::Prompt::Back,-1,"Esc",nullptr,split_picker_?"Back":"Exit"}};
        if(!split_picker_)prompts.push_back({theme::Prompt::Alternate,-1,"C",nullptr,"Companions"});
        const float ph=std::round(22*s);
        const ImRect foot(ImVec2(left,f.footer.Min.y),ImVec2(left+col_w,f.footer.Max.y));
        L::region("footer",foot);
        L::prompts(list,ImVec2(text_x,foot.Min.y+std::round((foot.GetHeight()-ph)*0.5f)),ph,foot.Max.x-text_x,prompts,d);
        // ---- Online note: a small pill at the bottom right, fading with the counts.
        if(interactive)presence_alpha_=std::clamp(presence_alpha_+(presence_.shown?1.0f:-1.0f)*std::min(ImGui::GetIO().DeltaTime,0.1f)/0.35f,0.0f,1.0f);
        if(presence_.shown){presence_note_=online_presence_text(presence_);presence_live_=presence_.joinable_games>0;}
        const std::string &note=presence_note_; // kept while the pill fades out
        if(presence_alpha_>0.0f&&!note.empty()){
            const float npx=ui::size::kDetail,nh=std::round(26*s),dot=std::round(3.5f*s),npad=std::round(12*s);
            const ImVec2 e=ui::text_size(note.c_str(),ui::Font::Semibold,npx);
            const float nw=std::min(display.x*0.4f,e.x+npad*2+dot*2+std::round(8*s));
            const ImVec2 nb(std::round(f.safe.Max.x),std::round(foot.Min.y+(foot.GetHeight()+nh)*0.5f)),na(nb.x-nw,nb.y-nh);
            const float k=presence_alpha_;
            L::region("status",ImRect(na,nb));
            presence_top_=na.y;
            list->AddRectFilled(na,nb,IM_COL32(10,7,8,int(200*k)),nh*0.5f);
            list->AddRect(na,nb,alpha(c.accent,0.30f*k),nh*0.5f,std::max(1.0f,s));
            const bool live=presence_live_;
            const float breath=live?0.55f+0.45f*float(std::sin(clock*3.2)*0.5+0.5):0.6f;
            const ImVec2 dc(na.x+npad+dot,na.y+nh*0.5f);
            if(live)list->AddCircleFilled(dc,dot*2.2f,alpha(c.success,0.22f*breath*k));
            list->AddCircleFilled(dc,dot,alpha(live?c.success:c.tertiary,breath*k));
            L::text(list,"status","online",ImVec2(dc.x+dot+std::round(8*s),na.y+std::round((nh-e.y)*0.5f)),note,ui::Font::Semibold,npx,
                    alpha(live?c.text:c.secondary,k),nb.x-(dc.x+dot+std::round(8*s))-npad);
        }
    }else{
    // The game behind: dimmed, with a darker floor (the dimming fades in and out with the screen).
    bg->AddRectFilled(ImVec2(0,0),display,IM_COL32(0,0,0,int((title?120:170)*in)));
    {
        const ImU32 floor=IM_COL32(0,0,0,int(200*in)),clear=IM_COL32(0,0,0,0);
        bg->AddRectFilledMultiColor(ImVec2(0,display.y*0.62f),display,clear,clear,floor,floor);
        // A soft vignette at the sides so the panel reads as lit from the middle.
        const ImU32 side=IM_COL32(0,0,0,int(110*in));
        bg->AddRectFilledMultiColor(ImVec2(0,0),ImVec2(display.x*0.22f,display.y),side,clear,clear,side);
        bg->AddRectFilledMultiColor(ImVec2(display.x*0.78f,0),display,clear,side,side,clear);
        theme::atmosphere(bg,display,now_seconds(),0.6f);
    }
    const L::Frame f=L::make_frame(display,s,0,48);
    const ImRect body=L::column(f.body,900,s),foot=L::column(f.footer,900,s);
    L::region("body",body);L::region("footer",foot);
    const float cx=std::round((body.Min.x+body.Max.x)*0.5f);
    // ---- Logo (the game's own) or the name in its lettering; the pause menu says Paused instead.
    float y=body.Min.y+std::round(body.GetHeight()*(title?0.04f:0.06f));
    const theme::Image logo=theme::image(theme::Art::Logo);
    if(title){
        const float max_h=body.GetHeight()*0.30f;
        ImVec2 logo_min,logo_max;
        if(logo.valid&&theme::draw_logo_pixel_perfect(list,ImVec2(cx,y),body.GetWidth(),max_h,alpha(IM_COL32_WHITE,in),&logo_min,&logo_max)){
            L::item("body","logo",ImRect(logo_min,logo_max));
            y+=logo_max.y-logo_min.y+std::round(26*s);
        }else if(logo.valid){
            const float w=std::min(max_h*logo.width/logo.height,body.GetWidth()),h=w*logo.height/logo.width;
            theme::draw_image(list,logo,ImVec2(cx-w*0.5f,y),ImVec2(cx+w*0.5f,y+h),alpha(IM_COL32_WHITE,in));
            L::item("body","logo",ImRect(ImVec2(cx-w*0.5f,y),ImVec2(cx+w*0.5f,y+h)));
            y+=h+std::round(26*s);
        }else{
            const float px=std::round(44*s);
            const ImVec2 e=theme::title_font()->CalcTextSizeA(px,FLT_MAX,0,"Gauntlet Dark Legacy");
            L::title(list,"body","name",ImVec2(cx-std::min(e.x,body.GetWidth())*0.5f,y),"Gauntlet Dark Legacy",px,alpha(c.accent,in),body.GetWidth());
            y+=e.y+std::round(30*s);
        }
    }else{
        const float px=std::round(44*s);
        const ImVec2 e=L::heading(list,"body","paused",cx,y,party_?"Party Menu":"Paused",px,body.GetWidth()*0.5f);
        y+=e.y+std::round(6*s);
        const std::string who="Player "+std::to_string(player_+1)+(party_?" - the game keeps running":"");
        const ImVec2 w=ui::text_size(who.c_str(),ui::Font::Semibold,ui::size::kBody);
        L::text(list,"body","player",ImVec2(cx-w.x*0.5f,y),who,ui::Font::Semibold,ui::size::kBody,alpha(kHero[std::clamp(player_,0,3)],in));
        y+=w.y+std::round(30*s);
    }
    // ---- The choices: one column, generous spacing, the chosen one in gold with a bar behind.
    const auto entries=items();
    const float item_px=std::round(25*s);
    const float item_h=std::round(46*s),item_w=std::min(body.GetWidth(),std::round(360*s));
    const float x0=cx-item_w*0.5f,x1=cx+item_w*0.5f;
    if(interactive){
        highlight_+=(float(cursor_)-highlight_)*(1.0f-std::exp(-20.0f*ImGui::GetIO().DeltaTime));
        if(std::fabs(highlight_-float(cursor_))<0.01f)highlight_=float(cursor_);
    }
    const float list_top=y;
    const ImVec2 panel_a(x0-std::round(18*s),list_top-std::round(12*s));
    const ImVec2 panel_b(x1+std::round(18*s),list_top+float(entries.size())*item_h+std::round(12*s));
    theme::stone_panel(list,panel_a,panel_b,4*s,true);
    theme::frame(list,panel_a,panel_b);
    L::focus_bar(list,ImRect(ImVec2(x0,list_top+highlight_*item_h),ImVec2(x1,list_top+highlight_*item_h+item_h)),s,in*(confirm?0.4f:1.0f));
    for(size_t i=0;i<entries.size();++i){
        const float iy=list_top+float(i)*item_h;
        rects.push_back({x0,iy+slide,x1,iy+item_h+slide});
        const bool chosen=int(i)==cursor_;
        std::string label=entries[i].label;
        if(!entries[i].detail.empty())label+="  "+entries[i].detail;
        const ImVec2 e=theme::title_font()->CalcTextSizeA(item_px,FLT_MAX,0,label.c_str());
        const ImVec2 at(cx-std::min(e.x,item_w)*0.5f,iy+std::round((item_h-e.y)*0.5f));
        const int first=list->VtxBuffer.Size;
        L::title(list,"body","item:"+entries[i].label,at,label.c_str(),item_px,chosen?IM_COL32_WHITE:alpha(IM_COL32(222,208,186,255),confirm?0.45f:0.82f),item_w);
        if(chosen){
            const int n=list->VtxBuffer.Size-first;
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(list,first+n/2,list->VtxBuffer.Size,ImVec2(0,at.y+e.y*0.2f),ImVec2(0,at.y+e.y*0.95f),
                                                          IM_COL32(255,238,190,255),IM_COL32(226,160,62,255));
        }

    }
    y=list_top+float(entries.size())*item_h+std::round(16*s);
    // Only a message that matters (Start Game waiting for the arcade, Add Health refused...); no descriptions.
    const std::string &line=status_;
    if(!line.empty()&&!confirm){
        const ImVec2 e=ui::text_size(line.c_str(),ui::Font::Regular,ui::size::kBody);
        L::text(list,"body","detail",ImVec2(cx-std::min(e.x,body.GetWidth())*0.5f,y),line,ui::Font::Regular,ui::size::kBody,alpha(c.secondary,in),body.GetWidth());
        y+=e.y+std::round(8*s);
    }
    // ---- Exit to Menu asks first (it ends the game in progress).
    if(confirm){
        const float pw=std::min(body.GetWidth(),std::round(560*s)),ph=std::round(170*s);
        const ImVec2 a(cx-pw*0.5f,std::round((display.y-ph)*0.5f)),b(a.x+pw,a.y+ph);
        list->AddRectFilled(ImVec2(0,0),display,IM_COL32(0,0,0,120));
        theme::stone_panel(list,a,b,6*s,true);
        list->AddRect(a,b,ui::fade(c.accent,0.55f),6*s,std::max(1.0f,s));
        L::region("modal",ImRect(a,b));
        const char *question=party_==2?"You are the host. Leaving ends a LAN game for everyone; an online party moves to a new host.":
            party_==1?"Leave the party? The other players keep playing.":"End this game and return to the title?";
        const ImVec2 q=ui::text_size(question,ui::Font::Semibold,ui::size::kLead);
        L::text(list,"modal","question",ImVec2(cx-std::min(q.x,pw-32*s)*0.5f,a.y+std::round(28*s)),question,ui::Font::Semibold,ui::size::kLead,c.text,pw-32*s);
        const float bw=std::min(std::round(200*s),(pw-std::round(60*s))*0.5f),bh=std::round(42*s),by=b.y-bh-std::round(26*s);
        const char *labels[2]={party_?"Leave Party":"Exit to Menu","Keep Playing"};
        for(int i=0;i<2;++i){
            const float bx=i==0?cx-bw-std::round(10*s):cx+std::round(10*s);
            confirm_rects.push_back({bx,by+slide,bx+bw,by+bh+slide});
            const bool chosen=confirm_cursor_==i;
            list->AddRectFilled(ImVec2(bx,by),ImVec2(bx+bw,by+bh),chosen?ui::fade(c.accent,0.22f):IM_COL32(40,32,44,255),4*s);
            if(chosen)list->AddRect(ImVec2(bx,by),ImVec2(bx+bw,by+bh),c.accent,4*s,std::max(1.5f,2*s));
            const ImVec2 e=ui::text_size(labels[i],ui::Font::Semibold,ui::size::kBody);
            L::text(list,"modal",std::string("button:")+labels[i],ImVec2(bx+std::round((bw-std::min(e.x,bw-12*s))*0.5f),by+std::round((bh-e.y)*0.5f)),labels[i],ui::Font::Semibold,ui::size::kBody,chosen?c.accent:c.text,bw-12*s);
        }
    }
    // ---- Prompts in the footer, centred.
    L::Device d=L::current_device();
    L::forced_device(d);
    std::vector<L::Prompt> prompts{
        {theme::Prompt::Confirm,-1,"Enter",nullptr,"Select"},
        {theme::Prompt::Back,-1,"Esc",nullptr,title?"Exit":confirm?"Cancel":"Resume"}
    };
    if(title&&confirm)prompts.back().label="Cancel";
    if(!confirm&&(title||!party_))prompts.push_back({theme::Prompt::Alternate,-1,"C",nullptr,"Companions"});
    const float ph=std::round(24*s);
    const float used=L::prompts(nullptr,ImVec2(),ph,foot.GetWidth(),prompts,d);
    if(!prompts.empty())L::prompts(list,ImVec2(std::round(cx-used*0.5f),foot.Min.y+std::round((foot.GetHeight()-ph)*0.5f)),ph,foot.GetWidth(),prompts,d);
    }
    // Update note (setting update_check): a card in the bottom-right corner of the title, only once a newer
    // release was found. It names the installed and the new version; Y on a controller, U on the keyboard or a
    // click opens that release's page. It rises in, sits above the online pill and fades with the screen.
    if(title){
        const bool usable=update_available_&&!confirm;
        if(interactive){
            update_alpha_=std::clamp(update_alpha_+(usable?1.0f:-1.0f)*std::min(ImGui::GetIO().DeltaTime,0.1f)/0.35f,0.0f,1.0f);
            update_rect_={0,0,0,0};update_lift_=0;
            if(presence_alpha_<=0.0f)presence_top_=0;
        }
        if(update_alpha_>0.0f){
            const double now=now_seconds();
            const float k=update_alpha_,ease=1.0f-(1.0f-k)*(1.0f-k);
            const int first=list->VtxBuffer.Size;
            const float px=ui::size::kBody,hpx=ui::size::kDetail;
            const float pad=std::round(14*s),bar=std::round(3*s),gap=std::round(8*s),sp=std::round(6*s),margin=std::round(16*s);
            const float ph=std::round(22*s),dot=std::round(3.5f*s),arrow=std::round(18*s),radius=std::round(8*s);
            const std::string have=update_current_.empty()?std::string("unknown"):update_current_;
            const std::string want=update_version_.empty()?std::string("newer"):update_version_;
            const float opened=float(now-update_opened_at_);
            const bool just_opened=opened>=0.0f&&opened<3.0f;
            const L::Device dev=L::current_device();
            const L::Prompt go{theme::Prompt::Extra,-1,"U",nullptr,just_opened?(update_open_ok_?"Opened in your browser":"Could not open the browser"):"Open download page"};
            const char *kHead="UPDATE AVAILABLE",*kHave="Installed",*kWant="New";
            const ImVec2 eh=ui::text_size(kHead,ui::Font::Semibold,hpx);
            const ImVec2 e1=ui::text_size(kHave,ui::Font::Regular,px),e2=ui::text_size(have.c_str(),ui::Font::Semibold,px);
            const ImVec2 e3=ui::text_size(kWant,ui::Font::Regular,px),e4=ui::text_size(want.c_str(),ui::Font::Semibold,px);
            const float row2=e1.x+sp+e2.x+gap+arrow+gap+e3.x+sp+e4.x,row3=L::prompt(nullptr,ImVec2(),ph,go,dev,9);
            const float inner=std::max({eh.x+dot*2+gap,row2,row3}),lh=std::max(e1.y,e2.y),rule=std::max(1.0f,std::round(s));
            const float w=pad+bar+gap+inner+pad,h=pad+eh.y+gap+lh+gap+rule+gap+ph+pad;
            // Bottom-right corner; above the online pill while that is shown.
            float bottom=std::round(display.y-margin);
            if(presence_top_>0.0f)bottom=std::round(bottom+(std::min(bottom,presence_top_-gap)-bottom)*presence_alpha_);
            const ImVec2 nb(std::round(display.x-margin),bottom),na(nb.x-w,nb.y-h);
            const bool hot=usable&&update_hot_&&!gamepad_last_;
            const float flash=just_opened?std::max(0.0f,1.0f-opened/0.5f):0.0f;
            const float breath=0.5f+0.5f*float(std::sin(now*2.6));
            L::region("update",ImRect(na,nb));
            list->AddRectFilled(ImVec2(na.x,na.y+std::round(2*s)),ImVec2(nb.x,nb.y+std::round(3*s)),IM_COL32(0,0,0,90),radius); // soft drop shadow
            list->AddRectFilled(na,nb,IM_COL32(14,11,18,235),radius);
            if(hot||flash>0.0f)list->AddRectFilled(na,nb,alpha(c.accent,(hot?0.10f:0.0f)+0.28f*flash),radius);
            list->AddRect(na,nb,alpha(c.accent,hot?0.90f:0.38f+0.22f*breath),radius,std::max(1.0f,s));
            list->AddRectFilled(ImVec2(na.x+pad,na.y+pad),ImVec2(na.x+pad+bar,nb.y-pad),c.accent,bar*0.5f);                     // accent spine
            const float x0=na.x+pad+bar+gap;
            // Row 1: a breathing dot and the heading.
            float y=na.y+pad;
            const ImVec2 dc(x0+dot,y+eh.y*0.5f);
            list->AddCircleFilled(dc,dot*(1.5f+1.1f*breath),alpha(c.accent,0.26f*(1.0f-breath)));
            list->AddCircleFilled(dc,dot,c.accent);
            L::text(list,"body","update:head",ImVec2(x0+dot*2+gap,y),kHead,ui::Font::Semibold,hpx,c.accent);
            // Row 2: Installed v1.5 -> New v1.6.
            y+=eh.y+gap;
            float x=x0;
            x+=L::text(list,"body","update:have_label",ImVec2(x,y),kHave,ui::Font::Regular,px,c.secondary).x+sp;
            x+=L::text(list,"body","update:have",ImVec2(x,y),have,ui::Font::Semibold,px,c.text).x+gap;
            {
                const float ym=std::round(y+lh*0.5f),head=std::round(4*s),thick=std::max(1.5f,1.5f*s);
                const ImU32 ac=alpha(c.secondary,0.9f);
                list->AddLine(ImVec2(x,ym),ImVec2(x+arrow,ym),ac,thick);
                list->AddLine(ImVec2(x+arrow-head,ym-head),ImVec2(x+arrow,ym),ac,thick);
                list->AddLine(ImVec2(x+arrow-head,ym+head),ImVec2(x+arrow,ym),ac,thick);
            }
            x+=arrow+gap;
            x+=L::text(list,"body","update:want_label",ImVec2(x,y),kWant,ui::Font::Regular,px,c.secondary).x+sp;
            L::text(list,"body","update:want",ImVec2(x,y),want,ui::Font::Semibold,px,c.accent);
            // Row 3, under a hairline: the shortcut.
            y+=lh+gap;
            list->AddRectFilled(ImVec2(x0,y),ImVec2(nb.x-pad,y+rule),alpha(c.secondary,0.22f));
            y+=rule+gap;
            L::prompt(list,ImVec2(x0,y),ph,go,dev,9);
            fade_vertices(list,first,k,std::round((1.0f-ease)*10*s));
            if(interactive){
                if(usable)update_rect_={na.x,na.y,nb.x,nb.y};
                update_lift_=display.y-na.y+gap;
            }
        }
    }
    // Everything this screen drew fades together; only its panels slide (the dimming stays put).
    fade_vertices(bg,bg_first,fade,0.0f);
    fade_vertices(list,list_first,fade,slide);
    if(interactive){rects_=std::move(rects);confirm_rects_=std::move(confirm_rects);}
}

void FrontEnd::draw(float ui_scale){
    if(!active()&&!transition_active()){leaving_=FrontEndScreen::None;return;}
    // Diagnostic for layout galleries without controllers (GDL_UI_GALLERY=title):
    // GDL_FRONT_END_DEMO_SLOTS=open (four open slots) or mixed (in game, joining, ready, open).
    if(!join_context_.enabled&&screen_==FrontEndScreen::Title){
        static const std::string demo=[]{const char *v=std::getenv("GDL_FRONT_END_DEMO_SLOTS");return std::string(v?v:"");}();
        // GDL_FRONT_END_DEMO_UPDATE=v9.9: the update card with that version, for galleries (nothing is fetched).
        static const std::string demo_update=[]{const char *v=std::getenv("GDL_FRONT_END_DEMO_UPDATE");return std::string(v?v:"");}();
        if(!demo_update.empty()){set_update_available(true,demo_update,"https://github.com/meathax/gauntletdarkleg/releases/tag/"+demo_update,"v1.5");update_alpha_=1.0f;}
        if(demo=="open"||demo=="mixed"||demo=="keys"){
            JoinContext context;context.enabled=true;
            context.devices.assigned={9001,9002,9003,9004};
            context.pads={{9001,"demo1","Xbox Wireless Controller","Xbox controller",0},{9002,"demo2","DualSense Wireless Controller","DualSense",1},
                          {9003,"demo3","Nintendo Switch Pro Controller","Switch Pro",2},{9004,"demo4","Xbox 360 Controller","Xbox 360 controller",0}};
            context.start_keys={int(SDL_SCANCODE_RETURN),int(SDL_SCANCODE_KP_ENTER),0,0};
            if(demo=="keys"){context.devices.assigned={};context.pads.clear();context.start_keys={int(SDL_SCANCODE_RETURN),int(SDL_SCANCODE_KP_ENTER),int(SDL_SCANCODE_RSHIFT),0};}
            join_context_=context;enter_at_=now_seconds()-10.0;curtain_.set(0.0f);hold_black_=false; // a still picture for the gallery
            if(demo=="mixed"){
                const double t=now_seconds()-10.0;
                for(int p=0;p<3;++p){const auto &pad=context.pads[size_t(p)];join_.claim_pad(context.devices,pad.id,pad.key,pad.name,t,pad.short_name);}
                join_.take_requests();
                join_.update(1,0x80000000u|0x10u|0x0Eu,t);
            }
        }
    }
    const ImVec2 display=ImGui::GetIO().DisplaySize;
    if(display.x<=0||display.y<=0)return;
    namespace L=ui_layout;
    const double clock=now_seconds();
    lift_when_ready(clock);
    const float step=std::min(ImGui::GetIO().DeltaTime,0.1f);
    if(active()){
        // Not drawn for a while (Options were open): idleness counts from now.
        if(clock-last_draw_>0.5)last_input_=clock;
        last_draw_=clock;
        // A diagnostic wall-clock jump must not consume the entire fade in one
        // frame before the newly-ready title has had any visible time.
        // At launch the title waits hidden (the fly-over fades in alone) until a wake input.
        if(boot_asleep_&&idle_hidden())visible_=0.0f;
        else visible_=idle_hidden()?std::max(0.0f,visible_-step/0.8f):std::min(1.0f,visible_+step/0.18f);
    }
    theme::ensure_loaded(pc_menu_host_info().disk_image);
    theme::apply();
    ui::set_dark(true);
    const bool title=screen_==FrontEndScreen::Title;
    const float s=L::menu_scale_for(display,ui_scale);
    ui::apply_style(s);ui::begin_frame(ImGui::GetIO().DeltaTime);
    L::begin(active()?(title?(confirm_?"title_confirm":"title"):(confirm_?"pause_confirm":"pause")):"front_transition",display);
    ImDrawList *bg=ImGui::GetBackgroundDrawList(),*fg=ImGui::GetForegroundDrawList();
    const float curtain=hold_black_?1.0f:std::clamp(curtain_.value(clock),0.0f,1.0f);
    const float idle=visible_*visible_*(3.0f-2.0f*visible_);
    // Attract fly-overs (runtime/attract_director.h): their dips through black cover only the game picture. Drawn
    // first, so the title's shading, embers, logo and choices stay fully lit over it through every change of fly-over.
    if(title&&active()){
        const float dip=std::clamp(attract_curtain().value(),0.0f,1.0f);
        if(dip>0.0f)bg->AddRectFilled(ImVec2(0,0),display,IM_COL32(0,0,0,int(255.0f*dip+0.5f)));
    }
    if(active()){
        const float enter=ease_out(float((clock-enter_at_)/(kEnter*slowmo())));
        const float rise=std::round((1.0f-enter)*(title?16.0f:12.0f)*s);
        if(title&&(!ready_||hold_black_)){
            // The arcade is still starting (or restarting): only black, no stale picture.
            rects_.clear();confirm_rects_.clear();
        }else if(visible_>0.0f){
            // Starting: the choices go with the light.
            const float items_alpha=enter*idle*(title&&starting_?1.0f-curtain:1.0f);
            draw_screen(screen_,ui_scale,items_alpha,rise,true); // also at alpha 0 (layout log, hit boxes)
        }else{rects_.clear();confirm_rects_.clear();}
    }else if(leaving_!=FrontEndScreen::None){
        const float t=float(std::clamp((clock-left_at_)/((leaving_starting_?kLift:kLeave)*slowmo()),0.0,1.0));
        if(!leaving_starting_)draw_screen(leaving_,ui_scale,1.0f-smooth(t),std::round(smooth(t)*8.0f*s),false);
    }
    // Black over the picture: under the slots while a join starts, over everything for Exit to Menu.
    if(curtain<=0.0f&&!starting_)start_hold_id_=0;
    if(curtain>0.0f){
        ImDrawList *target=exiting_?fg:bg;
        if(!exiting_&&!hold_black_&&gpu::picture::hold_valid(start_hold_id_)){
            // Start Game: the held fly-over drifts towards the viewer while the arcade brings up its character
            // select, then dissolves into it. No black in between.
            const float k=float(1.0-std::exp(-std::max(0.0,clock-start_hold_at_)/1.6));
            const float inset=0.5f*(1.0f-1.0f/(1.0f+0.035f*k));
            const int v=int(255.0f*(1.0f-0.10f*k)+0.5f);
            target->AddImage(ImTextureID(gpu::picture::hold_texture_id),ImVec2(0,0),display,ImVec2(inset,inset),ImVec2(1.0f-inset,1.0f-inset),
                             IM_COL32(v,v,v,int(255.0f*curtain+0.5f)));
        }else target->AddRectFilled(ImVec2(0,0),display,IM_COL32(0,0,0,int(255.0f*curtain+0.5f)));
    }
    // "Loading..." (ui/loading_text.h): only while the game boots, from the launch's first black frame until the
    // title picture comes up. One shot per run: Exit to Menu, Start Game and fly-over changes never show it.
    {
        if(boot_loading_){
            const float dip=std::clamp(attract_curtain().value(),0.0f,1.0f);
            const bool lifting=ready_&&!hold_black_&&!boot_gate_;
            // Over once the black lifts onto a fly-over, or the choices are up over a fly-over still loading.
            if(!(title&&active())||(lifting&&(dip<0.97f||(curtain<=0.0f&&visible_>0.5f))))boot_loading_=false;
        }
        // Clear of the title's own bottom-right notes (online pill in the footer, update pill in the corner).
        const float lift=title&&active()?(update_alpha_>0.0f&&update_lift_>0.0f?update_lift_:presence_alpha_>0.0f?std::round(display.y*0.12f):0.0f):0.0f;
        const bool preparing=title&&boot_gate_&&gpu::picture::scene_startup.load()==gpu::picture::SceneStartup::Preparing;
        loading_text::draw(display,ui_scale,boot_loading_,lift,preparing,gpu::picture::shaders_remaining.load());
    }
    L::end();
}

}
