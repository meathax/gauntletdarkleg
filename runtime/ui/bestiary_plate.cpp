#include "bestiary/enemy_model.h"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"

extern "C" { extern const unsigned char gdl_font_title[]; extern const unsigned gdl_font_title_size; }

namespace gdl::bestiary {
// Bake the same lettering as the selector on the decoder thread, before the
// model becomes immutable. This also works with the original HUD textures.
static scene::Image nameplate(std::string_view text) {
    stbtt_fontinfo font{};
    if(!gdl_font_title_size || !stbtt_InitFont(&font,gdl_font_title,0))return {};
    constexpr int w=384,h=80;
    int advance=0;
    for(char c:text) {
        int dx;
        stbtt_GetCodepointHMetrics(&font,c,&dx,nullptr);
        advance+=dx;
    }
    const float sy=stbtt_ScaleForPixelHeight(&font,76);
    const float sx=std::min(sy,float(w-12)/std::max(1,advance));
    int ascent,descent;
    stbtt_GetFontVMetrics(&font,&ascent,&descent,nullptr);
    const int baseline=int((h+(ascent+descent)*sy)/2);
    float pen=(w-advance*sx)/2;
    std::vector<uint8_t> mask(w*h);
    for(char c:text) {
        int dx,x0,y0,x1,y1;
        stbtt_GetCodepointHMetrics(&font,c,&dx,nullptr);
        stbtt_GetCodepointBitmapBox(&font,c,sx,sy,&x0,&y0,&x1,&y1);
        const int x=int(pen)+x0,y=baseline+y0;
        if(x>=0 && y>=0 && int(pen)+x1<=w && baseline+y1<=h && x1>x0 && y1>y0)
            stbtt_MakeCodepointBitmap(&font,mask.data()+y*w+x,x1-x0,y1-y0,w,sx,sy,c);
        pen+=dx*sx;
    }
    scene::Image image;
    image.width=w;image.height=h;
    image.rgba.resize(w*h*4);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
        const int i=y*w+x;
        auto* p=image.rgba.data()+4*i;
        if(mask[i]) {
            p[0]=255;p[1]=255-y/4;p[2]=235-y;p[3]=mask[i];
        } else if(x>2 && y>2)p[3]=mask[i-3*w-3];
    }
    return image;
}

std::shared_ptr<const Model> load_playable(scene::FileSource& disk,int id,std::string& error) {
    auto model=load(disk,id,error);
    if(model)model->nameplate=nameplate(roster[id].name);
    return model;
}
}
