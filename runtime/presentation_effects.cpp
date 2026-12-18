#include "presentation_effects.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <semaphore>
#include <span>
#include <thread>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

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
Color rgb(std::span<const uint8_t> data,size_t p){
    return {float(data[p]),float(data[p+1]),float(data[p+2])};
}
Color pixel(std::span<const uint8_t> data,int w,int h,int x,int y){
    return rgb(data,(size_t(std::clamp(y,0,h-1))*w+std::clamp(x,0,w-1))*4);
}
Color sample(std::span<const uint8_t> data,int w,int h,float x,float y){
    x=std::clamp(x,0.f,float(w-1));y=std::clamp(y,0.f,float(h-1));
    const int ix=int(x),iy=int(y);const float fx=x-ix,fy=y-iy;
    const size_t p=(size_t(iy)*w+ix)*4;
    const size_t right=ix+1<w?4:0,down=iy+1<h?size_t(w)*4:0;
#if defined(__SSE2__) && (defined(__clang__) || defined(__GNUC__))
    // One bounded RGBA read per corner. Keep the scalar expression order
    // so the compiler applies the same contraction policy on FMA targets.
    const auto read=[&](size_t offset){
        int packed;
        std::memcpy(&packed,data.data()+offset,sizeof packed);
        const auto words=_mm_unpacklo_epi8(_mm_cvtsi32_si128(packed),_mm_setzero_si128());
        return _mm_cvtepi32_ps(_mm_unpacklo_epi16(words,_mm_setzero_si128()));
    };
    const auto row=[&](size_t offset){
        const auto a=read(offset),b=read(offset+right);
        return a+(b-a)*_mm_set1_ps(fx);
    };
    float rgba[4];
    _mm_storeu_ps(rgba,row(p)*_mm_set1_ps(1-fy)+row(p+down)*_mm_set1_ps(fy));
    return {rgba[0],rgba[1],rgba[2]};
#else
    const auto a=rgb(data,p),b=rgb(data,p+right);
    const auto c=rgb(data,p+down),d=rgb(data,p+down+right);
    Color out{};
    for(unsigned k=0;k<3;++k)out[k]=(a[k]+(b[k]-a[k])*fx)*(1-fy)+(c[k]+(d[k]-c[k])*fx)*fy;
    return out;
#endif
}
void fxaa(std::span<const uint8_t> in,std::vector<uint8_t>&out,int w,int h,bool high,std::vector<float>& rows,int first,int end){
    const float threshold=high?1.f/16.f:1.f/8.f;
    const float minimum=high?4.f:8.f,span=high?12.f:8.f;
    // Keep the 3x3 neighborhood hot. Duplicate the edge texels to match pixel().
    const int stride=w+2;
    auto fill=[&](int y){
        float* row=rows.data()+(y%3)*stride+1;
        const auto* p=in.data()+size_t(y)*w*4;
        for(int x=0;x<w;++x,p+=4)row[x]=luma({float(p[0]),float(p[1]),float(p[2])});
        row[-1]=row[0];row[w]=row[w-1];
        return row;
    };
    float* middle=fill(first);
    float* north=first?fill(first-1):middle;
    for(int y=first;y<end;++y){
        const size_t offset=size_t(y)*w*4;
        std::memcpy(out.data()+offset,in.data()+offset,size_t(w)*4);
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
// Workers only read the current source and write disjoint destination rows.
// The presenter owns the last band and joins every pass before swapping images.
struct PresentationEffects::Workers {
    struct Worker {
        std::binary_semaphore start{0},done{0};
        std::thread thread;
        void (*invoke)(void*,int)=nullptr;
        void* job=nullptr;
        ~Worker(){
            if(!thread.joinable())return;
            invoke=nullptr;
            start.release();
            thread.join();
        }
    };
    Worker helpers[3];
    int count=1;
    Workers(){
        const unsigned cores=std::thread::hardware_concurrency();
        const int target=cores>=8?4:cores>=4?2:1;
        for(int i=0;i<target-1;++i){
            auto& worker=helpers[i];
            try {
                worker.thread=std::thread([&worker,i]{
                    for(;;){
                        worker.start.acquire();
                        if(!worker.invoke)return;
                        worker.invoke(worker.job,i);
                        worker.done.release();
                    }
                });
            }catch(const std::system_error&){break;}
            ++count;
        }
    }
    template<class F> void run(F& job){
        for(int i=0;i<count-1;++i){
            auto& worker=helpers[i];
            worker.job=&job;
            worker.invoke=[](void* p,int index){(*static_cast<F*>(p))(index);};
            worker.start.release();
        }
        job(count-1);
        for(int i=0;i<count-1;++i)helpers[i].done.acquire();
    }
};
PresentationEffects::PresentationEffects()=default;
PresentationEffects::~PresentationEffects()=default;

const void *PresentationEffects::process(const void *rgba,int w,int h,int pitch,const PcSettings &s){
    if(!rgba||w<=0||h<=0||w>16384||h>16384||pitch<w*4)throw std::invalid_argument("invalid postprocess image");
    pitch_=pitch;
    if(s.anti_aliasing=="off"&&s.sharpness==0&&s.gamma==1&&s.scanline_strength==0)return rgba;
    const size_t bytes=size_t(w)*h*4;
    pitch_=w*4;
    if(s.gamma!=lut_gamma_||s.scanline_strength!=lut_scanline_){
        for(unsigned i=0;i<256;++i){
            gamma_lut_[i]=byte(255.f*std::pow(float(i)/255.f,1.f/s.gamma));
            scanline_lut_[i]=byte(gamma_lut_[i]*(1.f-s.scanline_strength));
        }
        lut_gamma_=s.gamma;
        lut_scanline_=s.scanline_strength;
    }
    // A colour-only pass can transform directly from the pitched source.
    if(s.anti_aliasing=="off"&&s.sharpness==0){
        image_.resize(bytes);
        const auto* src=static_cast<const uint8_t*>(rgba);
        for(int y=0;y<h;++y){
            const auto* from=src+size_t(y)*pitch;
            auto* to=image_.data()+size_t(y)*pitch_;
            if(!(y&1)&&s.gamma==1){std::memcpy(to,from,pitch_);continue;}
            const auto& lut=(y&1)?scanline_lut_:gamma_lut_;
            for(int x=0;x<w;++x,from+=4,to+=4){
                to[0]=lut[from[0]];to[1]=lut[from[1]];to[2]=lut[from[2]];to[3]=from[3];
            }
        }
        return image_.data();
    }
    // Workers finish before process returns. A tightly packed scanout can
    // therefore be the first filter's read-only input for the entire pass.
    std::span<const uint8_t> source(static_cast<const uint8_t*>(rgba),bytes);
    if(pitch!=pitch_){
        image_.resize(bytes);
        for(int y=0;y<h;++y)std::memcpy(image_.data()+size_t(y)*pitch_,static_cast<const uint8_t*>(rgba)+size_t(y)*pitch,pitch_);
        source=image_;
    }
    scratch_.resize(bytes);
    auto grade=[&](int first,int end){
        if(s.gamma==1&&s.scanline_strength==0)return;
        for(int y=first;y<end;++y){
            if(!(y&1)&&s.gamma==1)continue;
            const auto& lut=(y&1)?scanline_lut_:gamma_lut_;
            auto* row=scratch_.data()+size_t(y)*pitch_;
            for(int x=0;x<w;++x,row+=4)for(unsigned k=0;k<3;++k)row[k]=lut[row[k]];
        }
    };
    const bool parallel=(s.anti_aliasing!="off"||s.sharpness>0)&&h>=32&&size_t(w)*h>=131072;
    if(parallel&&!workers_)workers_=std::make_unique<Workers>();
    const int bands=parallel?workers_->count:1;
    if(s.anti_aliasing!="off"){
        for(int i=0;i<bands;++i)luma_rows_[i].resize(3*(w+2));
        const bool high=s.anti_aliasing=="fxaa_high";
        auto smooth=[&](int i){
            fxaa(source,scratch_,w,h,high,luma_rows_[i],h*i/bands,h*(i+1)/bands);
            if(s.sharpness==0)grade(h*i/bands,h*(i+1)/bands);
        };
        if(bands>1)workers_->run(smooth);else smooth(0);
        image_.swap(scratch_);
        if(s.sharpness>0){source=image_;scratch_.resize(bytes);}
    }
    if(s.sharpness>0){
        auto sharpen_rows=[&](int band){
            for(int y=h*band/bands;y<h*(band+1)/bands;++y){
              for(int x=0;x<w;){
#if defined(__SSE2__) && (defined(__clang__) || defined(__GNUC__))
                // Four interior pixels at once. Keep alpha verbatim and use the
                // scalar border path for the clamped left/right samples.
                if(x>0&&x+4<w){
                    const size_t p=(size_t(y)*w+x)*4;
                    const size_t stride=size_t(w)*4;
                    const auto load=[&](size_t i){return _mm_loadu_si128(reinterpret_cast<const __m128i*>(source.data()+i));};
                    const auto c=load(p),n=load(y?p-stride:p),s0=load(y+1<h?p+stride:p);
                    const auto e=load(p+4),west=load(p-4);
                    const auto lo=_mm_min_epu8(c,_mm_min_epu8(_mm_min_epu8(n,s0),_mm_min_epu8(e,west)));
                    const auto hi=_mm_max_epu8(c,_mm_max_epu8(_mm_max_epu8(n,s0),_mm_max_epu8(e,west)));
                    const auto zero=_mm_setzero_si128();
                    const auto sharp=[&](__m128i center,__m128i delta){
                        const auto f=_mm_cvtepi32_ps(center);
                        const auto sharpen=f+_mm_set1_ps(s.sharpness)*(_mm_cvtepi32_ps(delta)*_mm_set1_ps(.25f));
                        return _mm_cvttps_epi32(_mm_add_ps(sharpen,_mm_set1_ps(.5f)));
                    };
                    const auto pair=[&](bool high){
                        const auto expand=[&](__m128i v){return high?_mm_unpackhi_epi8(v,zero):_mm_unpacklo_epi8(v,zero);};
                        const auto center=expand(c);
                        const auto sum=_mm_add_epi16(_mm_add_epi16(expand(n),expand(s0)),_mm_add_epi16(expand(e),expand(west)));
                        const auto delta=_mm_sub_epi16(_mm_slli_epi16(center,2),sum);
                        const auto sign=_mm_srai_epi16(delta,15);
                        return _mm_packs_epi32(sharp(_mm_unpacklo_epi16(center,zero),_mm_unpacklo_epi16(delta,sign)),
                                               sharp(_mm_unpackhi_epi16(center,zero),_mm_unpackhi_epi16(delta,sign)));
                    };
                    const auto packed=_mm_packus_epi16(pair(false),pair(true));
                    const auto clamped=_mm_max_epu8(lo,_mm_min_epu8(hi,packed));
                    const auto alpha=_mm_set1_epi32(-16777216);
                    const auto result=_mm_or_si128(_mm_andnot_si128(alpha,clamped),_mm_and_si128(c,alpha));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(scratch_.data()+p),result);
                    x+=4;
                    continue;
                }
#endif
                const auto c=pixel(source,w,h,x,y),n=pixel(source,w,h,x,y-1),s0=pixel(source,w,h,x,y+1);
                const auto e=pixel(source,w,h,x+1,y),west=pixel(source,w,h,x-1,y);
                const size_t p=(size_t(y)*w+x)*4;
                scratch_[p+3]=source[p+3];
                for(unsigned k=0;k<3;++k){
                    const float sharpen=c[k]+s.sharpness*(c[k]-.25f*(n[k]+s0[k]+e[k]+west[k]));
                    scratch_[p+k]=byte(std::clamp(sharpen,std::min({c[k],n[k],s0[k],e[k],west[k]}),std::max({c[k],n[k],s0[k],e[k],west[k]})));
                }
                ++x;
              }
            }
            grade(h*band/bands,h*(band+1)/bands);
        };
        if(bands>1)workers_->run(sharpen_rows);else sharpen_rows(0);
        image_.swap(scratch_);
    }
    return image_.data();
}
}
