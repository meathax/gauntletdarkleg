#include "bestiary_screen.h"
#include "bestiary/journal.h"
#include "bestiary/weapon.h"
#include "menu_theme.h"
#include "layout.h"
#include "pc_menu.h"
#include "scene/scene_fsys_adapter.h"
#include "imgui.h"
#include <SDL3/SDL.h>
#include <chrono>
#include <cstring>
#include <random>

namespace gdl {
namespace {
using namespace bestiary;
constexpr int width=512,height=560;
constexpr ImU32 gold=IM_COL32(242,202,123,255),ivory=IM_COL32(241,234,215,255);
constexpr ImU32 seat_colours[]={IM_COL32(253,208,96,255),IM_COL32(115,173,255,255),
                                 IM_COL32(255,115,92,255),IM_COL32(112,234,141,255)};
// One reusable GPU slot per UI context, independent of roster length.
ImTextureData* stage_texture(bool update,const Preview& preview) {
    static ImGuiContext* ctx=nullptr;
    static ImTextureData* tex=nullptr;
    if(ctx!=ImGui::GetCurrentContext()) {
        ctx=ImGui::GetCurrentContext();
        tex=IM_NEW(ImTextureData)();
        tex->Create(ImTextureFormat_RGBA32,width,height);
        ImGui::RegisterUserTexture(tex);
        update=true;
    }
    if(update) {
        std::memcpy(tex->GetPixels(),preview.pixels().data(),size_t(width)*height*4);
        if(tex->Status==ImTextureStatus_OK || tex->Status==ImTextureStatus_WantUpdates) {
            ImTextureRect r{0,0,width,height};
            tex->Updates.resize(0);tex->Updates.push_back(r);tex->UpdateRect=r;
            tex->SetStatus(ImTextureStatus_WantUpdates);
        } else tex->SetStatus(ImTextureStatus_WantCreate);
    }
    return tex;
}
}

BestiaryScreen::BestiaryScreen(unsigned seat,int companion_form,Apply apply,std::function<void(UiSound)> sound)
    :seat_(seat),apply_(std::move(apply)),sound_(std::move(sound)) {
    select(form(companion_form)?companion_form:lookup("SKE2"));
}
void BestiaryScreen::select(int index) {
    if(!form(index) || index==index_)return;
    remembered_[roster[index].family]=index+1;
    index_=index;
    auto current=party.current(seat_,true);
    body_=current && current->id==index ? current : nullptr;
    loaded_=body_?index:-2;
    error_.clear();
    yaw_=.20f;zoom_=1;
    demo(Motion::Idle);
}
void BestiaryScreen::move(int delta,bool family) {
    int i=index_;
    do i=(i+count+delta)%count;
    while(family && roster[i].family==roster[index_].family);
    if(family)while(i && roster[i-1].family==roster[i].family)--i;
    if(!family && roster[i].family!=roster[index_].family) {
        i=index_;
        while(form(i-delta) && roster[i-delta].family==roster[index_].family)i-=delta;
    }
    if(family && remembered_[roster[i].family])i=remembered_[roster[i].family]-1;
    select(i);
    sound_(UiSound::Move);
}
void BestiaryScreen::confirm() {
    if(done_ || !body_ || body_->id!=index_)return;
    apply_(index_);sound_(UiSound::Select);done_=true;
}
void BestiaryScreen::demo(Motion motion) {
    motion_=motion;started_=ImGui::GetTime();last_render_=-1;
}
void BestiaryScreen::service() {
    if(job_.valid()) {
        if(job_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
        auto result=job_.get();
        if(result.index==index_) {
            body_=std::move(result.body);
            error_=std::move(result.error);
            loaded_=index_;demo(Motion::Idle);
        }
    }
    if(loaded_==index_)return;
    job_=std::async(std::launch::async,[id=index_,path=pc_menu_host_info().disk_image] {
        Result result{id,{},{}};
        try {
            FsysDisk disk(path);
            scene::FsysFileSource files(disk);
            result.body=load_playable(files,id,result.error);
        } catch(const std::exception& e) {result.error=e.what();}
        return result;
    });
}
bool BestiaryScreen::process_event(const SDL_Event& e) {
    if(done_)return true;
    if(e.type==SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        float v=e.gaxis.value/32768.f;
        if(std::abs(v)<.17f)v=0;
        if(e.gaxis.axis==SDL_GAMEPAD_AXIS_LEFTX || e.gaxis.axis==SDL_GAMEPAD_AXIS_LEFTY) {
            const int axis=e.gaxis.axis==SDL_GAMEPAD_AXIS_LEFTY?2:1;
            if(std::abs(v)<.32f && std::abs(axis_)==axis)axis_=0;
            if(std::abs(v)>.62f && (!axis_ || (std::abs(axis_)==axis && axis_*v<0))) {
                axis_=v>0?axis:-axis;
                move(v>0?1:-1,axis==2);
                repeat_=ImGui::GetTime()+.42;
            }
        }
        if(e.gaxis.axis==SDL_GAMEPAD_AXIS_RIGHTX)turn_=v;
        if(e.gaxis.axis==SDL_GAMEPAD_AXIS_LEFT_TRIGGER)lt_=v;
        if(e.gaxis.axis==SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)rt_=v;
        return true;
    }
    if(e.type==SDL_EVENT_GAMEPAD_REMOVED || e.type==SDL_EVENT_WINDOW_FOCUS_LOST){
        axis_=0;turn_=lt_=rt_=0;
    }
    SDL_Scancode k=SDL_SCANCODE_UNKNOWN;
    if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch(e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_LEFT_STICK:k=SDL_SCANCODE_F;break;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK:k=SDL_SCANCODE_R;break;
        case SDL_GAMEPAD_BUTTON_START:k=SDL_SCANCODE_N;break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:k=SDL_SCANCODE_DOWN;break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP:k=SDL_SCANCODE_UP;break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT:k=SDL_SCANCODE_LEFT;break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:k=SDL_SCANCODE_RIGHT;break;
        case SDL_GAMEPAD_BUTTON_SOUTH:k=SDL_SCANCODE_RETURN;break;
        case SDL_GAMEPAD_BUTTON_EAST:k=SDL_SCANCODE_ESCAPE;break;
        case SDL_GAMEPAD_BUTTON_WEST:k=SDL_SCANCODE_X;break;
        case SDL_GAMEPAD_BUTTON_NORTH:k=SDL_SCANCODE_Y;break;
        case SDL_GAMEPAD_BUTTON_BACK:k=SDL_SCANCODE_H;break;
        default:return true;
        }
    } else if(e.type==SDL_EVENT_KEY_DOWN){
        k=e.key.scancode;
        // The key that opened this screen may still be held. Its repeat
        // must not recruit the first form or close the screen again.
        if(e.key.repeat && (k==SDL_SCANCODE_RETURN || k==SDL_SCANCODE_KP_ENTER || k==SDL_SCANCODE_ESCAPE ||
                            k==SDL_SCANCODE_H || k==SDL_SCANCODE_F))return true;
    }
    else if(e.type==SDL_EVENT_MOUSE_WHEEL){zoom_=std::clamp(zoom_+e.wheel.y*.1f,.7f,2.4f);return true;}
    else return false;
    switch(k) {
    case SDL_SCANCODE_F:
        journal.toggle(index_);sound_(UiSound::Select);
        break;
    case SDL_SCANCODE_N:
        for(int i=1;i<=count;++i)if(journal.pinned((index_+i)%count)) {
            select((index_+i)%count);sound_(UiSound::Move);break;
        }
        break;
    case SDL_SCANCODE_R: {
        static std::mt19937 random{unsigned(SDL_GetTicks())};
        select((index_+std::uniform_int_distribution<int>(1,count-1)(random))%count);
        sound_(UiSound::Move);
        break;
    }
    case SDL_SCANCODE_ESCAPE:sound_(UiSound::Back);done_=true;break;
    case SDL_SCANCODE_RETURN:case SDL_SCANCODE_KP_ENTER:confirm();break;
    case SDL_SCANCODE_DOWN:move(1,true);break;
    case SDL_SCANCODE_UP:move(-1,true);break;
    case SDL_SCANCODE_RIGHT:move(1,false);break;
    case SDL_SCANCODE_LEFT:move(-1,false);break;
    case SDL_SCANCODE_Q:yaw_-=.16f;break;
    case SDL_SCANCODE_E:yaw_+=.16f;break;
    case SDL_SCANCODE_EQUALS:zoom_=std::min(2.4f,zoom_+.1f);break;
    case SDL_SCANCODE_MINUS:zoom_=std::max(.7f,zoom_-.1f);break;
    case SDL_SCANCODE_H:apply_(-1);sound_(UiSound::Select);done_=true;break;
    case SDL_SCANCODE_X:demo(Motion::Weapon);break;
    case SDL_SCANCODE_Y:demo(motion_==Motion::Move?Motion::Idle:Motion::Move);break;
    default:break;
    }
    return true;
}

void BestiaryScreen::draw(float ui_scale) {
    namespace theme=menu_theme;
    theme::apply();
    service();
    auto& io=ImGui::GetIO();
    const auto size=io.DisplaySize;
    const float u=std::min(size.x/1200.f,size.y/740.f);
    if(u<=0)return;
    const float text_scale=std::clamp(ui_scale,.85f,1.18f);
    const double now=ImGui::GetTime();
    if(axis_ && now>=repeat_){
        move(axis_>0?1:-1,std::abs(axis_)==2);
        repeat_=now+.16;
    }
    yaw_+=turn_*io.DeltaTime*3;
    zoom_=std::clamp(zoom_+(rt_-lt_)*io.DeltaTime,.7f,2.4f);
    auto pt=[&](float x,float y){return ImVec2(size.x*.5f+(x-600)*u,size.y*.5f+(y-370)*u);};
    auto* l=ImGui::GetForegroundDrawList();
    auto label=[&](float x,float y,float px,const std::string& text,ImU32 col,float maxw,bool title=false) {
        auto* font=title?theme::title_font():px==24?theme::gothic_font():ImGui::GetFont();
        float fs=px*u*text_scale;
        auto len=font->CalcTextSizeA(fs,FLT_MAX,0,text.c_str()).x;
        if(len>maxw*u){fs*=maxw*u/len;len=maxw*u;}
        auto p=pt(x,y);
        if(title)l->AddText(font,fs,{p.x-len*.5f+u,p.y-fs*.5f+2*u},IM_COL32(0,0,0,235),text.c_str());
        l->AddText(font,fs,{p.x-len*.5f,p.y-fs*.5f},col,text.c_str());
    };
    auto button=[&](float x,float y,float w,float h,const std::string& text,bool active=false) {
        auto a=pt(x-w/2,y-h/2),b=pt(x+w/2,y+h/2);
        bool over=ImGui::IsMouseHoveringRect(a,b,false);
        if(active||over) {
            l->AddRectFilled(a,b,over?IM_COL32(145,43,47,228):IM_COL32(98,19,36,225),3*u);
            if(active){
                theme::gem(l,pt(x-w/2,y),5*u,gold);
                theme::gem(l,pt(x+w/2,y),5*u,gold);
            }
            l->AddRect(a,b,gold,3*u);
        }
        label(x,y,active?24:22,text,active||over?gold:ivory,w-16);
        return !done_&&over&&ImGui::IsMouseClicked(0);
    };
    using P=theme::Prompt;
    const auto device=ui_layout::current_device();
    const bool pad=device!=ui_layout::Device::Keyboard;
    auto prompt=[&](float x,float y,float w,const ui_layout::Prompt& p,bool active=false) {
        const bool click=button(x,y,w,38,"",active);
        const float h=23*u;
        auto icons=[&](ImDrawList* list,float left) {
            float at=left;
            auto icon=[&](P g,const char* key) {
                ImVec2 pos{at,pt(x,y).y-h*.5f};
                at+=pad?theme::pad_glyph(list,pos,h,g,ui_layout::pad_of(device)):theme::keycap(list,pos,h,key);
            };
            icon(p.glyph,p.key);
            if(pad?p.glyph2>=0:p.key2!=nullptr){at+=3*u;icon(P(p.glyph2),p.key2);}
            return at-left;
        };
        const float badges=icons(nullptr,0)/u;
        const float width=std::min(w-badges-17,ImGui::GetFont()->CalcTextSizeA(21*u*text_scale,FLT_MAX,0,p.label.c_str()).x/u);
        icons(l,pt(x-(badges+8+width)*.5f,y).x);
        label(x+(badges+8)*.5f,y,21,p.label,active?gold:ivory,width);
        return click;
    };
    l->AddRectFilled({0,0},size,IM_COL32(10,9,17,252));
    theme::companion_art(l,{0,0},size);
    theme::atmosphere(l,size,now);
    l->AddRectFilled(pt(12,662),pt(1188,726),IM_COL32(12,6,12,190));
    theme::frame(l,pt(10,10),pt(1190,730));
    label(600,56,46,"The Bestiary",gold,450,true);
    label(1032,57,24,"Companion "+std::to_string(seat_+1),seat_colours[seat_],260);
    theme::companion_art(l,pt(48,22),pt(118,92),true);
    label(210,46,20,std::to_string(int(FamilyCount))+" families",gold,160);
    label(210,69,18,std::to_string(count)+" forms",ivory,160);
    theme::rule(l,pt(32,0).x,pt(1168,0).x,pt(0,96).y,gold);
    theme::companion_panel(l,pt(40,120),pt(297,637),u);
    constexpr float rise=467.f/(FamilyCount-1);
    for(int i=0;i<FamilyCount;++i)
        if(button(168,145+rise*i,224,rise-2,species[i].name,roster[index_].family==i)) {
            for(int j=0;j<count;++j)if(roster[j].family==i){select(remembered_[i]?remembered_[i]-1:j);sound_(UiSound::Move);break;}
        }
    auto command=[&](SDL_Scancode key){
        SDL_Event event{};event.type=SDL_EVENT_KEY_DOWN;event.key.scancode=key;process_event(event);
    };
    if(prompt(402,135,166,{P::RightStick,-1,"R",nullptr,"Random"}))command(SDL_SCANCODE_R);
    const bool pinned=journal.pinned(index_);
    if(prompt(579,135,152,{P::LeftStick,-1,"F",nullptr,pinned?"Unpin":"Pin"},pinned))command(SDL_SCANCODE_F);
    if(prompt(753,135,178,{P::Start,-1,"N",nullptr,"Next pin"}))command(SDL_SCANCODE_N);
    auto a=pt(354,156),b=pt(804,648);
    if(ImGui::IsMouseHoveringRect(a,b,false)&&ImGui::IsMouseDragging(0))yaw_+=io.MouseDelta.x*.013f/u;
    const auto accent=seat_colours[seat_];
    for(int i=0;i<3;++i) {
        auto p=pt(579,577-i*6);
        l->AddEllipseFilled(p,{179*u,24*u},IM_COL32(39+i*9,35+i*8,38+i*8,255));
        l->AddEllipse(p,{179*u,24*u},i==2?accent:IM_COL32(152,127,74,255),0,72,2*u);
    }
    if(body_) {
        if(motion_==Motion::Weapon && now-started_>=body_->clip(motion_).duration())demo(Motion::Idle);
        bool update=last_render_<0 || now-last_render_>=1./60;
        if(update) {
            preview_.render(*body_,motion_,float(now-started_),yaw_,zoom_,width,height);
            last_render_=now;
        }
        auto* tex=stage_texture(update,preview_);
        if(tex->GetTexID()!=ImTextureID_Invalid)l->AddImage(tex->GetTexRef(),a,b);
    }else label(579,363,22,error_.empty()?"Summoning...":error_,ivory,480);
    if(button(358,618,60,38,"<",true))move(-1,false);
    if(button(800,618,60,38,">",true))move(1,false);
    const auto& f=roster[index_];
    label(579,622,28,f.name,gold,350,true);
    int first=index_,last=index_;
    while(first && roster[first-1].family==f.family)--first;
    while(last+1<count && roster[last+1].family==f.family)++last;
    for(int i=first;i<=last;++i)
        theme::gem(l,pt(579+(2*i-first-last)*10,649),u*(i==index_?5:3),i==index_?gold:IM_COL32(122,111,97,255));
    theme::companion_panel(l,pt(856,120),pt(1160,637),u);
    label(1008,151,28,roles[f.role],accent,255,true);
    label(1008,186,19,std::to_string(journal.kills(index_))+" kills    /    "+
        std::to_string(journal.turbos(index_))+" Turbos",ivory,270);
    for(float y:{202.f,383.f,495.f})theme::rule(l,pt(879,0).x,pt(1137,0).x,pt(0,y).y,gold);
    label(1008,220,17,"ATTACK",gold,262);
    label(1008,244,24,weapon(f).name,ivory,266);
    label(1008,278,18,"FIGHTING STYLE",gold,262);
    label(1008,304,24,f.specialist()?(f.shot==Arrow?"Ranged":"Area blast"):f.casts()?(f.family==Priest?"Hands and fire":f.family==Demon?"Jaws and fire":"Claws and fire"):"Close combat",ivory,266);
    label(1008,338,18,"HERO TURBO",gold,262);
    label(1008,364,24,f.turbo_name(),ivory,266);
    label(1008,400,18,"TURBO BONUS",gold,262);
    label(1008,430,24,f.special(),ivory,266);
    label(1008,466,18,f.effect(),ivory,275);
    if(prompt(1008,530,255,{P::Confirm,-1,"Enter",nullptr,body_?"Recruit":error_.empty()?"Loading":"Unavailable"},bool(body_)))confirm();
    if(prompt(1008,593,255,{P::Select,-1,"H",nullptr,"Auto class"}))command(SDL_SCANCODE_H);
    theme::rule(l,pt(42,0).x,pt(1158,0).x,pt(0,661).y,gold);
    if(prompt(137,686,170,{P::Back,-1,"Esc",nullptr,"Back"}))command(SDL_SCANCODE_ESCAPE);
    if(prompt(336,686,210,{P::Alternate,-1,"X",nullptr,"Attack"}))demo(Motion::Weapon);
    if(prompt(553,686,210,{P::Extra,-1,"Y",nullptr,motion_==Motion::Move?"Idle":"Walk"}))command(SDL_SCANCODE_Y);
    if(prompt(781,686,228,{P::RightStick,-1,"Q","E","Rotate"}))yaw_+=.35f;
    if(prompt(1030,686,236,{P::Before,int(P::After),"+","-","Zoom"}))zoom_=zoom_>=2.f?1.f:zoom_+.25f;
}
} // namespace gdl
