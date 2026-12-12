#include "presentation_effects.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace gdl {
PresentationRect presentation_rect(int ow,int oh,int sw,int sh,const PcSettings &s) {
    if(ow<=0||oh<=0||sw<=0||sh<=0)return {};
    float w=float(ow),h=float(oh);
    if(s.integer_scaling) {
        const int multiple=std::min(ow/sw,oh/sh);
        const float scale=multiple>=1?float(multiple):std::min(float(ow)/sw,float(oh)/sh);
        w=sw*scale;h=sh*scale;
    }else if(s.aspect_mode=="original"){
        const float scale=std::min(float(ow)/4.0f,float(oh)/3.0f);
        w=4*scale;h=3*scale;
    }
    // Integral origins avoid a half-pixel offset on odd-sized outputs.
    return {std::floor((ow-w)*.5f),std::floor((oh-h)*.5f),w,h};
}
namespace {
using Color=std::array<float,3>;
float luma(const Color &c){return .299f*c[0]+.587f*c[1]+.114f*c[2];}
uint8_t byte(float v){return uint8_t(std::clamp(v,0.f,255.f)+.5f);}
Color pixel(const std::vector<uint8_t>&data,int w,int h,int x,int y){
    const size_t p=(size_t(std::clamp(y,0,h-1))*w+std::clamp(x,0,w-1))*4;
    return {float(data[p]),float(data[p+1]),float(data[p+2])};
}
Color sample(const std::vector<uint8_t>&data,int w,int h,float x,float y){
    x=std::clamp(x,0.f,float(w-1));y=std::clamp(y,0.f,float(h-1));
    const int ix=int(x),iy=int(y);const float fx=x-ix,fy=y-iy;
    const auto a=pixel(data,w,h,ix,iy),b=pixel(data,w,h,ix+1,iy);
    const auto c=pixel(data,w,h,ix,iy+1),d=pixel(data,w,h,ix+1,iy+1);
    Color out{};
    for(unsigned k=0;k<3;++k)out[k]=(a[k]+(b[k]-a[k])*fx)*(1-fy)+(c[k]+(d[k]-c[k])*fx)*fy;
    return out;
}
void fxaa(const std::vector<uint8_t>&in,std::vector<uint8_t>&out,int w,int h,bool high,std::vector<float>& rows){
    out=in;
    const float threshold=high?1.f/16.f:1.f/8.f;
    const float minimum=high?4.f:8.f,span=high?12.f:8.f;
    // Keep the 3x3 neighborhood hot. Duplicate the edge texels to match pixel().
    const int stride=w+2;
    rows.resize(3*stride);
    auto fill=[&](int y){
        float* row=rows.data()+(y%3)*stride+1;
        const auto* p=in.data()+size_t(y)*w*4;
        for(int x=0;x<w;++x,p+=4)row[x]=luma({float(p[0]),float(p[1]),float(p[2])});
        row[-1]=row[0];row[w]=row[w-1];
        return row;
    };
    float* middle=fill(0);
    float* north=middle;
    for(int y=0;y<h;++y){
        float* south=y+1<h?fill(y+1):middle;
        for(int x=0;x<w;++x){
            const float lm=middle[x],ln=north[x],ls=south[x];
            const float le=middle[x+1],lw=middle[x-1];
            const float lo=std::min({lm,ln,ls,le,lw}),hi=std::max({lm,ln,ls,le,lw});
            if(hi-lo<std::max(minimum,hi*threshold))continue;
            const float nw=north[x-1],ne=north[x+1];
            const float sw=south[x-1],se=south[x+1];
            float dx=-((nw+ne)-(sw+se)),dy=(nw+sw)-(ne+se);
            const float reduction=std::max((nw+ne+sw+se)*(.25f*.125f),255.f/128.f);
            const float reciprocal=1.f/(std::min(std::abs(dx),std::abs(dy))+reduction);
            dx=std::clamp(dx*reciprocal,-span,span);dy=std::clamp(dy*reciprocal,-span,span);
            const auto a=sample(in,w,h,x-dx/6.f,y-dy/6.f),b=sample(in,w,h,x+dx/6.f,y+dy/6.f);
            const auto c=sample(in,w,h,x-dx*.5f,y-dy*.5f),d=sample(in,w,h,x+dx*.5f,y+dy*.5f);
            Color narrow{},wide{};
            for(unsigned k=0;k<3;++k){narrow[k]=.5f*(a[k]+b[k]);wide[k]=.5f*narrow[k]+.25f*(c[k]+d[k]);}
            const float luminance=luma(wide);
            const auto &chosen=luminance<lo||luminance>hi?narrow:wide;
            const size_t p=(size_t(y)*w+x)*4;
            for(unsigned k=0;k<3;++k)out[p+k]=byte(chosen[k]);
        }
        north=middle;middle=south;
    }
}
}
const void *PresentationEffects::process(const void *rgba,int w,int h,int pitch,const PcSettings &s){
    if(!rgba||w<=0||h<=0||w>16384||h>16384||pitch<w*4)throw std::invalid_argument("invalid postprocess image");
    pitch_=pitch;
    if(s.anti_aliasing=="off"&&s.sharpness==0&&s.gamma==1&&s.scanline_strength==0)return rgba;
    const size_t bytes=size_t(w)*h*4;
    image_.resize(bytes);pitch_=w*4;
    for(int y=0;y<h;++y)std::memcpy(image_.data()+size_t(y)*pitch_,static_cast<const uint8_t*>(rgba)+size_t(y)*pitch,pitch_);
    if(s.anti_aliasing!="off"){
        fxaa(image_,scratch_,w,h,s.anti_aliasing=="fxaa_high",luma_rows_);image_.swap(scratch_);
    }
    if(s.sharpness>0){
        scratch_=image_;
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            const auto c=pixel(image_,w,h,x,y),n=pixel(image_,w,h,x,y-1),s0=pixel(image_,w,h,x,y+1);
            const auto e=pixel(image_,w,h,x+1,y),west=pixel(image_,w,h,x-1,y);
            const size_t p=(size_t(y)*w+x)*4;
            for(unsigned k=0;k<3;++k){
                const float sharpen=c[k]+s.sharpness*(c[k]-.25f*(n[k]+s0[k]+e[k]+west[k]));
                scratch_[p+k]=byte(std::clamp(sharpen,std::min({c[k],n[k],s0[k],e[k],west[k]}),std::max({c[k],n[k],s0[k],e[k],west[k]})));
            }
        }
        image_.swap(scratch_);
    }
    if(s.gamma!=lut_gamma_||s.scanline_strength!=lut_scanline_){
        for(unsigned i=0;i<256;++i){
            gamma_lut_[i]=byte(255.f*std::pow(float(i)/255.f,1.f/s.gamma));
            scanline_lut_[i]=byte(gamma_lut_[i]*(1.f-s.scanline_strength));
        }
        lut_gamma_=s.gamma;
        lut_scanline_=s.scanline_strength;
    }
    if(s.gamma!=1||s.scanline_strength>0)for(int y=0;y<h;++y){
        if(!(y&1)&&s.gamma==1)continue;
        const auto& lut=(y&1)?scanline_lut_:gamma_lut_;
        for(int x=0;x<w;++x){const size_t p=(size_t(y)*w+x)*4;for(unsigned k=0;k<3;++k)image_[p+k]=lut[image_[p+k]];}
    }
    return image_.data();
}
}
