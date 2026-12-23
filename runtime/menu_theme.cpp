#include "menu_theme.h"
#include "fsys.h"
#include "import/texture_cache.h"
#include "ui_gdl.h"
#include "imgui_internal.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

namespace gdl::menu_theme {
namespace {

// ---- Colours: obsidian and smoke, aged bronze and torch gold, bone-ivory lettering (the game's dark castle halls,
// its shop and character-select frames, parchment scrolls and the white uncial title font). One palette for every
// menu screen (title, pause, options, achievements, multiplayer) so they read as one set.
constexpr ui::Palette kPalette = {
    IM_COL32(13, 10, 12, 250),    // background
    IM_COL32(8, 6, 8, 255),       // sidebar
    IM_COL32(27, 21, 23, 255),    // surface
    IM_COL32(240, 229, 207, 255), // text: bone ivory
    IM_COL32(190, 174, 150, 255), // secondary
    IM_COL32(130, 116, 102, 255), // tertiary
    IM_COL32(78, 62, 52, 255),    // separator: dark bronze
    IM_COL32(38, 29, 30, 255),    // control
    IM_COL32(56, 42, 40, 255),    // control_hover
    IM_COL32(74, 56, 48, 255),    // control_active
    IM_COL32(196, 150, 62, 255),  // primary: gold
    IM_COL32(228, 184, 90, 255),  // primary_hover
    IM_COL32(30, 17, 8, 255),     // primary_text
    IM_COL32(242, 192, 84, 255),  // accent: torch gold
    IM_COL32(242, 192, 84, 46),   // accent_soft
    IM_COL32(214, 70, 52, 255),   // danger: blood red
    IM_COL32(122, 200, 112, 255), // success: emerald
    IM_COL32(0, 0, 0, 170),       // overlay
};
constexpr ImU32 kPewter = IM_COL32(148, 132, 116, 255);
constexpr ImU32 kPewterDark = IM_COL32(60, 46, 40, 255);
constexpr ImU32 kGold = IM_COL32(222, 172, 74, 255);
constexpr ImU32 kBronze = IM_COL32(150, 108, 52, 255);

struct Rgba { int w = 0, h = 0; std::vector<uint32_t> pixels; };
struct TitleGlyph { int x = 0, y = 0, w = 0; bool present = false; };
struct Loaded {
    bool attempted = false, art = false;
    std::string status = "Game art: not loaded (no game disk image was named)";
    std::array<Rgba, size_t(Art::Count)> images;
    std::vector<uint8_t> title_alpha; // 256 x 256 A8 (FONT32)
    int title_width = 0, title_height = 0, title_cell = 32;
    std::array<TitleGlyph, 128> glyphs{};
};
Loaded &loaded(){static Loaded value;return value;}

extern "C" { extern const unsigned char gdl_font_gothic[]; extern const unsigned gdl_font_gothic_size; }
extern "C" { extern const unsigned char gdl_font_title[]; extern const unsigned gdl_font_title_size; }
extern "C" { extern const unsigned char gdl_achievement_emblems[]; extern const unsigned gdl_achievement_emblems_size; }
extern "C" { extern const unsigned char gdl_companion_book[],gdl_companion_chapel[];
             extern const unsigned gdl_companion_book_size,gdl_companion_chapel_size; }
extern "C" { extern const unsigned char gdl_hud_items[]; extern const unsigned gdl_hud_items_size; }
// The game's own 32-pixel bitmap lettering (FONT32) blurs when scaled to menu sizes on large screens; the menus use
// New Rocker, a vector face in the same spirit (also the HD HUD's lettering). GDL_MENU_GAME_LETTERING=1 brings FONT32 back.
bool game_lettering(){
    static const bool on=[]{const char *v=std::getenv("GDL_MENU_GAME_LETTERING");return v&&std::string(v)=="1";}();
    return on;
}
struct AtlasState {
    ImFontAtlas *atlas = nullptr;
    unsigned generation = 0;
    ImFont *title = nullptr;
    ImFont *gothic = nullptr;          // Grenze Gotisch (achievement pop-up)
    std::array<ImFontAtlasRectId, size_t(Art::Count)> rects{};
    ImFontAtlasRectId logo_pixels = ImFontAtlasRectId_Invalid; // the logo repeated kLogoPixelScale times per pixel
    bool logo_hd = false;              // logo_pixels holds the HD HUD pack's 8x image (filtered) instead
    ImFontAtlasRectId hud_font_rect = ImFontAtlasRectId_Invalid; // HD HUD 16 x 8 glyph atlas (a31e5e1ec700002b)
    int hud_font_w = 0, hud_font_h = 0;
    uint64_t texture_revision = 0;     // textures::revision when registered (HD HUD switch or pack changed)
};
// The logo is also kept enlarged by whole pixels (nearest neighbour). Drawn at n <= kLogoPixelScale
// source pixels per screen block, every screen pixel then samples the middle of one enlarged texel,
// so the filter never blends neighbouring logo pixels: a hard-edged, pixel-perfect picture.
constexpr int kLogoPixelScale = 8;
AtlasState &atlas_state(){static AtlasState value;return value;}

uint32_t pack(int r,int g,int b,int a){return IM_COL32(std::clamp(r,0,255),std::clamp(g,0,255),std::clamp(b,0,255),std::clamp(a,0,255));}
uint16_t le16(const std::vector<uint8_t> &d,size_t o){return uint16_t(d[o]|d[o+1]<<8);}
uint32_t le32(const std::vector<uint8_t> &d,size_t o){return uint32_t(d[o])|uint32_t(d[o+1])<<8|uint32_t(d[o+2])<<16|uint32_t(d[o+3])<<24;}

// One texture bank: objects.rom (the arcade v0 layout described by the public
// gdl_tools definitions: header at 0x40, object blocks of 140 bytes, bitmap
// blocks of 80 bytes, named bitmap definitions of 36 bytes) and textures.rom.
struct Bank {
    std::vector<uint8_t> objects,textures;
    bool find(const char *name,size_t &block,int &w,int &h) const {
        if(objects.size()<0x68)return false;
        const uint32_t def_count=le32(objects,0x44),def_ptr=le32(objects,0x5c),object_count=le32(objects,0x60),bitmap_count=le32(objects,0x64);
        const size_t bitmaps=0x68+size_t(object_count)*140;
        if(name&&name[0]=='#'&&name[1]!='\0'){
            char *end=nullptr;
            const unsigned long index=std::strtoul(name+1,&end,10);
            if(!end||*end!='\0'||index>=bitmap_count)return false;
            block=bitmaps+size_t(index)*80;
            if(block+80>objects.size())return false;
            w=le16(objects,block+4);h=le16(objects,block+6);
            return w>0&&h>0&&w<=1024&&h<=1024;
        }
        for(uint32_t i=0;i<def_count&&i<4096;++i){
            const size_t o=size_t(def_ptr)+size_t(i)*36;
            if(o+36>objects.size())return false;
            char text[31]={};std::memcpy(text,&objects[o],30);
            if(std::strcmp(text,name))continue;
            const uint16_t index=le16(objects,o+30);
            w=le16(objects,o+32);h=le16(objects,o+34);
            if(index>=bitmap_count)return false;
            block=bitmaps+size_t(index)*80;
            if(block+80>objects.size())return false;
            return le16(objects,block+4)==w&&le16(objects,block+6)==h&&w>0&&h>0&&w<=1024&&h<=1024;
        }
        return false;
    }
    bool decode(const char *name,Rgba &image,std::vector<uint8_t> *alpha=nullptr) const {
        size_t block=0;int w=0,h=0;
        if(!find(name,block,w,h))return false;
        const int format=objects[block+2];
        const size_t at=le32(objects,block+8);
        const size_t pixels=size_t(w)*size_t(h);
        const size_t bytes=pixels*(format>=8?2u:1u);
        if(at+bytes>textures.size())return false;
        // 3dfx narrow-channel compression (YIQ 4:2:2) tables for the YIQ formats.
        const size_t t=block+32;
        int Y[16],A[4][3],B[4][3];
        for(int i=0;i<16;++i)Y[i]=objects[t+i];
        for(int i=0;i<4;++i)for(int pass=0;pass<2;++pass){
            const uint32_t v=le32(objects,t+16+size_t(pass)*16+size_t(i)*4);
            for(int c=0;c<3;++c){int x=int((v>>(18-9*c))&0x1ff);if(x&0x100)x-=0x200;(pass?B:A)[i][c]=x;}
        }
        auto yiq=[&](unsigned v,int alpha_value){
            const int y=Y[v>>4];const int *i=A[(v>>2)&3],*q=B[v&3];
            return pack(y+i[0]+q[0],y+i[1]+q[1],y+i[2]+q[2],alpha_value);
        };
        image.w=w;image.h=h;image.pixels.assign(pixels,0);
        if(alpha)alpha->assign(pixels,0);
        for(size_t p=0;p<pixels;++p){
            uint32_t out=0;
            if(format<8){
                const unsigned v=textures[at+p];
                switch(format){
                case 1:out=yiq(v,255);break;
                case 2:out=pack(255,255,255,int(v));if(alpha)(*alpha)[p]=uint8_t(v);break;
                case 3:out=pack(int(v),int(v),int(v),255);break;
                case 4:out=pack(int(v&15)*17,int(v&15)*17,int(v&15)*17,int(v>>4)*17);break;
                default:return false;
                }
            }else{
                const unsigned v=unsigned(textures[at+p*2])|unsigned(textures[at+p*2+1])<<8;
                switch(format){
                case 9:out=yiq(v&255,int(v>>8));break;
                case 10:out=pack(int(v>>11)*255/31,int((v>>5)&63)*255/63,int(v&31)*255/31,255);break;
                case 11:out=pack(int((v>>10)&31)*255/31,int((v>>5)&31)*255/31,int(v&31)*255/31,(v&0x8000)?255:0);break;
                case 12:out=pack(int((v>>8)&15)*17,int((v>>4)&15)*17,int(v&15)*17,int(v>>12)*17);break;
                case 13:out=pack(int(v&255),int(v&255),int(v&255),int(v>>8));break;
                default:return false;
                }
            }
            image.pixels[p]=out;
        }
        return true;
    }
};

constexpr int kEmblemTile = 256;
constexpr int kEmblemGrid = 7;
constexpr int kEmblemSide = kEmblemGrid * kEmblemTile;
constexpr int kAchievementCount = 40;

void load_from_disk(const std::string &path){
    auto &l=loaded();
    l.attempted=true;
    // AchievementEmblems (1792 x 1792 = 12.8 MB) gets its own texture after boot (achievement_emblem_texture), never the atlas.
    // The minimal HUD's painted icons: 80 x 104 RGBA cells side by side, embedded so the HUD needs no external art pack.
    constexpr unsigned hud_cell = 80u * 104u * 4u;
    if (gdl_hud_items_size >= hud_cell && gdl_hud_items_size % hud_cell == 0) {
        auto &items = l.images[size_t(Art::HudItems)];
        items.w = int(gdl_hud_items_size / hud_cell) * 80;
        items.h = 104;
        items.pixels.resize(size_t(items.w) * size_t(items.h));
        std::memcpy(items.pixels.data(), gdl_hud_items, gdl_hud_items_size);
    }
    if(const char *off=std::getenv("GDL_MENU_ART");off&&std::string(off)=="0"){l.status="Game art: off (GDL_MENU_ART=0); drawn theme";return;}
    if(path.empty())return;
    std::error_code ec;
    if(!std::filesystem::is_regular_file(std::filesystem::u8path(path),ec)){l.status="Game art: the disk image was not found; drawn theme";return;}
    try{
        auto disk=FsysDisk::open_shared(path);
        Bank stat,shop;
        stat.objects=disk->read_file("/static/objects.rom");stat.textures=disk->read_file("/static/textures.rom");
        shop.objects=disk->read_file("/shop/objects.rom");shop.textures=disk->read_file("/shop/textures.rom");
        const std::vector<uint8_t> fnt=disk->read_file("/fonts/font32.fnt");
        struct Want{Art art;const Bank *bank;const char *name;};
        const Want wants[]={{Art::Logo,&stat,"LOGO_B"},{Art::Scroll,&stat,"TEXTSCROLL"},{Art::ScrollRed,&stat,"RED_TEXTSCROLL"},
            {Art::Crest,&shop,"S2_MID"},{Art::Arch,&shop,"SHP_BORDER_TOP"}};
        int found=0;
        for(const auto &want:wants)if(want.bank->decode(want.name,l.images[size_t(want.art)]))++found;
        Rgba font;
        if(stat.decode("FONT32",font,&l.title_alpha)&&fnt.size()>=12+16){
            l.title_width=font.w;l.title_height=font.h;
            l.title_cell=std::clamp(int(le32(fnt,4)),8,64);
            for(size_t o=12;o+16<=fnt.size();o+=16){
                const uint32_t c=le32(fnt,o),w=le32(fnt,o+4),x=le32(fnt,o+8),y=le32(fnt,o+12);
                if(c<33||c>=128||w==0||w>64||uint64_t(x)+w>uint64_t(font.w)||uint64_t(y)+uint32_t(l.title_cell)>uint64_t(font.h))continue;
                l.glyphs[c]={int(x),int(y),int(w),true};
            }
            // '#' in this font is an ornament, not a number sign.
            l.glyphs['#'].present=false;
        }else l.title_alpha.clear();
        l.art=found>0||!l.title_alpha.empty();
        l.status=l.art?"Game art: logo, parchment scrolls, pewter frames and title lettering read from "+std::filesystem::u8path(path).filename().u8string()+" (in memory only)":
            "Game art: not found in the disk image; drawn theme";
    }catch(const std::exception &e){
        l.status=std::string("Game art: could not read the disk image (")+e.what()+"); drawn theme";
        // The achievement emblems and HUD items are embedded in the executable, not read from the disk image: keep them.
        for(size_t i=0;i<l.images.size();++i)if(i!=size_t(Art::AchievementEmblems)&&i!=size_t(Art::HudItems))l.images[i]=Rgba{};
        l.title_alpha.clear();l.art=false;
    }
}

// ---- The game's title lettering as an ImGui font: FONT32's 32-pixel cells,
// resampled to whatever size the menu asks for.
float title_sample(const TitleGlyph &g,float x,float y){
    const auto &l=loaded();
    x=std::clamp(x,float(g.x),float(g.x+g.w-1));y=std::clamp(y,float(g.y),float(g.y+l.title_cell-1));
    const int x0=int(x),y0=int(y),x1=std::min(x0+1,g.x+g.w-1),y1=std::min(y0+1,g.y+l.title_cell-1);
    const float fx=x-float(x0),fy=y-float(y0);
    auto at=[&](int xx,int yy){return float(l.title_alpha[size_t(yy)*size_t(l.title_width)+size_t(xx)]);};
    return (at(x0,y0)*(1-fx)+at(x1,y0)*fx)*(1-fy)+(at(x0,y1)*(1-fx)+at(x1,y1)*fx)*fy;
}
bool title_contains(ImFontAtlas*,ImFontConfig*,ImWchar c){return c==' '||(c<128&&c!='_'&&loaded().glyphs[c].present);}  // FONT32's '_' is blank: Cinzel draws it
bool title_baked_init(ImFontAtlas*,ImFontConfig *src,ImFontBaked *baked,void*){
    if(!src->MergeMode){baked->Ascent=std::ceil(baked->Size*0.80f);baked->Descent=std::floor(-baked->Size*0.20f);}
    return true;
}
bool title_load_glyph(ImFontAtlas *atlas,ImFontConfig *src,ImFontBaked *baked,void*,ImWchar c,ImFontGlyph *out,float *advance){
    if(!title_contains(atlas,src,c))return false;
    const auto &l=loaded();
    const float k=baked->Size/float(l.title_cell);
    if(c==' '){
        if(advance){*advance=9.0f*k;return true;}
        out->Codepoint=c;out->AdvanceX=9.0f*k;out->Visible=false;return true;
    }
    const auto &g=l.glyphs[c];
    const float step=(float(g.w)+1.0f)*k;
    if(advance){*advance=step;return true;}
    out->Codepoint=c;out->AdvanceX=step;
    const float density=std::max(0.25f,src->RasterizerDensity*baked->RasterizerDensity);
    const float raster=k*density;
    const int w=std::max(1,int(std::ceil(float(g.w)*raster))),h=std::max(1,int(std::ceil(float(l.title_cell)*raster)));
    const ImFontAtlasRectId id=ImFontAtlasPackAddRect(atlas,w,h);
    if(id==ImFontAtlasRectId_Invalid)return false;
    ImTextureRect *r=ImFontAtlasPackGetRect(atlas,id);
    std::vector<unsigned char> pixels(size_t(w)*size_t(h));
    const int taps=raster<1.0f?3:1;
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        float sum=0;
        for(int sy=0;sy<taps;++sy)for(int sx=0;sx<taps;++sx){
            const float u=(float(x)+(float(sx)+0.5f)/float(taps))/raster-0.5f,v=(float(y)+(float(sy)+0.5f)/float(taps))/raster-0.5f;
            sum+=title_sample(g,float(g.x)+u,float(g.y)+v);
        }
        pixels[size_t(y)*size_t(w)+size_t(x)]=static_cast<unsigned char>(std::clamp(sum/float(taps*taps)+0.5f,0.0f,255.0f));
    }
    out->X0=0;out->Y0=0;out->X1=float(r->w)/density;out->Y1=float(r->h)/density;
    out->Visible=true;out->PackId=id;
    ImFontAtlasBakedSetFontGlyphBitmap(atlas,baked,src,out,r,pixels.data(),ImTextureFormat_Alpha8,w);
    return true;
}
const ImFontLoader &title_loader(){
    static ImFontLoader loader=[]{
        ImFontLoader value;value.Name="gdl_font32";
        value.FontSrcContainsGlyph=title_contains;value.FontBakedInit=title_baked_init;value.FontBakedLoadGlyph=title_load_glyph;
        return value;
    }();
    return loader;
}

void register_logo(ImFontAtlas *atlas);
void register_atlas(ImFontAtlas *atlas){
    if(atlas->Locked)return;
    auto &s=atlas_state();
    s=AtlasState{};s.atlas=atlas;s.generation=ui::fonts_generation();
    s.rects.fill(ImFontAtlasRectId_Invalid);
    const auto &l=loaded();
    // Title font: New Rocker (vector, sharp at any size) with Cinzel behind it for characters it lacks.
    if(!game_lettering()&&gdl_font_title_size) {
        ImFontConfig config;config.FontDataOwnedByAtlas=false;config.SizePixels=32;
        std::snprintf(config.Name,sizeof(config.Name),"%s","New Rocker");
        config.ExtraSizeScale=1.24f;   // its letters sit smaller in the em than FONT32's: the same sizes now read alike
        s.title=atlas->AddFontFromMemoryTTF(const_cast<unsigned char*>(gdl_font_title),int(gdl_font_title_size),32,&config);
    }else if(!l.title_alpha.empty()) {

        ImFontConfig config;config.FontLoader=&title_loader();config.SizePixels=32;
        std::snprintf(config.Name,sizeof(config.Name),"%s","Gauntlet Dark Legacy FONT32");
        s.title=atlas->AddFont(&config);
    }
    if(gdl_font_label_size) {
        ImFontConfig config;config.FontDataOwnedByAtlas=false;config.SizePixels=32;
        if(s.title){config.MergeMode=true;config.DstFont=s.title;}
        ImFont *font=atlas->AddFontFromMemoryTTF(const_cast<unsigned char*>(gdl_font_label),int(gdl_font_label_size),32,&config);
        if(!s.title)s.title=font;
    }
    if(!s.title)s.title=ui::font(ui::Font::Semibold);
    if(gdl_font_gothic_size) {
        ImFontConfig config;config.FontDataOwnedByAtlas=false;config.SizePixels=32;
        std::snprintf(config.Name,sizeof(config.Name),"%s","Grenze Gotisch");
        s.gothic=atlas->AddFontFromMemoryTTF(const_cast<unsigned char*>(gdl_font_gothic),int(gdl_font_gothic_size),32,&config);
    }
    if(atlas->TexDesiredFormat!=ImTextureFormat_RGBA32)return;
    for(size_t i=0;i<l.images.size();++i) {
        if(i==size_t(Art::AchievementEmblems))continue;
        const Rgba &image=l.images[i];
        if(image.pixels.empty())continue;
        // One pixel of repeated edge round each picture keeps filtering inside it.
        const int w=image.w+2,h=image.h+2;
        ImFontAtlasRect out;
        const ImFontAtlasRectId id=atlas->AddCustomRect(w,h,&out);
        if(id==ImFontAtlasRectId_Invalid)continue;
        ImTextureData *texture=atlas->TexData;
        if(!texture||texture->Format!=ImTextureFormat_RGBA32)continue;
        for(int y=0;y<h;++y) {
            uint32_t *row=reinterpret_cast<uint32_t*>(texture->GetPixelsAt(out.x,out.y+y));
            const int sy=std::clamp(y-1,0,image.h-1);
            for(int x=0;x<w;++x)row[x]=image.pixels[size_t(sy)*size_t(image.w)+size_t(std::clamp(x-1,0,image.w-1))];
        }
        ImFontAtlasTextureBlockQueueUpload(atlas,texture,out.x,out.y,w,h);
        s.rects[i]=id;
    }
    register_logo(atlas);
}

// The achievement emblem sheet (1792 x 1792, 12.8 MB) has a texture of its own instead of a rectangle in the font atlas.
// Added to an atlas packed at boot without it, the rectangle made ImGui grow and repack the whole atlas (and the overlay
// copy and presenter upload all of it again) at the first achievement pop-up, i.e. mid-combat (audit c_ui-4,
// 2026-12-17). Boot still never copies or uploads it: ensure_loaded() makes it a few seconds after the menu art was
// first registered (title, character select), and image() at its first use if that has not happened yet.
struct EmblemTexture {ImTextureData *texture=nullptr;ImGuiContext *context=nullptr;};
EmblemTexture &emblem_texture(){static EmblemTexture value;return value;}
ImTextureData *menu_texture(EmblemTexture &e,const unsigned char *pixels,unsigned bytes,int w,int h){
    ImGuiContext *context=ImGui::GetCurrentContext();
    if(!context)return nullptr;
    if(e.texture&&e.context==context)return e.texture;
    if(bytes!=size_t(w)*size_t(h)*4u)return nullptr;
    // One ImGui context per game process; a texture registered with an earlier context (tests) is not reused. The
    // context frees it when it shuts down (after its renderer backend, which ImGui::Shutdown asserts), so a context made
    // after another does not leave the earlier 12.8 MB behind.
    auto *texture=IM_NEW(ImTextureData)();
    texture->Create(ImTextureFormat_RGBA32,w,h);
    std::memcpy(texture->GetPixels(),pixels,bytes);
    ImGui::RegisterUserTexture(texture);
    ImGuiContextHook hook;
    hook.Type=ImGuiContextHookType_Shutdown;
    hook.UserData=&e;
    hook.Callback=[](ImGuiContext *ctx,ImGuiContextHook *h){
        auto &current=*static_cast<EmblemTexture*>(h->UserData);
        auto *tex=current.texture;
        if(ctx->UserTextures.find_erase(tex))tex->RefCount--;
        current=EmblemTexture{};
        IM_DELETE(tex);
    };
    ImGui::AddContextHook(context,&hook);
    e.texture=texture;e.context=context;
    return texture;
}
ImTextureData *achievement_emblem_texture(){
    return menu_texture(emblem_texture(),gdl_achievement_emblems,gdl_achievement_emblems_size,kEmblemSide,kEmblemSide);
}
std::chrono::steady_clock::time_point &art_registered_at(){static std::chrono::steady_clock::time_point value{};return value;}

// The logo's own atlas rectangle; redone alone when the HD HUD switch or pack changes.
void register_logo(ImFontAtlas *atlas){
    auto &s=atlas_state();
    const auto &l=loaded();
    if(s.logo_pixels!=ImFontAtlasRectId_Invalid&&!atlas->Locked)atlas->RemoveCustomRect(s.logo_pixels);
    if(s.hud_font_rect!=ImFontAtlasRectId_Invalid&&!atlas->Locked)atlas->RemoveCustomRect(s.hud_font_rect);
    s.logo_pixels=ImFontAtlasRectId_Invalid;s.logo_hd=false;
    s.hud_font_rect=ImFontAtlasRectId_Invalid;s.hud_font_w=0;s.hud_font_h=0;
    s.texture_revision=textures::revision.load();
    if(atlas->Locked)return;
    {
        std::vector<uint8_t> rgba;uint32_t scale=4;
        if(textures::replacement_key("a31e5e1ec700002b",128,64,rgba,true,&scale)&&scale>0) {
            const int rw=int(128u*scale),rh=int(64u*scale);
            ImFontAtlasRect out;
            const ImFontAtlasRectId id=atlas->AddCustomRect(rw,rh,&out);
            ImTextureData *texture=atlas->TexData;
            if(id!=ImFontAtlasRectId_Invalid&&texture&&texture->Format==ImTextureFormat_RGBA32&&rgba.size()>=size_t(rw)*size_t(rh)*4u) {
                for(int y=0;y<rh;++y)
                    std::memcpy(texture->GetPixelsAt(out.x,out.y+y),&rgba[size_t(y)*size_t(rw)*4u],size_t(rw)*4u);
                ImFontAtlasTextureBlockQueueUpload(atlas,texture,out.x,out.y,rw,rh);
                s.hud_font_rect=id;s.hud_font_w=rw;s.hud_font_h=rh;
            }
        }
    }
    if(const Rgba &logo=l.images[size_t(Art::Logo)];!logo.pixels.empty()) {
        // The HD HUD pack (hd_hud/, when enabled) may hold an 8x enhanced logo; otherwise whole-pixel enlargement.
        std::vector<uint8_t> hd;uint32_t scale=0;
        const bool use_hd=textures::replacement(reinterpret_cast<const uint8_t*>(logo.pixels.data()),uint32_t(logo.w),uint32_t(logo.h),hd,true,&scale)&&
                          scale==uint32_t(kLogoPixelScale)&&
                          hd.size()>=size_t(logo.w)*size_t(kLogoPixelScale)*size_t(logo.h)*size_t(kLogoPixelScale)*4u;
        const int k=kLogoPixelScale,w=logo.w*k+2,h=logo.h*k+2;
        ImFontAtlasRect out;
        const ImFontAtlasRectId id=atlas->AddCustomRect(w,h,&out);
        ImTextureData *texture=atlas->TexData;
        if(id!=ImFontAtlasRectId_Invalid&&texture&&texture->Format==ImTextureFormat_RGBA32) {
            for(int y=0;y<h;++y) {
                uint32_t *row=reinterpret_cast<uint32_t*>(texture->GetPixelsAt(out.x,out.y+y));
                const int sy=std::clamp(y-1,0,logo.h*k-1);
                for(int x=0;x<w;++x) {
                    const int sx=std::clamp(x-1,0,logo.w*k-1);
                    if(use_hd)std::memcpy(&row[x],&hd[(size_t(sy)*size_t(logo.w*k)+size_t(sx))*4],4);
                    else row[x]=logo.pixels[size_t(sy/k)*size_t(logo.w)+size_t(sx/k)];
                }
            }
            ImFontAtlasTextureBlockQueueUpload(atlas,texture,out.x,out.y,w,h);
            s.logo_pixels=id;s.logo_hd=use_hd;
        }
    }
}

ImU32 alpha_of(ImU32 color,float alpha){
    return (color&~IM_COL32_A_MASK)|(ImU32(std::clamp(float((color>>IM_COL32_A_SHIFT)&0xff)*alpha,0.0f,255.0f))<<IM_COL32_A_SHIFT);
}
}

