#pragma once
// The plaque of the first-start quality detection (agent options_extras, 2026-11-26): "Finding the best settings" while
// it measures, then "Quality set to High" / "for your NVIDIA GeForce RTX 4090" / "Change any time in Options". The look of
// the options menu's Before / After plaque (menu_theme stone panel and frame, the game's title lettering), at the top
// centre of the screen over the game. Header only; the platform draws it and gdl_options_extras_capture takes pictures.
#include "imgui.h"
#include "menu_theme.h"
#include "ui.h"
#include "ui/layout.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace gdl::quality_toast {

struct Content {
    std::string title,sub,hint;
    float progress=-1;  // 0..1 while measuring (a thin gold bar under the text), < 0 none
};
// `alpha` 0..1 (fade), `ui_scale` the settings' Menu text size.
inline void draw(ImDrawList *list,ImVec2 display,float ui_scale,const Content &c,float alpha){
    if(alpha<=0.01f||display.x<=0||display.y<=0)return;
    const float s=gdl::ui_layout::menu_scale_for(display,ui_scale);
    const auto &p=gdl::menu_theme::palette();
    ImFont *title_font=gdl::menu_theme::title_font();
    const float title_px=std::round(26*s),pad=std::round(20*s),gap=std::round(4*s);
    const float body=std::round(18*s),detail=std::round(15*s);   // over a busy game picture: larger than the menu's body text
    ui::push_font(ui::Font::Regular,body);ImFont *regular=ImGui::GetFont();ui::pop_font();
    const ImVec2 te=title_font?title_font->CalcTextSizeA(title_px,FLT_MAX,0,c.title.c_str()):ImVec2(0,0);
    const ImVec2 se=regular->CalcTextSizeA(body,FLT_MAX,0,c.sub.c_str()),he=regular->CalcTextSizeA(detail,FLT_MAX,0,c.hint.c_str());
    const float bar=c.progress>=0?std::round(4*s):0.0f;
    const float w=std::min(display.x-2*std::round(16*s),std::max({te.x,se.x,he.x,std::round(320*s)})+pad*2);
    const float h=te.y+(c.sub.empty()?0:se.y+gap)+(c.hint.empty()?0:he.y+gap)+(bar>0?bar+gap*2:0)+pad*1.3f;
    const float top=std::max(std::round(12*s),std::round(display.y*0.045f));
    const ImVec2 a(std::round(display.x*0.5f-w*0.5f),top),b(a.x+w,a.y+h);
    const int first=list->VtxBuffer.Size;
    gdl::menu_theme::stone_panel(list,a,b,6*s,true,0.94f);
    gdl::menu_theme::frame(list,a,b);
    float y=a.y+pad*0.6f;
    auto centred=[&](float tw){return std::round(display.x*0.5f-tw*0.5f);};
    if(title_font)list->AddText(title_font,title_px,ImVec2(centred(te.x),y),p.accent,c.title.c_str());
    y+=te.y+gap;
    if(!c.sub.empty()){list->AddText(regular,body,ImVec2(centred(se.x),y),p.text,c.sub.c_str());y+=se.y+gap;}
    if(!c.hint.empty()){list->AddText(regular,detail,ImVec2(centred(he.x),y),p.secondary,c.hint.c_str());y+=he.y+gap;}
    if(bar>0){
        const float bx0=a.x+pad,bx1=b.x-pad;y+=gap;
        list->AddRectFilled(ImVec2(bx0,y),ImVec2(bx1,y+bar),ui::fade(p.tertiary,0.35f),bar*0.5f);
        list->AddRectFilled(ImVec2(bx0,y),ImVec2(bx0+(bx1-bx0)*std::clamp(c.progress,0.0f,1.0f),y+bar),p.accent,bar*0.5f);
    }
    if(alpha<0.999f)for(int i=first;i<list->VtxBuffer.Size;++i){
        ImU32 &col=list->VtxBuffer[i].col;
        const ImU32 al=ImU32(float((col>>IM_COL32_A_SHIFT)&0xffu)*alpha);
        col=(col&~IM_COL32_A_MASK)|(al<<IM_COL32_A_SHIFT);
    }
}
}
