#ifndef GDL_UI_LAYOUT_H
#define GDL_UI_LAYOUT_H
// Resolution-independent layout for every menu screen (docs/pc_settings_menu.md, "Layout").
//
// - One scale for all screens: the 1080p design scaled by the window, limited by its width so 4:3
//   and narrow windows keep the whole design, times the player's "Menu text size".
// - A safe area (5% inset, at least 16 px) holds everything; header, content and footer are fixed
//   bands inside it, so button prompts (always in the footer) can never overlap content.
// - Prompts are measured before they are drawn and are dropped from the end (least important
//   first) when the footer is too narrow; they never overlap the footer's other side.
// - Diagnostics: GDL_UI_LAYOUT_LOG=FILE rewrites FILE every frame with the bounding box of every
//   text, control and prompt drawn (tools/boot/check_ui_layout.py checks overlaps and clipping).
// Header-only: used by runtime/pc_menu.cpp, front_end.cpp and runtime/ui/*.cpp.
#include "imgui.h"
#include "imgui_internal.h"
#include "menu_theme.h"
#include "ui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace gdl::ui_layout {

// The design is drawn in units of a 1080-line screen divided by 1.42 (ui.h sizes are small).
inline float scale_for(ImVec2 display,float ui_scale){
    const float by_height=display.y/760.0f,by_width=display.x*0.92f/860.0f;
    return std::clamp(std::min(by_height,by_width)*std::clamp(ui_scale,0.75f,1.5f),0.45f,6.0f);
}
// The title and options screens are slightly more compact than the first-start screens, while
// keeping desktop text and controller targets comfortably readable.
inline float menu_scale_for(ImVec2 display,float ui_scale){return std::max(0.8f*std::min(ui_scale,1.0f),scale_for(display,ui_scale)*0.84f);}
struct Frame {
    ImVec2 display;
    ImRect safe;      // everything is drawn inside this
    ImRect header,body,help,footer; // bands inside `safe` (help may be empty)
    float s=1;        // ui::scale() after begin()
};
// Lays the bands out: `header_u` and `footer_u` in design units; `help_u` 0 for none.
inline Frame make_frame(ImVec2 display,float s,float header_u,float footer_u,float help_u=0){
    Frame f;f.display=display;f.s=s;
    const float inset_x=std::max(16.0f,display.x*0.05f),inset_y=std::max(12.0f,display.y*0.045f);
    f.safe=ImRect(ImVec2(inset_x,inset_y),ImVec2(display.x-inset_x,display.y-inset_y));
    const float h=header_u*s,ft=footer_u*s,hp=help_u*s;
    f.header=ImRect(f.safe.Min,ImVec2(f.safe.Max.x,f.safe.Min.y+h));
    f.footer=ImRect(ImVec2(f.safe.Min.x,f.safe.Max.y-ft),f.safe.Max);
    f.help=ImRect(ImVec2(f.safe.Min.x,f.footer.Min.y-hp),ImVec2(f.safe.Max.x,f.footer.Min.y));
    f.body=ImRect(ImVec2(f.safe.Min.x,f.header.Max.y),ImVec2(f.safe.Max.x,f.help.Min.y));
    return f;
}
// A centred column of at most `max_u` design units inside `r`.
inline ImRect column(const ImRect &r,float max_u,float s){
    const float w=std::min(r.GetWidth(),max_u*s);
    const float x=std::round(r.Min.x+(r.GetWidth()-w)*0.5f);
    return ImRect(ImVec2(x,r.Min.y),ImVec2(x+w,r.Max.y));
}