// Hero overlay (runtime/ui/hero_overlay.cpp): pictures of one texture bank, decoded like the art above.
bool read_bank_pictures(const std::string &disk_image,const std::string &bank,const std::vector<std::string> &names,
                        std::vector<BankPicture> &out){
    out.assign(names.size(),BankPicture{});
    if(const char *off=std::getenv("GDL_MENU_ART");off&&std::string(off)=="0")return false;
    std::error_code ec;
    if(disk_image.empty()||!std::filesystem::is_regular_file(std::filesystem::u8path(disk_image),ec))return false;
    try{
        auto disk=FsysDisk::open_shared(disk_image);
        Bank b;b.objects=disk->read_file(bank+"/objects.rom");b.textures=disk->read_file(bank+"/textures.rom");
        bool any=false;
        for(size_t i=0;i<names.size();++i){Rgba image;if(b.decode(names[i].c_str(),image)){out[i].w=image.w;out[i].h=image.h;out[i].rgba=std::move(image.pixels);any=true;}}
        return any;
    }catch(const std::exception&){return false;}
}

void ensure_loaded(const std::string &disk_image){
    if(!ImGui::GetCurrentContext())return;
    if(!loaded().attempted)load_from_disk(disk_image);
    ImFontAtlas *atlas=ImGui::GetIO().Fonts;
    auto &s=atlas_state();
    if(s.atlas!=atlas||s.generation!=ui::fonts_generation())register_atlas(atlas);
    else if(s.texture_revision!=textures::revision.load())register_logo(atlas);
    // The emblem sheet, once the front end has been up for a few seconds (see achievement_emblem_texture).
    auto &since=art_registered_at();
    if(emblem_texture().context!=ImGui::GetCurrentContext()) {
        const auto now=std::chrono::steady_clock::now();
        if(since==std::chrono::steady_clock::time_point{})since=now;
        else if(now-since>=std::chrono::seconds(3))achievement_emblem_texture();
    }
}
bool game_art_loaded(){return loaded().art;}
std::string art_status(){return loaded().status;}

