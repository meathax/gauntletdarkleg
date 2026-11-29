#include "chd_image.h"
#include <libchdr/chd.h>
#include <cstdio>
#include <fstream>
#include <stdexcept>
namespace gdl::import {
namespace {
std::string hex(const uint8_t *p,size_t n){static constexpr char d[]="0123456789abcdef";std::string s;for(size_t i=0;i<n;++i){s.push_back(d[p[i]>>4]);s.push_back(d[p[i]&15]);}return s;}
std::string fourcc(uint32_t v){if(!v)return {};std::string s;for(int sh=24;sh>=0;sh-=8){const char c=char((v>>sh)&0xFF);if(c!=' '&&c)s.push_back(c);}return s;}
}
bool is_chd_file(const std::filesystem::path &path){
    std::ifstream in(path,std::ios::binary);char tag[8]={};
    return in.read(tag,8)&&std::string(tag,8)=="MComprHD";
}
ChdImage::ChdImage(const std::filesystem::path &path){
#ifdef _WIN32
    FILE *f=_wfopen(path.wstring().c_str(),L"rb");
#else
    FILE *f=std::fopen(path.string().c_str(),"rb");
#endif
    if(!f)throw std::runtime_error("cannot open the file");
    file_=f;
    chd_file *chd=nullptr;
    const chd_error err=chd_open_file(f,CHD_OPEN_READ,nullptr,&chd);
    if(err!=CHDERR_NONE){
        std::fclose(f);file_=nullptr;
        if(err==CHDERR_REQUIRES_PARENT)throw std::runtime_error("this CHD is a difference file that needs a parent CHD; use the complete gauntdl.chd");
        throw std::runtime_error(std::string("not a readable CHD (")+chd_error_string(err)+")");
    }
    chd_=chd;
    const chd_header *h=chd_get_header(chd);
    info_.version=h->version;info_.logical_bytes=h->logicalbytes;info_.hunk_bytes=h->hunkbytes;info_.total_hunks=h->totalhunks;
    info_.sha1=hex(h->sha1,20);info_.raw_sha1=hex(h->rawsha1,20);
    bool parent=false;for(unsigned i=0;i<20;++i)parent|=h->parentsha1[i]!=0;
    if(parent)info_.parent_sha1=hex(h->parentsha1,20);
    for(unsigned i=0;i<4;++i){const auto c=fourcc(h->compression[i]);if(!c.empty()){if(!info_.codecs.empty())info_.codecs+=' ';info_.codecs+=c;}}
}
ChdImage::~ChdImage(){
    if(chd_)chd_close(static_cast<chd_file*>(chd_));
    if(file_)std::fclose(static_cast<FILE*>(file_));
}
void ChdImage::read_hunk(uint32_t index,void *out){
    const chd_error err=chd_read(static_cast<chd_file*>(chd_),index,out);
    if(err!=CHDERR_NONE)throw std::runtime_error("hunk "+std::to_string(index)+" of "+std::to_string(info_.total_hunks)+" is damaged ("+chd_error_string(err)+")");
}
}
