#ifndef GDL_PREVIEW_IMAGE_H
#define GDL_PREVIEW_IMAGE_H
// Option preview thumbnails (runtime/ui/option_previews.h): the small image helpers both the capture child (scene source)
// and the menu need. Header only, no dependencies: 8-bit RGB PPM read, area downscale with a centre crop, and a
// stored-deflate PNG (RGBA, no compression: 320x180 is 230 KB, which keeps the code tiny and the reader exact).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace gdl::previews {

// UTF-8 text of a path in both C++17 (std::string) and C++20 (std::u8string) builds.
inline std::string utf8(const std::filesystem::path &p) {
    const auto s=p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()),s.size());
}

struct Image {
    int w=0,h=0;
    std::vector<uint32_t> rgba; // 0xAABBGGRR (ImGui order), row major
};

inline bool read_ppm(const std::filesystem::path &path,Image &out) {
    std::ifstream f(path,std::ios::binary);
    if(!f)return false;
    std::string magic;int w=0,h=0,max=0;
    f>>magic>>w>>h>>max;
    if(magic!="P6"||w<=0||h<=0||w>16384||h>16384||max!=255)return false;
    f.get();
    // A damaged header must not make a huge allocation: the file has to hold all the pixels it promises.
    {
        std::error_code size_ec;
        const auto total=std::filesystem::file_size(path,size_ec);
        const auto at=f.tellg();
        if(size_ec||at<0||uintmax_t(total)<uintmax_t(at)+uintmax_t(w)*uintmax_t(h)*3u)return false;
    }
    std::vector<unsigned char> raw(size_t(w)*size_t(h)*3);
    f.read(reinterpret_cast<char*>(raw.data()),std::streamsize(raw.size()));
    if(f.gcount()!=std::streamsize(raw.size()))return false;
    out.w=w;out.h=h;out.rgba.resize(size_t(w)*size_t(h));
    for(size_t i=0;i<out.rgba.size();++i)
        out.rgba[i]=0xFF000000u|uint32_t(raw[i*3])|(uint32_t(raw[i*3+1])<<8)|(uint32_t(raw[i*3+2])<<16);
    return true;
}

// Area filter onto w x h after cropping the source to that shape around its centre.
inline Image downscale(const Image &src,int w,int h) {
    Image out;out.w=w;out.h=h;out.rgba.assign(size_t(w)*size_t(h),0xFF000000u);
    if(src.w<=0||src.h<=0||w<=0||h<=0)return out;
    double cw=src.w,ch=src.h;
    if(cw*h>ch*w)cw=ch*w/h;else ch=cw*h/w;
    const double x0=(src.w-cw)*0.5,y0=(src.h-ch)*0.5,sx=cw/w,sy=ch/h;
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        const int ax=int(x0+x*sx),bx=std::max(ax+1,int(x0+(x+1)*sx)),ay=int(y0+y*sy),by=std::max(ay+1,int(y0+(y+1)*sy));
        double acc[3]={0,0,0};int n=0;
        for(int yy=ay;yy<by&&yy<src.h;++yy)for(int xx=ax;xx<bx&&xx<src.w;++xx){
            const uint32_t p=src.rgba[size_t(yy)*size_t(src.w)+size_t(xx)];
            acc[0]+=p&255;acc[1]+=(p>>8)&255;acc[2]+=(p>>16)&255;++n;
        }
        if(!n)continue;
        out.rgba[size_t(y)*size_t(w)+size_t(x)]=0xFF000000u|uint32_t(acc[0]/n+0.5)|(uint32_t(acc[1]/n+0.5)<<8)|(uint32_t(acc[2]/n+0.5)<<16);
    }
    return out;
}