Image image(Art art){
    Image result;
    const auto &s=atlas_state();
    if(art==Art::AchievementEmblems) {
        if(!ImGui::GetCurrentContext())return result;
        if(ImTextureData *texture=achievement_emblem_texture()) {
            result.texture=texture->GetTexRef();result.uv0=ImVec2(0,0);result.uv1=ImVec2(1,1);
            result.width=result.height=float(kEmblemSide);result.valid=true;
        }
        return result;
    }
    if(!s.atlas||s.atlas!=ImGui::GetIO().Fonts)return result;
    const ImFontAtlasRectId id=s.rects[size_t(art)];
    ImFontAtlasRect r;
    if(id==ImFontAtlasRectId_Invalid||!s.atlas->GetCustomRect(id,&r))return result;
    const auto &image=loaded().images[size_t(art)];
    const float du=(r.uv1.x-r.uv0.x)/float(r.w),dv=(r.uv1.y-r.uv0.y)/float(r.h);
    result.texture=s.atlas->TexRef;
    result.uv0=ImVec2(r.uv0.x+du,r.uv0.y+dv);result.uv1=ImVec2(r.uv1.x-du,r.uv1.y-dv);
    result.width=float(image.w);result.height=float(image.h);result.valid=true;
    return result;
}
bool draw_logo_pixel_perfect(ImDrawList *list,ImVec2 top_center,float max_w,float max_h,ImU32 tint,ImVec2 *min,ImVec2 *max){
    const auto &s=atlas_state();
    const auto &logo=loaded().images[size_t(Art::Logo)];
    if(!s.atlas||s.atlas!=ImGui::GetIO().Fonts||logo.pixels.empty()||s.logo_pixels==ImFontAtlasRectId_Invalid)return false;
    ImFontAtlasRect r;
    if(!s.atlas->GetCustomRect(s.logo_pixels,&r))return false;
    // HD: any size up to the image's own resolution, whole screen pixels; original: whole logo pixels only.
    const float fit=std::min(std::min(max_w/float(logo.w),max_h/float(logo.h)),float(kLogoPixelScale));
    const float n=s.logo_hd?fit:std::floor(fit);
    if(n<1)return false;
    const float lw=std::round(float(logo.w)*n),lh=std::round(float(logo.h)*n);
    const ImVec2 a(std::round(top_center.x-lw*0.5f),std::round(top_center.y)),b(a.x+lw,a.y+lh);
    const float du=(r.uv1.x-r.uv0.x)/float(r.w),dv=(r.uv1.y-r.uv0.y)/float(r.h);
    list->AddImage(s.atlas->TexRef,a,b,ImVec2(r.uv0.x+du,r.uv0.y+dv),ImVec2(r.uv1.x-du,r.uv1.y-dv),tint);
    if(min)*min=a;
    if(max)*max=b;
    return true;
}
ImFont *gothic_font(){
    const auto &s=atlas_state();
    if(s.gothic&&s.atlas==ImGui::GetIO().Fonts&&s.generation==ui::fonts_generation())return s.gothic;
    return title_font();
}
Image hud_font_atlas(){
    Image result;
    const auto &s=atlas_state();
    if(!s.atlas||s.atlas!=ImGui::GetIO().Fonts||s.generation!=ui::fonts_generation()||s.hud_font_rect==ImFontAtlasRectId_Invalid)return result;
    ImFontAtlasRect r;
    if(!s.atlas->GetCustomRect(s.hud_font_rect,&r))return result;
    result.texture=s.atlas->TexRef;
    result.uv0=r.uv0;result.uv1=r.uv1;
    result.width=float(s.hud_font_w);result.height=float(s.hud_font_h);result.valid=true;
    return result;
}
ImFont *title_font(){
    const auto &s=atlas_state();
    if(s.title&&s.atlas==ImGui::GetIO().Fonts&&s.generation==ui::fonts_generation())return s.title;
    return ui::font(ui::Font::Semibold);
}
const ui::Palette &palette(){return kPalette;}
void apply(){
    ui::set_palette(&kPalette);ui::set_rounding(0.16f);ui::set_bevel(true);
}