// ---- Layout log (diagnostic).
struct Log {
    std::string path;bool enabled=false;std::string lines;std::string screen;
};
inline Log &log(){
    static Log value=[]{Log l;if(const char *p=std::getenv("GDL_UI_LAYOUT_LOG");p&&*p){l.path=p;l.enabled=true;}return l;}();
    return value;
}
inline void begin(const char *screen,ImVec2 display){
    auto &l=log();if(!l.enabled)return;
    l.screen=screen;char head[160];std::snprintf(head,sizeof head,"F\t%s\t%.0f\t%.0f\n",screen,double(display.x),double(display.y));l.lines=head;
}
// One element: layer (header, body, help, footer, modal), an id, its box, and for text the width it
// needs and the width it was given (0: not text). Region rows (kind R) give the bands themselves.
inline void item(const char *layer,const std::string &id,const ImRect &r,float need=0,float have=0,char kind='I'){
    auto &l=log();if(!l.enabled)return;
    // Inside a scrolling page: elements fully scrolled away are not recorded; elements cut by the
    // page's edge are recorded as kind P (the check fails on them; rows hide themselves instead).
    if(kind=='I'){
        ImGuiWindow *w=GImGui?GImGui->CurrentWindow:nullptr;
        if(w&&(w->Flags&ImGuiWindowFlags_ChildWindow)){
            if(!w->ClipRect.Overlaps(r))return;
            if(!w->ClipRect.Contains(ImRect(r.Min+ImVec2(0.5f,0.5f),r.Max-ImVec2(0.5f,0.5f))))kind='P';
        }
    }
    char row[512];
    std::snprintf(row,sizeof row,"%c\t%s\t%s\t%.1f\t%.1f\t%.1f\t%.1f\t%.1f\t%.1f\n",kind,layer,id.c_str(),double(r.Min.x),double(r.Min.y),double(r.Max.x),double(r.Max.y),double(need),double(have));
    l.lines+=row;
}
inline void region(const char *layer,const ImRect &r){item(layer,layer,r,0,0,'R');}
// Marks the log so a block cut by the page edge can withdraw what it recorded (see Hideable).
inline size_t mark(){return log().lines.size();}
inline void truncate(size_t at){auto &l=log();if(l.enabled&&at<=l.lines.size())l.lines.resize(at);}
// A block of a scrolling page (a row, a title, a note) that is only shown when it is wholly visible:
// a block cut by the top or bottom edge is made invisible, so the list always ends on a whole row;
// the fade and arrow at the edge say that it continues.
struct Hideable {
    ImDrawList *list=nullptr;int vtx=0;size_t log_at=0;
    void begin(){list=ImGui::GetWindowDrawList();vtx=list->VtxBuffer.Size;log_at=mark();}
    bool end(float top,float bottom,const std::string &id){
        ImGuiWindow *w=GImGui->CurrentWindow;
        const ImRect clip=w->ClipRect,box(ImVec2(clip.Min.x,top),ImVec2(clip.Max.x,bottom));
        if(!clip.Overlaps(box)||(box.Min.y>=clip.Min.y-0.5f&&box.Max.y<=clip.Max.y+0.5f))return false;
        for(int i=vtx;i<list->VtxBuffer.Size;++i)list->VtxBuffer[i].col&=~IM_COL32_A_MASK;
        truncate(log_at);item("body",id,box,0,0,'H');
        return true;
    }
};
// Last ImGui item (a control) as a log element; clipped items (scrolled away) are left out.
inline void last_item(const char *layer,const std::string &id){
    if(!log().enabled)return;
    ImGuiContext &g=*GImGui;
    const ImRect r(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
    if(g.CurrentWindow&&!g.CurrentWindow->ClipRect.Overlaps(r))return;
    ImRect clipped=r;if(g.CurrentWindow){clipped.ClipWithFull(g.CurrentWindow->ClipRect);}
    if(clipped.GetHeight()<r.GetHeight()-0.5f)return; // partly scrolled out: not judged
    item(layer,id,r);
}
inline void end(){
    auto &l=log();if(!l.enabled||l.lines.empty())return;
    if(FILE *f=std::fopen(l.path.c_str(),"wb")){std::fwrite(l.lines.data(),1,l.lines.size(),f);std::fclose(f);}
}

// ---- Text helpers that record what they draw.
// Draws `text` at `at` (top-left); returns its size. `limit` > 0 shortens it with an ellipsis to fit,
// and the log records the full width it needed against the room it had.
inline ImVec2 text(ImDrawList *list,const char *layer,const std::string &id,ImVec2 at,const std::string &value,ui::Font font,float size,ImU32 color,float limit=0){
    // The full width is only needed to decide on a cut and for the layout log: skip measuring (and copying) otherwise.
    ImVec2 full(0,0);
    if(limit>0||log().enabled)full=ui::text_size(value.c_str(),font,size);
    std::string fitted;const std::string *shown=&value;
    if(limit>0&&full.x>limit){fitted=ui::fit_end(value,font,size,limit);shown=&fitted;}
    ui::push_font(font,size);
    const ImVec2 e=ImGui::CalcTextSize(shown->c_str());
    if(list)list->AddText(ImVec2(std::round(at.x),std::round(at.y)),color,shown->c_str());
    ui::pop_font();
    item(layer,id,ImRect(at,at+e),full.x,limit>0?limit:full.x);
    return e;
}
// The game's title lettering (FONT32), with a soft shadow.
inline ImVec2 title(ImDrawList *list,const char *layer,const std::string &id,ImVec2 at,const char *value,float px,ImU32 color,float limit=0){
    ImFont *font=menu_theme::title_font();
    ImVec2 e=font->CalcTextSizeA(px,FLT_MAX,0,value);
    float size=px;
    if(limit>0&&e.x>limit){size=px*limit/e.x;e=font->CalcTextSizeA(size,FLT_MAX,0,value);} // shrink, never clip
    const float off=std::max(1.0f,std::round(size*0.05f));
    if(list){
        list->AddText(font,size,ImVec2(std::round(at.x)+off,std::round(at.y)+off),IM_COL32(0,0,0,200),value);
        list->AddText(font,size,ImVec2(std::round(at.x),std::round(at.y)),color,value);
    }
    item(layer,id,ImRect(at,at+e),e.x,limit>0?limit:e.x);
    return e;
}

// ---- Button prompts.
enum class Device { Keyboard, Xbox, PlayStation, Nintendo };
inline menu_theme::Pad pad_of(Device d){
    return d==Device::PlayStation?menu_theme::Pad::PlayStation:d==Device::Nintendo?menu_theme::Pad::Nintendo:menu_theme::Pad::Xbox;
}
struct Prompt {
    menu_theme::Prompt glyph;        // controller button
    int glyph2=-1;                   // optional second button (int(menu_theme::Prompt)), e.g. LB / RB
    const char *key=nullptr,*key2=nullptr; // keyboard keycaps
    std::string label;
};
// Width of one prompt; draws it when list != null. Records glyph and label.
inline float prompt(ImDrawList *list,ImVec2 at,float height,const Prompt &p,Device d,size_t index){
    const bool pad=d!=Device::Keyboard;const auto style=pad_of(d);
    float x=at.x;const float gap=std::round(height*0.22f);
    auto glyph=[&](menu_theme::Prompt g,const char *key){
        const float w=pad?menu_theme::pad_glyph(list,ImVec2(x,at.y),height,g,style):menu_theme::keycap(list,ImVec2(x,at.y),height,key?key:"?");
        if(list)item("footer","glyph"+std::to_string(index)+":"+(key?key:"pad"),ImRect(ImVec2(x,at.y),ImVec2(x+w,at.y+height)));
        x+=w;
    };
    glyph(p.glyph,p.key);
    if(p.glyph2>=0||p.key2){x+=gap*0.5f;glyph(menu_theme::Prompt(p.glyph2>=0?p.glyph2:0),p.key2);}
    x+=gap;
    const float font_px=ui::size::kBody;
    const ImVec2 e=ui::text_size(p.label.c_str(),ui::Font::Regular,font_px);
    if(list){
        const ImVec2 t(x,std::round(at.y+(height-e.y)*0.5f));
        text(list,"footer","prompt"+std::to_string(index)+":"+p.label,t,p.label,ui::Font::Regular,font_px,ui::palette().secondary);
    }
    x+=e.x;
    return x-at.x;
}
// Draws as many prompts as fit in `room` (left to right in order of importance); returns the width used.
// right_align: the row ends at at.x + room instead of starting at at.x.
inline float prompts(ImDrawList *list,ImVec2 at,float height,float room,const std::vector<Prompt> &items,Device d,bool right_align=false,std::vector<ImRect> *rects=nullptr){
    const float spacing=std::round(height*0.9f);
    std::vector<float> widths;float total=0;
    for(size_t i=0;i<items.size();++i){
        const float w=prompt(nullptr,at,height,items[i],d,i);
        if(total+(widths.empty()?0:spacing)+w>room)break;
        total+=(widths.empty()?0:spacing)+w;widths.push_back(w);
    }
    float x=right_align?at.x+room-total:at.x;
    if(rects)rects->clear();
    for(size_t i=0;i<widths.size();++i){
        prompt(list,ImVec2(x,at.y),height,items[i],d,i);
        if(rects)rects->push_back(ImRect(ImVec2(x,at.y),ImVec2(x+widths[i],at.y+height)));
        x+=widths[i]+spacing;
    }
    return total;
}
// Makes each drawn prompt a mouse target (inside an ImGui window); returns the index clicked or -1.
inline int prompt_clicks(const std::vector<ImRect> &rects){
    int clicked=-1;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav,true);
    for(size_t i=0;i<rects.size();++i){
        ImGui::SetCursorScreenPos(rects[i].Min);ImGui::PushID(int(9000+i));
        if(ImGui::InvisibleButton("##prompt",rects[i].GetSize()))clicked=int(i);
        if(ImGui::IsItemHovered())ImGui::GetWindowDrawList()->AddRect(rects[i].Min-ImVec2(4,3),rects[i].Max+ImVec2(4,3),ui::fade(ui::palette().accent,0.6f),4.0f);
        ImGui::PopID();
    }
    ImGui::PopItemFlag();
    return clicked;
}
// The device whose prompts to show: the player's forced style, else the device used last.
inline Device device(bool gamepad_last,menu_theme::Pad style){
    if(!gamepad_last)return Device::Keyboard;
    return style==menu_theme::Pad::PlayStation?Device::PlayStation:style==menu_theme::Pad::Nintendo?Device::Nintendo:Device::Xbox;
}
// Diagnostic GDL_MENU_PROMPTS=keyboard|xbox|playstation|nintendo forces the prompt device.
inline bool forced_device(Device &d){
    const char *v=std::getenv("GDL_MENU_PROMPTS");if(!v||!*v)return false;
    const std::string s=v;d=s=="keyboard"?Device::Keyboard:s=="playstation"?Device::PlayStation:s=="nintendo"?Device::Nintendo:Device::Xbox;
    return true;
}
// The input the player used last, shared by every menu screen: Platform::pump notes each event before any screen
// sees it, so a screen opened from another (title -> Achievements, Options, ...) keeps the same device's prompts.
struct LastInput { bool gamepad=false; menu_theme::Pad pad=menu_theme::Pad::Xbox; };
inline LastInput &last_input(){static LastInput l;return l;}
inline void note_keyboard(){last_input().gamepad=false;}
inline void note_gamepad(menu_theme::Pad pad){last_input().gamepad=true;last_input().pad=pad;}
inline bool gamepad_last(){Device d=device(last_input().gamepad,last_input().pad);forced_device(d);return d!=Device::Keyboard;}
inline Device current_device(){Device d=device(last_input().gamepad,last_input().pad);forced_device(d);return d;}

