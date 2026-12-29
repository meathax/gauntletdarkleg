// HD movies pack reader and manifest (movie_pack.h).
#include "movie_pack.h"
#include <webp/decode.h>
#ifdef GDL_HAVE_DAV1D
#include <dav1d/dav1d.h>
#endif
#include <algorithm>
#include <cmath>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include "../user_data_path.h"
#include "pack_paths.h"
namespace gdl::movies {
namespace fs=std::filesystem;

fs::path enhanced_folder(){
    if(auto dir=gdl::env_path("GDL_MOVIE_DIR");!dir.empty())return dir;
    return gdl::packs::asset_folder(gdl::packs::program_folder(),"hd_movies");
}

bool load_enhanced(const fs::path &folder,EnhancedSet &out,std::string *why){
    auto fail=[&](const std::string &w){if(why)*why=w;return false;};
    const fs::path manifest=folder/kManifestName;
    std::error_code ec;
    if(!fs::is_regular_file(manifest,ec))return fail("no Enhanced movies in "+folder.u8string());
    std::ifstream in(manifest);std::string line;EnhancedSet set;set.folder=folder;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.empty()||line[0]=='#')continue;
        const auto eq=line.find('=');if(eq==std::string::npos)continue;
        const std::string key=line.substr(0,eq),value=line.substr(eq+1);
        if(key.rfind("movie.",0)==0){
            const auto comma=value.find(',');if(comma==std::string::npos)return fail("the Enhanced movies manifest is damaged");
            const std::string name=key.substr(6);
            // The name becomes a file name inside the folder: no separators, no "..".
            if(name.empty()||name.find_first_of("/\\:")!=std::string::npos||name.find("..")!=std::string::npos)return fail("the Enhanced movies manifest names an invalid movie");
            const unsigned long frames=std::strtoul(value.c_str(),nullptr,10);
            const unsigned long long bytes=std::strtoull(value.c_str()+comma+1,nullptr,10);
            const fs::path pack=folder/(name+".gdlmv");
            if(!fs::is_regular_file(pack,ec)||fs::file_size(pack,ec)!=bytes)return fail("an Enhanced movie pack is missing or changed: "+pack.u8string());
            set.frames[name]=unsigned(frames);
        }else set.values[key]=value;
    }
    if(set.values["format"]!="1")return fail("the Enhanced movies manifest has an unknown format");
    if(set.frames.empty())return fail("the Enhanced movies manifest lists no movies");
    out=std::move(set);return true;
}