void companion_panel(ImDrawList* list,ImVec2 a,ImVec2 b,float u) {
    const auto wine=IM_COL32(47,10,22,210),ink=IM_COL32(8,7,15,206);
    list->AddRectFilledMultiColor(a,b,wine,wine,ink,ink);
    list->AddRect(a,b,IM_COL32(173,124,65,205),3*u,std::max(1.f,u));
    list->AddRect(a+ImVec2(4*u,4*u),b-ImVec2(4*u,4*u),IM_COL32(182,127,73,85),2*u);
}
void companion_art(ImDrawList* list,ImVec2 a,ImVec2 b,bool book) {
    static EmblemTexture icon,chapel;
    auto* tex=book?menu_texture(icon,gdl_companion_book,gdl_companion_book_size,256,256):
                   menu_texture(chapel,gdl_companion_chapel,gdl_companion_chapel_size,1280,720);
    if(!tex || b.x<=a.x || b.y<=a.y)return;
    const float aspect=book?1.f:16.f/9.f;
    const float ratio=(b.x-a.x)/(b.y-a.y)/aspect;
    const float x=.5f*std::min(1.f,ratio),y=.5f*std::min(1.f,1.f/ratio);
    list->AddImage(tex->GetTexRef(),a,b,{.5f-x,.5f-y},{.5f+x,.5f+y});
}