// The part of `src` that starts at (fx, fy) (fractions of its width / height) and is fw of its width wide, with the
// source's own shape (height fh = fw). Clamped to the picture.
inline Image crop(const Image &src,double fx,double fy,double fw) {
    if(fw>=0.999&&fx<=0&&fy<=0)return src;
    if(src.w<=0||src.h<=0||src.rgba.size()<size_t(src.w)*size_t(src.h))return src;   // nothing to cut (clamp(1, 0) is undefined)
    const int w=std::clamp(int(src.w*fw+0.5),1,src.w),h=std::clamp(int(src.h*fw+0.5),1,src.h);
    const int x0=std::clamp(int(src.w*fx+0.5),0,src.w-w),y0=std::clamp(int(src.h*fy+0.5),0,src.h-h);
    Image out;out.w=w;out.h=h;out.rgba.resize(size_t(w)*size_t(h));
    for(int y=0;y<h;++y)std::memcpy(&out.rgba[size_t(y)*size_t(w)],&src.rgba[size_t(y0+y)*size_t(src.w)+size_t(x0)],size_t(w)*4);
    return out;
}

// Mean absolute difference per channel (0..255) of two images of the same size; 255 when the sizes differ.
inline double mean_difference(const Image &a,const Image &b) {
    if(a.w!=b.w||a.h!=b.h||a.rgba.empty())return 255.0;
    double sum=0;
    for(size_t i=0;i<a.rgba.size();++i)for(int c=0;c<24;c+=8)sum+=std::abs(int((a.rgba[i]>>c)&255)-int((b.rgba[i]>>c)&255));
    return sum/(double(a.rgba.size())*3.0);
}
// Share of pixels whose largest channel difference exceeds `threshold`.
inline double changed_share(const Image &a,const Image &b,int threshold=12) {
    if(a.w!=b.w||a.h!=b.h||a.rgba.empty())return 1.0;
    size_t n=0;
    for(size_t i=0;i<a.rgba.size();++i){
        int m=0;for(int c=0;c<24;c+=8)m=std::max(m,std::abs(int((a.rgba[i]>>c)&255)-int((b.rgba[i]>>c)&255)));
        if(m>threshold)++n;
    }
    return double(n)/double(a.rgba.size());
}

