#ifndef GDL_UI_LOADING_TEXT_H
#define GDL_UI_LOADING_TEXT_H
// "Loading..." in the main menu's lettering at the bottom right while the game boots: from the first black frame
// of a launch until the title picture comes up. Nowhere else (no level loads, no Start Game / Exit to Menu, no
// attract fly-over changes). The front end owns the one-shot "still booting" flag and passes it as `loading`;
// the text eases in while it is set and eases out once it clears, always from its current strength, so a stalled
// frame or a very short boot never pops it. Call inside an ImGui frame, once per frame. Header-only; one state.
#include "imgui.h"
#include "layout.h"
#include "menu_theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gdl::loading_text {

inline float g_alpha=0.0f;
constexpr float kFadeIn=0.70f,kFadeOut=0.60f;

// Still fading: the caller keeps drawing frames until this is false.
inline bool visible(){return g_alpha>0.0f;}

// loading: the launch is still black. lift: pixels to raise the text above other bottom-right notes.
// With loading false this only finishes a fade-out; it never brings the text up.
inline void draw(ImVec2 display,float ui_scale,bool loading,float lift=0.0f,bool preparing=false,unsigned shaders=0){
    if(display.x<=0||display.y<=0)return;
    if(!loading&&g_alpha<=0.0f)return;
    // A stalled frame (the boot loads on this thread's clock) advances the fade by one small step, never a jump.
    const float dt=std::clamp(ImGui::GetIO().DeltaTime,0.0f,1.0f/30.0f);
    g_alpha=loading?std::min(1.0f,g_alpha+dt/kFadeIn):std::max(0.0f,g_alpha-dt/kFadeOut);
    if(g_alpha<=0.0f)return;
    const float k=g_alpha*g_alpha*g_alpha*(g_alpha*(g_alpha*6.0f-15.0f)+10.0f);   // smootherstep: soft at both ends
    const float s=ui_layout::menu_scale_for(display,ui_scale);
    ImFont *font=menu_theme::title_font();
    if(!font)return;
    static bool graphics=false;
    if(loading)graphics=preparing;
    const char *kText=graphics?"Preparing graphics...":"Loading...";
    char progress[64];
    if(graphics&&shaders){
        std::snprintf(progress,sizeof progress,"Preparing graphics... %u shader%s left",shaders,shaders==1?"":"s");
        kText=progress;
    }
    const float px=std::round(25.0f*s),margin=std::max(16.0f,std::round(display.y*0.05f));
    const ImVec2 e=font->CalcTextSizeA(px,FLT_MAX,0,kText);
    const ImVec2 at(std::round(display.x-margin-e.x),std::round(display.y-margin-e.y-lift)+(1.0f-k)*6.0f*s);
    ImDrawList *list=ImGui::GetForegroundDrawList();
    const float off=std::max(1.0f,std::round(1.5f*s));
    list->AddText(font,px,ImVec2(at.x+off,at.y+off),IM_COL32(0,0,0,int(200.0f*k)),kText);
    list->AddText(font,px,at,ui::fade(menu_theme::palette().text,k),kText);
}

}
#endif