PackReader::PackReader()=default;
PackReader::~PackReader(){
#ifdef GDL_HAVE_DAV1D
    if(pending_){Dav1dData *d=static_cast<Dav1dData*>(pending_);if(d->sz)dav1d_data_unref(d);delete d;}
    if(dav1d_){Dav1dContext *c=static_cast<Dav1dContext*>(dav1d_);dav1d_close(&c);}
#endif
}
bool PackReader::open(const fs::path &path,std::string *why){
    open_=false;file_.close();file_.clear();next_=-1;frame_flags_.clear();
    auto fail=[&](const std::string &w){if(why)*why=w;return false;};
    file_.open(path,std::ios::binary);
    if(!file_)return fail("cannot open "+path.u8string());
    file_.read(reinterpret_cast<char*>(&header_),sizeof header_);
    const bool v1=std::memcmp(header_.magic,"GDLMOVP1",8)==0&&header_.version==1,v2=std::memcmp(header_.magic,"GDLMOVP2",8)==0&&header_.version==2;
    if(!file_||!(v1||v2)||!header_.frames||header_.frames>100000||!header_.width||!header_.height||header_.width>8192||header_.height>8192)
        return fail("not an Enhanced movie pack: "+path.u8string());
    offsets_.resize(size_t(header_.frames)+1);
    file_.read(reinterpret_cast<char*>(offsets_.data()),std::streamsize(offsets_.size()*8));
    if(!file_)return fail("damaged Enhanced movie pack: "+path.u8string());
    for(size_t i=0;i+1<offsets_.size();++i)if(offsets_[i+1]<offsets_[i])return fail("damaged Enhanced movie pack: "+path.u8string());
    if(v2){
#ifndef GDL_HAVE_DAV1D
        return fail("AV1 movie pack, but this build has no AV1 decoder: "+path.u8string());
#else
        if(std::memcmp(&header_.reserved[0],"AV01",4)!=0)return fail("unknown codec in movie pack: "+path.u8string());
        frame_flags_.resize(header_.frames);
        file_.read(reinterpret_cast<char*>(frame_flags_.data()),std::streamsize(frame_flags_.size()*4));
        if(!file_||!(frame_flags_[0]&1))return fail("damaged Enhanced movie pack: "+path.u8string());
#endif
    }
    open_=true;return true;
}
bool PackReader::read(unsigned index,std::vector<uint8_t> &webp){
    if(!open_||index>=header_.frames)return false;
    const uint64_t a=offsets_[index],b=offsets_[index+1];
    if(b-a>(64u<<20))return false;
    webp.resize(size_t(b-a));
    file_.clear();file_.seekg(std::streamoff(a));
    file_.read(reinterpret_cast<char*>(webp.data()),std::streamsize(webp.size()));
    return bool(file_);
}
bool PackReader::decode_rgba(unsigned index,uint8_t *rgba,size_t stride){
    if(av1())return decode_av1(index,rgba,stride);
    if(!read(index,scratch_))return false;
    int w=0,h=0;
    if(!WebPGetInfo(scratch_.data(),scratch_.size(),&w,&h)||unsigned(w)!=header_.width||unsigned(h)!=header_.height)return false;
    return WebPDecodeRGBAInto(scratch_.data(),scratch_.size(),rgba,stride*size_t(h),int(stride))!=nullptr;
}
bool PackReader::decode_rgb(unsigned index,std::vector<uint8_t> &rgb){
    if(av1()){
        std::vector<uint8_t> rgba(size_t(header_.width)*size_t(header_.height)*4);
        if(!decode_av1(index,rgba.data(),size_t(header_.width)*4))return false;
        const size_t pixels=size_t(header_.width)*size_t(header_.height);
        rgb.resize(pixels*3);
        for(size_t i=0;i<pixels;++i){rgb[i*3]=rgba[i*4];rgb[i*3+1]=rgba[i*4+1];rgb[i*3+2]=rgba[i*4+2];}
        return true;
    }
    if(!read(index,scratch_))return false;
    int w=0,h=0;
    if(!WebPGetInfo(scratch_.data(),scratch_.size(),&w,&h))return false;
    rgb.resize(size_t(w)*h*3);
    return WebPDecodeRGBInto(scratch_.data(),scratch_.size(),rgb.data(),rgb.size(),w*3)!=nullptr;
}
}