namespace detail {
inline uint32_t crc32(const unsigned char *p,size_t n,uint32_t c=0xFFFFFFFFu) {
    // Built once, thread-safely (a plain static flag raced when two threads wrote a PNG at the same time).
    static const std::vector<uint32_t> table=[]{std::vector<uint32_t> t(256);for(uint32_t i=0;i<256;++i){uint32_t v=i;for(int k=0;k<8;++k)v=(v&1)?0xEDB88320u^(v>>1):v>>1;t[i]=v;}return t;}();
    for(size_t i=0;i<n;++i)c=table[(c^p[i])&255]^(c>>8);
    return c;
}
inline void be32(std::vector<unsigned char> &v,uint32_t x){v.push_back(x>>24);v.push_back((x>>16)&255);v.push_back((x>>8)&255);v.push_back(x&255);}
inline void chunk(std::vector<unsigned char> &file,const char *type,const std::vector<unsigned char> &data) {
    be32(file,uint32_t(data.size()));
    const size_t start=file.size();
    file.insert(file.end(),type,type+4);
    file.insert(file.end(),data.begin(),data.end());
    be32(file,crc32(file.data()+start,file.size()-start)^0xFFFFFFFFu);
}
inline uint32_t rd32(const unsigned char *p){return (uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|uint32_t(p[3]);}
}

// RGBA PNG with stored (uncompressed) deflate blocks; written to a temporary file and renamed into place.
inline bool write_png(const std::filesystem::path &path,const Image &im) {
    if(im.w<=0||im.h<=0||im.rgba.size()!=size_t(im.w)*size_t(im.h))return false;
    std::vector<unsigned char> raw;raw.reserve(size_t(im.h)*(size_t(im.w)*4+1));
    for(int y=0;y<im.h;++y){
        raw.push_back(0);
        for(int x=0;x<im.w;++x){const uint32_t p=im.rgba[size_t(y)*size_t(im.w)+size_t(x)];raw.push_back(p&255);raw.push_back((p>>8)&255);raw.push_back((p>>16)&255);raw.push_back(p>>24);}
    }
    std::vector<unsigned char> z={0x78,0x01};
    for(size_t pos=0;pos<raw.size()||pos==0;){
        const size_t n=std::min<size_t>(65535,raw.size()-pos);const bool last=pos+n>=raw.size();
        z.push_back(last?1:0);z.push_back(n&255);z.push_back(n>>8);z.push_back(~n&255);z.push_back((~n>>8)&255);
        z.insert(z.end(),raw.begin()+std::ptrdiff_t(pos),raw.begin()+std::ptrdiff_t(pos+n));
        pos+=n;if(last)break;
    }
    uint32_t a=1,b=0;for(unsigned char c:raw){a=(a+c)%65521;b=(b+a)%65521;}
    detail::be32(z,(b<<16)|a);
    std::vector<unsigned char> file={0x89,'P','N','G','\r','\n',0x1A,'\n'};
    std::vector<unsigned char> ihdr;detail::be32(ihdr,uint32_t(im.w));detail::be32(ihdr,uint32_t(im.h));
    ihdr.insert(ihdr.end(),{8,6,0,0,0});
    detail::chunk(file,"IHDR",ihdr);detail::chunk(file,"IDAT",z);detail::chunk(file,"IEND",{});
    std::error_code ec;
    if(!path.parent_path().empty())std::filesystem::create_directories(path.parent_path(),ec);
    auto tmp=path;tmp+=".tmp";
    {
        std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
        if(!out)return false;
        out.write(reinterpret_cast<const char*>(file.data()),std::streamsize(file.size()));
        if(!out)return false;
    }
    std::filesystem::rename(tmp,path,ec);
    if(ec){std::filesystem::remove(tmp,ec);return false;}
    return true;
}

// Reads PNGs written by write_png (8-bit RGBA, stored deflate, filter 0). Anything else is refused.
inline bool read_png(const std::filesystem::path &path,Image &out) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    if(!f)return false;
    const std::streampos end=f.tellg();
    if(end<33||end>std::streampos(64*1024*1024))return false;
    std::vector<unsigned char> d(static_cast<size_t>(end));
    f.seekg(0,std::ios::beg);
    if(!f.read(reinterpret_cast<char*>(d.data()),static_cast<std::streamsize>(d.size())))return false;
    if(std::memcmp(d.data()+1,"PNG",3)!=0)return false;
    size_t pos=8;int w=0,h=0;std::vector<unsigned char> z;z.reserve(d.size());
    while(pos+12<=d.size()){
        const uint32_t n=detail::rd32(&d[pos]);
        if(pos+12+n>d.size())return false;
        const char *type=reinterpret_cast<const char*>(&d[pos+4]);
        const unsigned char *data=&d[pos+8];
        if(std::memcmp(type,"IHDR",4)==0){
            if(n<13)return false;
            w=int(detail::rd32(data));h=int(detail::rd32(data+4));
            if(data[8]!=8||data[9]!=6||data[12]!=0||w<=0||h<=0||w>4096||h>4096)return false;
        }else if(std::memcmp(type,"IDAT",4)==0)z.insert(z.end(),data,data+n);
        else if(std::memcmp(type,"IEND",4)==0)break;
        pos+=12+n;
    }
    if(!w||z.size()<2)return false;
    const size_t stride=size_t(w)*4+1;
    std::vector<unsigned char> raw;raw.reserve(stride*size_t(h));
    size_t p=2;
    for(;;){
        if(p+5>z.size())return false;
        const bool last=z[p]&1;if((z[p]>>1)&3)return false; // stored blocks only
        const size_t n=size_t(z[p+1])|(size_t(z[p+2])<<8);p+=5;
        if(p+n>z.size())return false;
        raw.insert(raw.end(),z.begin()+std::ptrdiff_t(p),z.begin()+std::ptrdiff_t(p+n));p+=n;
        if(last)break;
    }
    if(raw.size()<stride*size_t(h))return false;
    for(int y=0;y<h;++y)if(raw[size_t(y)*stride]!=0)return false;   // checked first: `out` is never left half filled
    out.w=w;out.h=h;out.rgba.resize(size_t(w)*size_t(h));
    for(int y=0;y<h;++y){
        const unsigned char *r=&raw[size_t(y)*stride+1];
        for(int x=0;x<w;++x)out.rgba[size_t(y)*size_t(w)+size_t(x)]=uint32_t(r[x*4])|(uint32_t(r[x*4+1])<<8)|(uint32_t(r[x*4+2])<<16)|(uint32_t(r[x*4+3])<<24);
    }
    return true;
}

}
#endif
