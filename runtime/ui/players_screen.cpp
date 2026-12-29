#include "players_screen.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "ui.h"
#include "layout.h"
#include <SDL3/SDL.h>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <iostream>
namespace gdl {
namespace theme=menu_theme;
PlayersScreen::PlayersScreen(Pads pads,Finish finish,std::array<std::string,4> keyboard_hints)
    :pads_(std::move(pads)),finish_(std::move(finish)),keyboard_(std::move(keyboard_hints)){}
void PlayersScreen::finish(bool keep){
    if(done_)return;
    done_=true;
    if(!keep){std::cout<<"Players screen: closed without changes"<<std::endl;return;}
    // Free slots get no controller while at least one player joined (the keyboard still plays them);
    // with nobody joined the automatic assignment stays.
    const bool any=std::any_of(slots_.begin(),slots_.end(),[](const std::string &s){return !s.empty();});
    std::array<std::string,4> ids;
    for(unsigned p=0;p<4;++p)ids[p]=!slots_[p].empty()?slots_[p]:any?"none":"auto";
    std::cout<<"Players screen: P1 "<<ids[0]<<" | P2 "<<ids[1]<<" | P3 "<<ids[2]<<" | P4 "<<ids[3]<<std::endl;
    if(finish_)finish_(ids);
}
bool PlayersScreen::process_event(const SDL_Event &event){
    if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN){
        const auto pads=pads_?pads_():std::vector<PlayersScreenPad>{};
        const auto found=std::find_if(pads.begin(),pads.end(),[&](const PlayersScreenPad &p){return p.instance_id==event.gbutton.which;});
        if(found==pads.end())return true;
        const auto slot=std::find(slots_.begin(),slots_.end(),found->key);
        const auto button=SDL_GamepadButton(event.gbutton.button);
        if(slot!=slots_.end()){
            const int p=int(slot-slots_.begin());
            if(button==SDL_GAMEPAD_BUTTON_EAST){slot->clear();names_[size_t(p)].clear();std::cout<<"Players screen: P"<<p+1<<" left"<<std::endl;}
            else if(button==SDL_GAMEPAD_BUTTON_START)finish(true);
            return true;
        }
        if(button==SDL_GAMEPAD_BUTTON_EAST){finish(false);return true;}
        if(button==SDL_GAMEPAD_BUTTON_GUIDE)return true;
        const auto free=std::find(slots_.begin(),slots_.end(),std::string());
        if(free==slots_.end())return true;
        const size_t p=size_t(free-slots_.begin());
        *free=found->key;names_[p]=found->name;types_[p]=found->type;flash_[p]=ImGui::GetCurrentContext()?ImGui::GetTime():0.0;
        std::cout<<"Players screen: P"<<p+1<<" joined with "<<found->name<<" ("<<found->type<<")"<<std::endl;
        return true;
    }
    if(event.type==SDL_EVENT_KEY_DOWN&&!event.key.repeat){
        if(event.key.scancode==SDL_SCANCODE_RETURN||event.key.scancode==SDL_SCANCODE_KP_ENTER){finish(true);return true;}
        if(event.key.scancode==SDL_SCANCODE_ESCAPE){finish(false);return true;}
        return true;
    }
    if(event.type==SDL_EVENT_GAMEPAD_REMOVED){
        // A controller unplugged here leaves its slot.
        const auto pads=pads_?pads_():std::vector<PlayersScreenPad>{};
        for(size_t p=0;p<4;++p)if(!slots_[p].empty()&&std::none_of(pads.begin(),pads.end(),[&](const PlayersScreenPad &x){return x.key==slots_[p];})){slots_[p].clear();names_[p].clear();}
        return false;
    }
    return event.type==SDL_EVENT_GAMEPAD_BUTTON_UP||event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION||event.type==SDL_EVENT_KEY_UP;
}
void PlayersScreen::draw(float ui_scale){
    const ImVec2 display=ImGui::GetIO().DisplaySize;
    if(display.x<=0||display.y<=0)return;
    namespace L=ui_layout;
    theme::ensure_loaded(pc_menu_host_info().disk_image);theme::apply();ui::set_dark(true);
    const float s=L::scale_for(display,ui_scale);
    ui::apply_style(s);ui::begin_frame(ImGui::GetIO().DeltaTime);
    const auto &c=ui::palette();const double now=ImGui::GetTime();
    L::begin("players",display);
    ImDrawList *list=ImGui::GetForegroundDrawList();
    L::backdrop(ImGui::GetBackgroundDrawList(),display,225);
    const L::Frame f=L::make_frame(display,s,92,48);
    const ImRect head=L::column(f.header,1100,s),body=L::column(f.body,1100,s),foot=L::column(f.footer,1100,s);
    L::region("header",head);L::region("body",body);L::region("footer",foot);
    const float cx=std::round((head.Min.x+head.Max.x)*0.5f);
    {
        const float px=std::round(36*s);const ImVec2 e=theme::title_font()->CalcTextSizeA(px,FLT_MAX,0,"Players");
        L::title(list,"header","title",ImVec2(cx-std::min(e.x,head.GetWidth())*0.5f,head.Min.y),"Players",px,c.text,head.GetWidth());
        const char *t="Press a button on your controller to join. Up to four players on this PC.";
        const ImVec2 te=ui::text_size(t,ui::Font::Regular,ui::size::kBody);
        L::text(list,"header","hint",ImVec2(cx-std::min(te.x,head.GetWidth())*0.5f,head.Min.y+e.y+std::round(8*s)),t,ui::Font::Regular,ui::size::kBody,c.secondary,head.GetWidth());
    }
    // Four cards in a row, or two by two when the screen is narrow.
    const float gap=std::round(16*s);
    const bool wide=(body.GetWidth()-3*gap)/4.0f>=190*s;
    const int cols=wide?4:2,rows_n=wide?1:2;
    const float card_w=std::floor((body.GetWidth()-gap*float(cols-1))/float(cols));
    const float card_h=std::min(std::round(200*s),std::floor((body.GetHeight()-std::round(24*s)-gap*float(rows_n-1))/float(rows_n)));
    const float top=body.Min.y+std::round(16*s);
    // The cabinet's player colours, in seat order: yellow, blue, red, green (hero_roster::player_colour). Red and yellow
    // were the wrong way round here, so player 1 joined on a red card and played in yellow.
    static const ImU32 colours[4]={IM_COL32(220,190,60,255),IM_COL32(70,110,210,255),IM_COL32(200,60,50,255),IM_COL32(70,170,90,255)};
    for(int p=0;p<4;++p){
        const int col=p%cols,row=p/cols;
        const ImVec2 a(std::round(body.Min.x+col*(card_w+gap)),std::round(top+row*(card_h+gap))),b(a.x+card_w,a.y+card_h);
        const bool joined=!slots_[size_t(p)].empty();
        list->AddRectFilled(a,b,IM_COL32(20,15,22,235),5*s);
        list->AddRect(a,b,joined?ui::fade(c.accent,0.8f):ui::fade(c.separator,0.9f),5*s,std::max(1.0f,s*(joined?2.0f:1.0f)));
        list->AddRectFilled(ImVec2(a.x,a.y),ImVec2(b.x,a.y+std::round(6*s)),colours[p],5*s,ImDrawFlags_RoundCornersTop);
        const float pad=std::round(14*s),room=card_w-2*pad;
        float y=a.y+std::round(20*s);
        const std::string name="Player "+std::to_string(p+1);
        const ImVec2 ne=ui::text_size(name.c_str(),ui::Font::Semibold,ui::size::kLead+2);
        L::text(list,"body","card"+std::to_string(p)+":name",ImVec2(a.x+std::round((card_w-std::min(ne.x,room))*0.5f),y),name,ui::Font::Semibold,ui::size::kLead+2,c.text,room);
        y+=ne.y+std::round(18*s);
        auto centre=[&](const std::string &id,const std::string &text,ui::Font font,float size,ImU32 color){
            const ImVec2 e=ui::text_size(text.c_str(),font,size);
            const ImVec2 r=L::text(list,"body","card"+std::to_string(p)+":"+id,ImVec2(a.x+std::round((card_w-std::min(e.x,room))*0.5f),y),text,font,size,color,room);
            y+=r.y+std::round(6*s);
        };
        if(joined){
            const float pulse=float(std::clamp(1.0-(now-flash_[p])/0.6,0.0,1.0));
            centre("state","Joined",ui::Font::Semibold,ui::size::kBody,ui::mix(c.accent,IM_COL32_WHITE,pulse*0.5f));
            centre("device",names_[size_t(p)],ui::Font::Regular,ui::size::kDetail+0.5f,c.text);
            if(!types_[size_t(p)].empty())centre("type",types_[size_t(p)],ui::Font::Regular,ui::size::kDetail,c.secondary);
        }else{
            const float alpha=0.6f+0.4f*float(std::sin(now*3.0+p));
            centre("state","Press a button to join",ui::Font::Regular,ui::size::kBody,ui::fade(c.accent,alpha));
        }
        if(!keyboard_[size_t(p)].empty()){
            const std::string k="Keyboard: "+keyboard_[size_t(p)];
            const ImVec2 e=ui::text_size(k.c_str(),ui::Font::Regular,ui::size::kDetail);
            L::text(list,"body","card"+std::to_string(p)+":keys",ImVec2(a.x+std::round((card_w-std::min(e.x,room))*0.5f),b.y-e.y-std::round(14*s)),k,ui::Font::Regular,ui::size::kDetail,c.tertiary,room);
        }
    }
    L::Device d=L::Device::Xbox;L::forced_device(d);
    std::vector<L::Prompt> prompts={{theme::Prompt::Confirm,-1,"Enter",nullptr,"Join"},{theme::Prompt::Back,-1,"Esc",nullptr,"Leave"},
        {theme::Prompt::Start,-1,"Enter",nullptr,"Done"}};
    if(d==L::Device::Keyboard)prompts={{theme::Prompt::Confirm,-1,"Enter",nullptr,"Done"},{theme::Prompt::Back,-1,"Esc",nullptr,"Back without changes"}};
    const float ph=std::round(24*s);
    const float used=L::prompts(nullptr,ImVec2(),ph,foot.GetWidth(),prompts,d);
    L::prompts(list,ImVec2(std::round(cx-used*0.5f),foot.Min.y+std::round((foot.GetHeight()-ph)*0.5f)),ph,foot.GetWidth(),prompts,d);
    L::end();
}
}