void draw_achievement_emblem(ImDrawList *list, int id, int tier, bool unlocked, ImVec2 a, ImVec2 b, ImU32 tint) {
    const int fallback = kAchievementCount + (unlocked ? 0 : 4) + std::clamp(tier, 0, 3);
    const Image sheet = image(Art::AchievementEmblems);
    if (sheet.valid) {
        const int slot = id >= 1 && id <= kAchievementCount ? id - 1 : fallback;
        const int x = slot % kEmblemGrid, y = slot / kEmblemGrid;
        constexpr float step = 1.0f / kEmblemGrid;
        draw_image(list, sheet, a, b, tint, ImVec2(x * step, y * step), ImVec2((x + 1) * step, (y + 1) * step));
        return;
    }

    // An unavailable colour texture can still show the painted tier badge using ImGui's white pixel.
    if (gdl_achievement_emblems_size != kEmblemSide * kEmblemSide * 4) return;
    const int left = (fallback % kEmblemGrid) * kEmblemTile, top = (fallback / kEmblemGrid) * kEmblemTile;
    constexpr int samples = 32, stride = kEmblemTile / samples;
    const ImVec4 colour = ImGui::ColorConvertU32ToFloat4(tint);
    const float dx = (b.x - a.x) / samples, dy = (b.y - a.y) / samples;
    for (int y = 0; y < samples; ++y) {
        for (int x = 0; x < samples; ++x) {
            const int index = (top + y * stride + stride / 2) * kEmblemSide + left + x * stride + stride / 2;
            const auto *pixel = gdl_achievement_emblems + 4 * index;
            if (!pixel[3]) continue;
            const ImU32 rgba = IM_COL32(int(pixel[0] * colour.x), int(pixel[1] * colour.y),
                                        int(pixel[2] * colour.z), int(pixel[3] * colour.w));
            list->AddRectFilled(ImVec2(a.x + x * dx, a.y + y * dy), ImVec2(a.x + (x + 1) * dx, a.y + (y + 1) * dy), rgba);
        }
    }
}