namespace gdl::movies {
#ifdef GDL_HAVE_DAV1D
namespace {
// Full-range BT.709 Y'CbCr 4:2:0 (8 or 10 bit) to RGBA, chroma bilinear (centre sited).
template<class T> void yuv_to_rgba(const Dav1dPicture &p,uint8_t *rgba,size_t stride){
    const int w=p.p.w,h=p.p.h,cw=(w+1)/2,ch=(h+1)/2;
    const float maxv=float((1<<p.p.bpc)-1),half=float(1<<(p.p.bpc-1)),k=255.0f/maxv;
    const T *Y=static_cast<const T*>(p.data[0]),*U=static_cast<const T*>(p.data[1]),*V=static_cast<const T*>(p.data[2]);
    const ptrdiff_t ys=p.stride[0]/ptrdiff_t(sizeof(T)),cs=p.stride[1]/ptrdiff_t(sizeof(T));
    // horizontal taps per column (computed once), and the interpolated chroma rows cached by chroma row index
    std::vector<int> xa(w),xb(w);std::vector<float> xw(w);
    for(int x=0;x<w;++x){const float fx=(float(x)-0.5f)*0.5f;const int x0=int(std::floor(fx));xw[x]=fx-float(x0);xa[x]=std::clamp(x0,0,cw-1);xb[x]=std::clamp(x0+1,0,cw-1);}
    std::vector<float> rows[2][2];int row_of[2]={-1,-1};
    for(auto &r:rows)for(auto &v:r)v.resize(size_t(w));
    auto chroma=[&](int cy)->int{   // slot holding chroma row cy
        for(int k=0;k<2;++k)if(row_of[k]==cy)return k;
        const int k=(row_of[0]==-1||(row_of[1]!=-1&&row_of[0]<row_of[1]))?0:1;
        const T *u=U+ptrdiff_t(cy)*cs,*v=V+ptrdiff_t(cy)*cs;float *uo=rows[k][0].data(),*vo=rows[k][1].data();
        for(int x=0;x<w;++x){const float a=xw[x];uo[x]=float(u[xa[x]])*(1-a)+float(u[xb[x]])*a-half;vo[x]=float(v[xa[x]])*(1-a)+float(v[xb[x]])*a-half;}
        row_of[k]=cy;return k;
    };
    for(int y=0;y<h;++y){
        const float fy=(float(y)-0.5f)*0.5f;const int y0=int(std::floor(fy));const float b=fy-float(y0);
        const int c0=chroma(std::clamp(y0,0,ch-1)),c1=chroma(std::clamp(y0+1,0,ch-1));
        const float *u0=rows[c0][0].data(),*v0=rows[c0][1].data(),*u1=rows[c1][0].data(),*v1=rows[c1][1].data();
        const T *yr=Y+ptrdiff_t(y)*ys;uint8_t *o=rgba+size_t(y)*stride;
        for(int x=0;x<w;++x){
            const float yy=float(yr[x]),cb=u0[x]*(1-b)+u1[x]*b,cr=v0[x]*(1-b)+v1[x]*b;
            const float r=yy+1.5748f*cr,g=yy-0.187324f*cb-0.468124f*cr,bl=yy+1.8556f*cb;
            o[4*x]=uint8_t(std::clamp(r*k+0.5f,0.0f,255.0f));o[4*x+1]=uint8_t(std::clamp(g*k+0.5f,0.0f,255.0f));
            o[4*x+2]=uint8_t(std::clamp(bl*k+0.5f,0.0f,255.0f));o[4*x+3]=255;
        }
    }
}
}
bool PackReader::decode_av1(unsigned index,uint8_t *rgba,size_t stride){
    if(!open_||index>=header_.frames)return false;
    if(!dav1d_){
        // Frame threading (max_frame_delay > 1): several frames decode in parallel, so a jump ahead (a game that skips
        // frames to catch up after a load) is caught up quickly; pictures still come out in order, one per frame.
        Dav1dSettings st;dav1d_default_settings(&st);
        st.n_threads=int(std::clamp(std::thread::hardware_concurrency()/2u,2u,12u));st.max_frame_delay=4;
        if(single_){st.n_threads=1;st.max_frame_delay=1;}
        Dav1dContext *c=nullptr;if(dav1d_open(&c,&st)<0)return false;dav1d_=c;
        pending_=new Dav1dData{};
    }
    Dav1dContext *c=static_cast<Dav1dContext*>(dav1d_);Dav1dData &pending=*static_cast<Dav1dData*>(pending_);
    auto fail=[&]{if(pending.sz)dav1d_data_unref(&pending);dav1d_flush(c);next_=-1;return false;};
    // Backwards (a loop) or past a later key frame: restart at the key frame at or before `index`; otherwise decode on.
    unsigned kf=index;while(kf>0&&!(frame_flags_[kf]&1))--kf;
    if(next_<0||unsigned(next_)>index||kf>unsigned(next_)){
        if(pending.sz)dav1d_data_unref(&pending);
        dav1d_flush(c);next_=int(kf);sent_=kf;
    }
    for(int idle=0;;){
        bool progress=false;
        if(!pending.sz&&sent_<header_.frames){
            if(!read(sent_,scratch_))return fail();
            uint8_t *buf=dav1d_data_create(&pending,scratch_.size());if(!buf)return fail();
            std::memcpy(buf,scratch_.data(),scratch_.size());++sent_;
            progress=true;
        }
        if(pending.sz){
            const size_t before=pending.sz;
            const int r=dav1d_send_data(c,&pending);
            if(r<0&&r!=DAV1D_ERR(EAGAIN))return fail();
            if(pending.sz<before)progress=true;
        }
        Dav1dPicture pic{};
        const int g=dav1d_get_picture(c,&pic);
        if(g==0){
            idle=0;
            const bool want=unsigned(next_)==index;
            if(want){
                if(pic.p.w!=int(header_.width)||pic.p.h!=int(header_.height)||pic.p.layout!=DAV1D_PIXEL_LAYOUT_I420){dav1d_picture_unref(&pic);return fail();}
                if(pic.p.bpc>8)yuv_to_rgba<uint16_t>(pic,rgba,stride);else yuv_to_rgba<uint8_t>(pic,rgba,stride);
            }
            dav1d_picture_unref(&pic);++next_;
            if(want)return true;
            continue;
        }
        if(g!=DAV1D_ERR(EAGAIN))return fail();
        // nothing out yet: bound stalled iterations even when dav1d_send_data also returns EAGAIN on damaged input
        if(progress)idle=0;
        else if(++idle>64)return fail();
    }
}
#else
bool PackReader::decode_av1(unsigned,uint8_t*,size_t){return false;}
#endif
}
