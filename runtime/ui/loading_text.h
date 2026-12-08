#ifndef GDL_UI_LOADING_TEXT_H
#define GDL_UI_LOADING_TEXT_H
// "Loading..." in the main menu's lettering at the bottom right while the screen is black for a load
// (the title's attract fly-over starting or changing, Start Game / Exit to Menu, entering a level).
// It waits a short moment of full black first, so quick dips never flash it, fades in, and fades out as
// soon as the black starts to lift. Call inside an ImGui frame, after the black was drawn on the same list
// order (foreground), once per frame from whichever screen owns the black. Header-only; one shared state.
#include "imgui.h"
#include "layout.h"
#include "menu_theme.h"
#include <algorithm>
#include <cmath>

namespace gdl::loading_text {

inline float g_alpha=0.0f;
inline double g_last=0.0,g_black_since=-1.0;

// Still fading: the caller keeps drawing frames until this is false.
inline bool visible(){return g_alpha>0.0f;}

// black: how black the screen is (0..1). lift: pixels to raise the text above other bottom-right notes.
inline void draw(ImVec2 display,float ui_scale,float black,float lift=0.0f){
    if(display.x<=0||display.y<=0)return;
    const double now=ImGui::GetTime();
    const float dt=std::min(ImGui::GetIO().DeltaTime,0.05f);
    if(now-g_last>0.5){g_alpha=0.0f;g_black_since=-1.0;}   // not drawn for a while: start over
    g_last=now;
    if(black>=0.97f){if(g_black_since<0.0)g_black_since=now;}
    else g_black_since=-1.0;
    const bool want=g_black_since>=0.0&&now-g_black_since>=0.35;
    g_alpha=want?std::min(1.0f,g_alpha+dt/0.40f):std::max(0.0f,g_alpha-dt/0.25f);
    if(g_alpha<=0.0f)return;
    const float k=g_alpha*g_alpha*(3.0f-2.0f*g_alpha);
    const float s=ui_layout::menu_scale_for(display,ui_scale);
    ImFont *font=menu_theme::title_font();
    if(!font)return;
    static const char *kText="Loading...";
    const float px=std::round(25.0f*s),margin=std::max(16.0f,std::round(display.y*0.05f));
    const ImVec2 e=font->CalcTextSizeA(px,FLT_MAX,0,kText);
    const ImVec2 at(std::round(display.x-margin-e.x),std::round(display.y-margin-e.y-lift));
    ImDrawList *list=ImGui::GetForegroundDrawList();
    const float off=std::max(1.0f,std::round(1.5f*s));
    list->AddText(font,px,ImVec2(at.x+off,at.y+off),IM_COL32(0,0,0,int(200.0f*k)),kText);
    list->AddText(font,px,at,ui::fade(menu_theme::palette().text,k),kText);
}

}
#endif