void draw_image(ImDrawList *list,const Image &image,ImVec2 a,ImVec2 b,ImU32 tint,ImVec2 s0,ImVec2 s1){
    if(!image.valid)return;
    const ImVec2 uv0(image.uv0.x+(image.uv1.x-image.uv0.x)*s0.x,image.uv0.y+(image.uv1.y-image.uv0.y)*s0.y);
    const ImVec2 uv1(image.uv0.x+(image.uv1.x-image.uv0.x)*s1.x,image.uv0.y+(image.uv1.y-image.uv0.y)*s1.y);
    list->AddImage(image.texture,a,b,uv0,uv1,tint);
}
void three_slice(ImDrawList *list,const Image &image,ImVec2 a,ImVec2 b,float cap,ImU32 tint){
    if(!image.valid)return;
    const float h=b.y-a.y,k=h/image.height,edge=std::min(cap*k,(b.x-a.x)*0.5f),f=cap/image.width;
    draw_image(list,image,a,ImVec2(a.x+edge,b.y),tint,ImVec2(0,0),ImVec2(f,1));
    draw_image(list,image,ImVec2(a.x+edge,a.y),ImVec2(b.x-edge,b.y),tint,ImVec2(f,0),ImVec2(1-f,1));
    draw_image(list,image,ImVec2(b.x-edge,a.y),b,tint,ImVec2(1-f,0),ImVec2(1,1));
}