// ---- Shared look: the quiet backdrop, the thin gold rule and the focus bar.
// The shared backdrop of every full-screen menu: dark smoke over whatever is behind, a warm glow from below and
// drifting embers (menu_theme::atmosphere). `alpha` is the cover of the dark fill (0..255).
inline void backdrop(ImDrawList *bg,ImVec2 display,int alpha=205){
    bg->AddRectFilled(ImVec2(0,0),display,IM_COL32(7,5,6,alpha));
    menu_theme::atmosphere(bg,display,ImGui::GetTime(),std::clamp(float(alpha)/205.0f,0.35f,1.0f));
}
inline void rule(ImDrawList *list,float x0,float x1,float y,float alpha=0.55f){
    menu_theme::rule(list,x0,x1,y,ui::fade(ui::palette().accent,alpha));
}
// The focus: a band of torchlight from the left (bright gold edge, warm fill fading to the right, gold hairlines).
inline void focus_bar(ImDrawList *list,ImRect r,float s,float strength=1.0f){
    if(strength<=0.0f)return;
    const auto &c=ui::palette();
    const float k=strength*(0.92f+0.08f*float(std::sin(ImGui::GetTime()*2.6)));
    const ImU32 warm=ui::fade(c.accent,0.30f*k),cool=ui::fade(c.accent,0.06f*k);
    list->AddRectFilledMultiColor(r.Min,r.Max,warm,cool,cool,warm);
    const float t=std::max(1.0f,std::round(s));
    const ImU32 line=ui::fade(c.accent,0.70f*k),fade=ui::fade(c.accent,0.0f);
    list->AddRectFilledMultiColor(r.Min,ImVec2(r.Max.x,r.Min.y+t),line,fade,fade,line);
    list->AddRectFilledMultiColor(ImVec2(r.Min.x,r.Max.y-t),r.Max,line,fade,fade,line);
    const float edge=std::max(2.0f,std::round(3*s));
    list->AddRectFilled(r.Min,ImVec2(r.Min.x+edge,r.Max.y),ui::fade(c.accent,strength));
    list->AddRectFilled(r.Min,ImVec2(r.Min.x+edge*3,r.Max.y),ui::fade(c.accent,0.16f*k));
}
// A screen heading in the game's title lettering: warm gold fading down to bronze, a soft glow, and gold rules with a
// gem at their ends on both sides. Centred on `cx`; returns its size.
inline ImVec2 heading(ImDrawList *list,const char *layer,const std::string &id,float cx,float y,const char *value,float px,float limit=0){
    const float s=ui::scale();
    ImFont *font=menu_theme::title_font();
    ImVec2 e=font->CalcTextSizeA(px,FLT_MAX,0,value);
    if(limit>0)e.x=std::min(e.x,limit);
    const ImVec2 at(std::round(cx-e.x*0.5f),std::round(y));
    // Glow behind the lettering.
    list->AddRectFilledMultiColor(ImVec2(at.x-px*0.6f,at.y+e.y*0.15f),ImVec2(cx,at.y+e.y*0.95f),IM_COL32(255,170,60,0),IM_COL32(255,170,60,26),IM_COL32(255,170,60,26),IM_COL32(255,170,60,0));
    list->AddRectFilledMultiColor(ImVec2(cx,at.y+e.y*0.15f),ImVec2(at.x+e.x+px*0.6f,at.y+e.y*0.95f),IM_COL32(255,170,60,26),IM_COL32(255,170,60,0),IM_COL32(255,170,60,0),IM_COL32(255,170,60,26));
    const int first=list->VtxBuffer.Size;
    title(list,layer,id,at,value,px,IM_COL32_WHITE,limit);
    // The shadow title() drew stays dark: only shade the bright pass (the last half of what it added).
    const int count=list->VtxBuffer.Size-first;
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(list,first+count/2,list->VtxBuffer.Size,ImVec2(at.x,at.y+e.y*0.2f),ImVec2(at.x,at.y+e.y*0.95f),
                                                  IM_COL32(255,236,186,255),IM_COL32(214,150,58,255));
    const float gap=std::round(18*s),len=std::round(std::min(150.0f*s,px*3.2f)),ry=std::round(at.y+e.y*0.56f),t=std::max(1.0f,std::round(s));
    const ImU32 gold=IM_COL32(222,172,74,220),clear=IM_COL32(222,172,74,0);
    list->AddRectFilledMultiColor(ImVec2(at.x-gap-len,ry),ImVec2(at.x-gap,ry+t),clear,gold,gold,clear);
    list->AddRectFilledMultiColor(ImVec2(at.x+e.x+gap,ry),ImVec2(at.x+e.x+gap+len,ry+t),gold,clear,clear,gold);
    menu_theme::gem(list,ImVec2(at.x-gap,ry+t*0.5f),std::round(4.5f*s),gold);
    menu_theme::gem(list,ImVec2(at.x+e.x+gap,ry+t*0.5f),std::round(4.5f*s),gold);
    return e;
}

}
#endif