void stone_panel(ImDrawList *list,ImVec2 a,ImVec2 b,float rounding,bool raised,float opacity){
    const float s=ui::scale();
    const float o=std::clamp(opacity,0.0f,1.0f);
    // Obsidian: a smoky gradient, faintly warmer at the top as if lit by torches above.
    const ImU32 top=raised?IM_COL32(34,26,27,int(250*o)):IM_COL32(14,10,12,int(235*o)),bottom=raised?IM_COL32(15,11,13,int(250*o)):IM_COL32(20,15,17,int(235*o));
    list->AddRectFilled(a,b,bottom,rounding);
    const int first=list->VtxBuffer.Size;
    list->AddRectFilled(a,b,IM_COL32_WHITE,rounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(list,first,list->VtxBuffer.Size,a,ImVec2(a.x,b.y),top,bottom);
    // Bronze rim, dark inner line and a warm lit top edge.
    list->AddRect(a,b,kPewterDark,rounding,std::max(1.0f,std::round(1.5f*s)));
    list->AddRect(a+ImVec2(2*s,2*s),b-ImVec2(2*s,2*s),IM_COL32(0,0,0,int(110*o)),std::max(0.0f,rounding-2*s),std::max(1.0f,s));
    if(raised){
        const float t=std::max(1.0f,s),mid=(a.x+b.x)*0.5f;
        const ImU32 lit=IM_COL32(255,214,150,int(46*o)),clear=IM_COL32(255,214,150,0);
        list->AddRectFilledMultiColor(ImVec2(a.x+rounding,a.y+t),ImVec2(mid,a.y+2*t),clear,lit,lit,clear);
        list->AddRectFilledMultiColor(ImVec2(mid,a.y+t),ImVec2(b.x-rounding,a.y+2*t),lit,clear,clear,lit);
    }
}
void gem(ImDrawList *list,ImVec2 c,float r,ImU32 color){
    const ImVec2 p[4]={c+ImVec2(0,-r),c+ImVec2(r*0.8f,0),c+ImVec2(0,r),c+ImVec2(-r*0.8f,0)};
    list->AddConvexPolyFilled(p,4,color);
    list->AddTriangleFilled(p[0],p[1],c,IM_COL32(255,255,255,70));
    list->AddPolyline(p,4,IM_COL32(20,10,4,200),std::max(1.0f,r*0.18f),ImDrawFlags_Closed);
}
void rule(ImDrawList *list,float x0,float x1,float y,ImU32 color){
    const float s=ui::scale(),mid=(x0+x1)*0.5f,t=std::max(1.0f,std::round(s));
    const ImU32 clear=alpha_of(color,0.0f);
    list->AddRectFilledMultiColor(ImVec2(x0,y),ImVec2(mid-7*s,y+t),clear,color,color,clear);
    list->AddRectFilledMultiColor(ImVec2(mid+7*s,y),ImVec2(x1,y+t),color,clear,clear,color);
    gem(list,ImVec2(mid,y+t*0.5f),4.5f*s,color);
}
void filigree(ImDrawList *list,ImVec2 corner,ImVec2 dir,float size,ImU32 color){
    // A gold corner bracket: two arms ending in small barbs, a gem at the corner and a curl inside it.
    const float s=ui::scale(),t=std::max(1.0f,std::round(1.4f*s));
    const ImVec2 h(dir.x*size,0),v(0,dir.y*size);
    list->AddLine(corner,corner+h,color,t);
    list->AddLine(corner,corner+v,color,t);
    const float barb=size*0.16f;
    list->AddTriangleFilled(corner+h,corner+h*0.84f+ImVec2(0,-barb*0.6f),corner+h*0.84f+ImVec2(0,barb*0.6f),color);
    list->AddTriangleFilled(corner+v,corner+v*0.84f+ImVec2(-barb*0.6f,0),corner+v*0.84f+ImVec2(barb*0.6f,0),color);
    const ImVec2 in=corner+ImVec2(dir.x*size*0.22f,dir.y*size*0.22f);
    list->AddLine(corner+ImVec2(dir.x*size*0.10f,dir.y*size*0.10f),in,alpha_of(color,0.8f),t);
    list->AddCircle(in+ImVec2(dir.x*size*0.07f,dir.y*size*0.07f),size*0.075f,alpha_of(color,0.85f),10,t);
    gem(list,corner,std::max(2.5f,size*0.13f),color);
}
void frame(ImDrawList *list,ImVec2 a,ImVec2 b){
    const float s=ui::scale(),t=std::max(1.0f,std::round(2*s));
    // Shadow, a hairline of gold, a dark bronze inner rule and filigree corners.
    list->AddRect(a-ImVec2(t,t),b+ImVec2(t,t),IM_COL32(0,0,0,170),6*s,t*2);
    list->AddRect(a,b,IM_COL32(12,8,8,235),6*s,t);
    list->AddRect(a+ImVec2(t,t),b-ImVec2(t,t),alpha_of(kBronze,0.85f),5*s,std::max(1.0f,std::round(1.2f*s)));
    list->AddRect(a+ImVec2(3*t,3*t),b-ImVec2(3*t,3*t),alpha_of(kPewterDark,0.9f),4*s,std::max(1.0f,s));
    const float size=std::round(26*s),in=2*t;
    filigree(list,a+ImVec2(in,in),ImVec2(1,1),size,kGold);
    filigree(list,ImVec2(b.x-in,a.y+in),ImVec2(-1,1),size,kGold);
    filigree(list,b-ImVec2(in,in),ImVec2(-1,-1),size,kGold);
    filigree(list,ImVec2(a.x+in,b.y-in),ImVec2(1,-1),size,kGold);
}
void atmosphere(ImDrawList *list,ImVec2 display,double t,float strength){
    const float k=std::clamp(strength,0.0f,1.0f);
    if(k<=0||display.x<=0||display.y<=0)return;
    const float u=display.y/1080.0f;
    // Torch glow rising from the floor and dark edges.
    const ImU32 warm=IM_COL32(120,52,18,int(70*k)),clear=IM_COL32(0,0,0,0),dark=IM_COL32(0,0,0,int(150*k));
    list->AddRectFilledMultiColor(ImVec2(0,display.y*0.66f),display,clear,clear,warm,warm);
    list->AddRectFilledMultiColor(ImVec2(0,0),ImVec2(display.x*0.12f,display.y),dark,clear,clear,dark);
    list->AddRectFilledMultiColor(ImVec2(display.x*0.88f,0),display,clear,dark,dark,clear);
    list->AddRectFilledMultiColor(ImVec2(0,0),ImVec2(display.x,display.y*0.14f),dark,dark,clear,clear);
    // Embers: deterministic per index, drifting up and sideways, brightest low and dying as they rise.
    constexpr int kEmbers=70;
    for(int i=0;i<kEmbers;++i){
        uint32_t h=uint32_t(i+1)*2654435761u^0x9e3779b9u;
        auto next=[&]{h^=h<<13;h^=h>>17;h^=h<<5;return float(h&0xffffff)/float(0xffffff);};
        const float x0=next(),speed=0.035f+0.06f*next(),phase=next(),wob=next(),size=0.8f+2.2f*next()*next(),hue=next();
        const double cycle=1.25;
        const float life=float(std::fmod(t*speed+phase*cycle,cycle)/cycle);   // 0 at the floor .. 1 gone
        const float y=display.y*(1.08f-life*1.25f);
        const float x=display.x*x0+std::sin(float(t)*(0.4f+wob)+phase*6.28f)*28.0f*u+life*40.0f*u*(wob-0.5f);
        const float fade=std::sin(std::min(1.0f,life*1.1f)*3.14159f)*(0.55f+0.45f*std::sin(float(t)*(3.0f+wob*4.0f)+phase*20.0f));
        if(fade<=0.02f)continue;
        const float r=size*u;
        const int g=int(110+90*hue),a=int(230*fade*k);
        list->AddCircleFilled(ImVec2(x,y),r*3.2f,IM_COL32(255,g/2+40,20,a/7),12);
        list->AddCircleFilled(ImVec2(x,y),r,IM_COL32(255,std::min(255,g+40),90,a),8);
    }
}
void scroll(ImDrawList *list,ImVec2 a,ImVec2 b,Art art,float alpha){
    const Image picture=image(art);
    if(picture.valid){three_slice(list,picture,a,b,14.0f,alpha_of(IM_COL32_WHITE,alpha));return;}
    // Drawn parchment: a warm gradient with rolled, shaded ends.
    const float h=b.y-a.y,roll=h*0.34f;
    const ImU32 light=alpha_of(art==Art::ScrollRed?IM_COL32(214,104,72,255):IM_COL32(236,196,112,255),alpha);
    const ImU32 dark=alpha_of(art==Art::ScrollRed?IM_COL32(150,52,36,255):IM_COL32(178,124,48,255),alpha);
    const ImVec2 i0(a.x+roll*0.5f,a.y+h*0.1f),i1(b.x-roll*0.5f,b.y-h*0.1f);
    list->AddRectFilledMultiColor(i0,i1,light,light,dark,dark);
    for(float x:{a.x+roll*0.5f,b.x-roll*0.5f}){
        list->AddRectFilledMultiColor(ImVec2(x-roll*0.5f,a.y),ImVec2(x+roll*0.5f,b.y),dark,light,light,dark);
        list->AddRect(ImVec2(x-roll*0.5f,a.y),ImVec2(x+roll*0.5f,b.y),alpha_of(IM_COL32(70,40,12,200),alpha),roll*0.4f);
    }
}

void page_icon(ImDrawList *list,int page,ImVec2 c,float size,ImU32 color){
    const float h=size*0.5f,t=std::max(1.0f,size*0.09f);
    switch(page){
    case 5:{ // Presets: a crown
        const ImVec2 p[7]={c+ImVec2(-h,h*0.6f),c+ImVec2(-h,-h*0.5f),c+ImVec2(-h*0.45f,0),c+ImVec2(0,-h*0.75f),c+ImVec2(h*0.45f,0),c+ImVec2(h,-h*0.5f),c+ImVec2(h,h*0.6f)};
        list->AddPolyline(p,7,color,t,ImDrawFlags_Closed);
        for(int i:{1,3,5})list->AddCircleFilled(p[i],t*1.1f,color);
        break;}
    case 0: // Display: a framed screen on a stand
        list->AddRect(c+ImVec2(-h,-h*0.7f),c+ImVec2(h,h*0.35f),color,t,t);
        list->AddLine(c+ImVec2(0,h*0.35f),c+ImVec2(0,h*0.7f),color,t);
        list->AddLine(c+ImVec2(-h*0.45f,h*0.75f),c+ImVec2(h*0.45f,h*0.75f),color,t);
        break;
    case 4:{ // Graphics: a cut gem
        const ImVec2 p[5]={c+ImVec2(-h,-h*0.25f),c+ImVec2(-h*0.5f,-h*0.75f),c+ImVec2(h*0.5f,-h*0.75f),c+ImVec2(h,-h*0.25f),c+ImVec2(0,h*0.85f)};
        list->AddPolyline(p,5,color,t,ImDrawFlags_Closed);
        list->AddLine(p[0],p[3],color,t);list->AddLine(c+ImVec2(-h*0.3f,-h*0.25f),p[4],color,t*0.8f);list->AddLine(c+ImVec2(h*0.3f,-h*0.25f),p[4],color,t*0.8f);
        break;}
    case 6: // Upscaling & frame rate: rising chevrons
        for(int i=0;i<2;++i){const float y=-h*0.35f+i*h*0.6f;
            list->AddLine(c+ImVec2(-h*0.8f,y+h*0.45f),c+ImVec2(0,y-h*0.2f),color,t);list->AddLine(c+ImVec2(0,y-h*0.2f),c+ImVec2(h*0.8f,y+h*0.45f),color,t);}
        break;
    case 7: // CRT & HDR: a tube with scan lines
        list->AddRect(c+ImVec2(-h,-h*0.75f),c+ImVec2(h,h*0.75f),color,h*0.35f,t);
        for(int i=-1;i<=1;++i)list->AddLine(c+ImVec2(-h*0.6f,i*h*0.3f),c+ImVec2(h*0.6f,i*h*0.3f),color,t*0.7f);
        break;
    case 1: // Controls: a joystick with a ball top
        list->AddRect(c+ImVec2(-h,h*0.25f),c+ImVec2(h,h*0.8f),color,t,t);
        list->AddLine(c+ImVec2(0,h*0.25f),c+ImVec2(0,-h*0.35f),color,t*1.2f);
        list->AddCircleFilled(c+ImVec2(0,-h*0.55f),h*0.3f,color);
        list->AddCircleFilled(c+ImVec2(h*0.6f,h*0.52f),t,color);
        break;
    case 2: // Audio: a horn with waves
        list->AddQuadFilled(c+ImVec2(-h,-h*0.25f),c+ImVec2(-h*0.45f,-h*0.25f),c+ImVec2(-h*0.45f,h*0.25f),c+ImVec2(-h,h*0.25f),color);
        list->AddTriangleFilled(c+ImVec2(-h*0.5f,-h*0.25f),c+ImVec2(0,-h*0.75f),c+ImVec2(0,h*0.75f),color);
        list->AddTriangleFilled(c+ImVec2(-h*0.5f,-h*0.25f),c+ImVec2(0,h*0.75f),c+ImVec2(-h*0.5f,h*0.25f),color);
        list->PathArcTo(c+ImVec2(h*0.1f,0),h*0.45f,-0.9f,0.9f,10);list->PathStroke(color,t);
        list->PathArcTo(c+ImVec2(h*0.1f,0),h*0.85f,-0.9f,0.9f,12);list->PathStroke(color,t);
        break;
    case 8: // Saves: a scroll
        list->AddRect(c+ImVec2(-h*0.7f,-h*0.7f),c+ImVec2(h*0.7f,h*0.7f),color,t,t);
        list->AddCircle(c+ImVec2(-h*0.7f,-h*0.7f),h*0.2f,color,8,t);list->AddCircle(c+ImVec2(h*0.7f,h*0.7f),h*0.2f,color,8,t);
        for(int i=0;i<3;++i)list->AddLine(c+ImVec2(-h*0.4f,-h*0.3f+i*h*0.3f),c+ImVec2(h*0.4f,-h*0.3f+i*h*0.3f),color,t*0.7f);
        break;
    default: // About: a rune stone with an "i"
        list->AddCircle(c,h*0.9f,color,20,t);
        list->AddCircleFilled(c+ImVec2(0,-h*0.42f),t*1.1f,color);
        list->AddLine(c+ImVec2(0,-h*0.12f),c+ImVec2(0,h*0.5f),color,t*1.3f);
        break;
    }
}

float keycap(ImDrawList *list,ImVec2 at,float height,const char *key){
    ImFont *font=ui::font(ui::Font::Semibold);
    const float size=height*0.5f;
    const ImVec2 text=font->CalcTextSizeA(size,FLT_MAX,0,key);
    const float width=std::max(height,text.x+height*0.6f);
    if(list){
        const ImVec2 b=at+ImVec2(width,height);
        list->AddRectFilled(at,b,IM_COL32(48,36,30,255),height*0.18f);
        list->AddRectFilled(at,ImVec2(b.x,b.y-height*0.12f),IM_COL32(78,60,48,255),height*0.18f);
        list->AddRect(at,ImVec2(b.x,b.y-height*0.12f),IM_COL32(150,112,62,140),height*0.18f,std::max(1.0f,height*0.04f));
        list->AddRect(at,b,IM_COL32(0,0,0,170),height*0.18f,std::max(1.0f,height*0.04f));
        list->AddText(font,size,ImVec2(std::round(at.x+(width-text.x)*0.5f),std::round(at.y+(height*0.88f-text.y)*0.5f)),kPalette.text,key);
    }
    return width;
}

float pad_glyph(ImDrawList *list,ImVec2 at,float height,Prompt prompt,Pad pad){
    ImFont *font=ui::font(ui::Font::Semibold);
    const float r=height*0.5f;
    const ImVec2 c=at+ImVec2(r,r);
    if(prompt==Prompt::PagePrev||prompt==Prompt::PageNext||prompt==Prompt::Menu||prompt==Prompt::Start||prompt==Prompt::Select||
       prompt==Prompt::Before||prompt==Prompt::After||prompt==Prompt::LeftStick||prompt==Prompt::RightStick){
        const char *label=prompt==Prompt::Menu?"L3+R3":
            prompt==Prompt::LeftStick?"L3":prompt==Prompt::RightStick?"R3":
            prompt==Prompt::Before?(pad==Pad::PlayStation?"L2":pad==Pad::Nintendo?"ZL":"LT"):
            prompt==Prompt::After?(pad==Pad::PlayStation?"R2":pad==Pad::Nintendo?"ZR":"RT"):
            prompt==Prompt::Start?(pad==Pad::PlayStation?"OPTIONS":pad==Pad::Nintendo?"+":"START"):
            prompt==Prompt::Select?(pad==Pad::PlayStation?"SHARE":pad==Pad::Nintendo?"-":"VIEW"):
            pad==Pad::PlayStation?(prompt==Prompt::PagePrev?"L1":"R1"):pad==Pad::Nintendo?(prompt==Prompt::PagePrev?"L":"R"):(prompt==Prompt::PagePrev?"LB":"RB");
        const float size=height*0.46f;
        const ImVec2 text=font->CalcTextSizeA(size,FLT_MAX,0,label);
        const float width=std::max(height*1.5f,text.x+height*0.7f);
        if(list){
            const ImVec2 b=at+ImVec2(width,height);
            list->AddRectFilled(at,b,IM_COL32(40,30,26,255),height*0.45f);
            list->AddRect(at,b,kPewter,height*0.45f,std::max(1.0f,height*0.06f));
            list->AddText(font,size,ImVec2(std::round(at.x+(width-text.x)*0.5f),std::round(at.y+(height-text.y)*0.5f)),kPalette.text,label);
        }
        return width;
    }
    if(!list)return height;
    // Face buttons: Confirm = south, Back = east, Alternate = west, Extra = north.
    const int face=prompt==Prompt::Confirm?0:prompt==Prompt::Back?1:prompt==Prompt::Alternate?2:3;
    ImU32 fill=IM_COL32(40,30,26,255),ink=kPalette.text;
    const char *letter=nullptr;
    if(pad==Pad::PlayStation){
        static constexpr ImU32 inks[4]={IM_COL32(124,170,240,255),IM_COL32(236,92,96,255),IM_COL32(226,140,200,255),IM_COL32(90,200,170,255)};
        ink=inks[face];
    }else if(pad==Pad::Nintendo){
        static constexpr const char *letters[4]={"B","A","Y","X"};letter=letters[face];
    }else{
        static constexpr const char *letters[4]={"A","B","X","Y"};
        // As on the controller: a dark button with the letter in its colour (green A, red B, blue X, yellow Y).
        static constexpr ImU32 inks[4]={IM_COL32(110,214,96,255),IM_COL32(236,84,72,255),IM_COL32(92,150,246,255),IM_COL32(250,206,64,255)};
        letter=letters[face];fill=IM_COL32(30,26,26,255);ink=inks[face];
    }
    list->AddCircleFilled(c,r,IM_COL32(0,0,0,170),24);
    list->AddCircleFilled(c,r*0.9f,fill,24);
    list->AddCircle(c,r*0.9f,kPewter,24,std::max(1.0f,height*0.05f));
    if(letter){
        const float size=height*0.6f;const ImVec2 text=font->CalcTextSizeA(size,FLT_MAX,0,letter);
        const ImVec2 at(std::round(c.x-text.x*0.5f),std::round(c.y-text.y*0.5f));
        list->AddText(font,size,at,ink,letter);
        list->AddText(font,size,at+ImVec2(std::max(0.6f,height*0.03f),0),ink,letter);   // a heavier letter, legible when small
    }else{
        const float s=r*0.42f,t=std::max(1.0f,height*0.08f);
        switch(face){
        case 0:list->AddLine(c+ImVec2(-s,-s),c+ImVec2(s,s),ink,t);list->AddLine(c+ImVec2(-s,s),c+ImVec2(s,-s),ink,t);break;
        case 1:list->AddCircle(c,s,ink,16,t);break;
        case 2:list->AddRect(c-ImVec2(s,s),c+ImVec2(s,s),ink,0,t);break;
        default:list->AddTriangle(c+ImVec2(0,-s),c+ImVec2(s,s*0.75f),c+ImVec2(-s,s*0.75f),ink,t);break;
        }
    }
    return height;
}

}
