// SPDX-License-Identifier: BSD-3-Clause
// Register, setup-engine, texture-memory and LFB semantics adapted from MAME
// 0.289 voodoo.cpp, voodoo_2.cpp and voodoo_render.cpp, copyright Aaron Giles.
#include "voodoo_state.h"
#include "../state_archive.h"
#include "../glide_bridge.h"
#include "../voodoo_setup_math.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string_view>
// Raw checkpoint bytes (state_archive.h): a vertex is 14 floats, no padding.
template<> struct gdl::CheckpointRawBytes<gdl::gpu::VoodooState::SetupVertex>:std::true_type {};

namespace gdl::gpu {
namespace {
namespace setup_math=gdl::graphics::setup_math;
enum Reg : uint32_t {
    vertexAx=0x008/4,vertexAy=0x00c/4,vertexBx=0x010/4,vertexBy=0x014/4,vertexCx=0x018/4,vertexCy=0x01c/4,
    startR=0x020/4,startG=0x024/4,startB=0x028/4,startZ=0x02c/4,startA=0x030/4,
    dRdX=0x040/4,dGdX=0x044/4,dBdX=0x048/4,dZdX=0x04c/4,dAdX=0x050/4,
    dRdY=0x060/4,dGdY=0x064/4,dBdY=0x068/4,dZdY=0x06c/4,dAdY=0x070/4,
    fbzColorPath=0x104/4,fogMode=0x108/4,alphaMode=0x10c/4,fbzMode=0x110/4,lfbMode=0x114/4,
    clipLeftRight=0x118/4,clipLowYHighY=0x11c/4,fogColor=0x12c/4,zaColor=0x130/4,chromaKey=0x134/4,
    chromaRange=0x138/4,stipple=0x140/4,color0=0x144/4,color1=0x148/4,fogTable=0x160/4,
    fbiInit3=0x21c/4,sSetupMode=0x260/4,sVx=0x264/4,sVy=0x268/4,sRed=0x270/4,sGreen=0x274/4,sBlue=0x278/4,
    sAlpha=0x27c/4,sVz=0x280/4,sWb=0x284/4,sWtmu0=0x288/4,sS_W0=0x28c/4,sT_W0=0x290/4,sWtmu1=0x294/4,
    sS_Wtmu1=0x298/4,sT_Wtmu1=0x29c/4,
    textureMode=0x300/4,tLOD=0x304/4,tDetail=0x308/4,texBaseAddr=0x30c/4,texBaseAddr_1=0x310/4,
    texBaseAddr_2=0x314/4,texBaseAddr_3_8=0x318/4,trexInit1=0x320/4,nccTable=0x324/4
};
enum class Handler : uint8_t {
    other,passive,fpassive_4,fpassive_12,starts,startt,dsdx,dtdx,dsdy,dtdy,
    fstarts,fstartt,fdsdx,fdtdx,fdsdy,fdtdy,startw,dwdx,dwdy,fstartw,fdwdx,fdwdy,
    triangle,fastfill,begin_tri,draw_tri,texture,palette,fogtable,sargb,nop,swapbuffer,fbiinit,count
};
const char* const handler_names[]={"other","passive","fpassive_4","fpassive_12","starts","startt","dsdx","dtdx","dsdy","dtdy",
    "fstarts","fstartt","fdsdx","fdtdx","fdsdy","fdtdy","startw","dwdx","dwdy","fstartw","fdwdx","fdwdy",
    "triangle","fastfill","begin_tri","draw_tri","texture","palette","fogtable","sargb","nop","swapbuffer","fbiinit"};
const std::array<Handler,256>& handlers() {
    static const auto table=[] {
        std::array<Handler,256> result{};
        for(unsigned i=0;i<256;++i) {
            const std::string_view name=glide::register_info(uint16_t(i*4)).handler;
            result[i]=Handler::other;
            for(unsigned h=1;h<unsigned(Handler::count);++h)if(name==handler_names[h])result[i]=Handler(h);
        }
        return result;
    }();
    return table;
}
uint32_t bits(uint32_t x,unsigned start,unsigned count=1){return (x>>start)&((1u<<count)-1);}
int32_t sext24(uint32_t x){return int32_t(x<<8)>>8;}
int32_t float_to_int32(uint32_t data,int fixedbits) {
    const int exponent=int((data>>23)&0xff)-127-23+fixedbits;
    int32_t result=int32_t((data&0x7fffff)|0x800000);
    if(exponent<0){if(exponent>-32)result>>=-exponent;else result=0;}
    else{if(exponent<32)result=int32_t(uint32_t(result)<<exponent);else result=0x7fffffff;}
    return (data&0x80000000u)?-result:result;
}
int64_t float_to_int64(uint32_t data,int fixedbits) {
    const int exponent=int((data>>23)&0xff)-127-23+fixedbits;
    int64_t result=int64_t((data&0x7fffff)|0x800000);
    if(exponent<0){if(exponent>-64)result>>=-exponent;else result=0;}
    else{if(exponent<64)result=int64_t(uint64_t(result)<<exponent);else result=0x7fffffffffffffffll;}
    return (data&0x80000000u)?-result:result;
}
float as_float(uint32_t raw){float f;std::memcpy(&f,&raw,4);return f;}
uint32_t as_bits(float f){uint32_t raw;std::memcpy(&raw,&f,4);return raw;}
int32_t fast_log2(double value,int fracbits) {
    static const uint8_t table[128]={
          0,  2,  5,  8, 11, 14, 16, 19, 22, 25, 27, 30, 33, 35, 38, 40,
         43, 46, 48, 51, 53, 56, 58, 61, 63, 65, 68, 70, 73, 75, 77, 80,
         82, 84, 87, 89, 91, 93, 96, 98,100,102,104,106,109,111,113,115,
        117,119,121,123,125,127,129,132,134,136,138,140,141,143,145,147,
        149,151,153,155,157,159,161,162,164,166,168,170,172,173,175,177,
        179,181,182,184,186,188,189,191,193,194,196,198,200,201,203,205,
        206,208,209,211,213,214,216,218,219,221,222,224,225,227,229,230,
        232,233,235,236,238,239,241,242,244,245,247,248,250,251,253,254};
    if(value<0)return 0;
    uint64_t raw;std::memcpy(&raw,&value,8);
    const uint32_t ival=uint32_t(raw>>45);
    const int32_t exp=int32_t(ival>>7)-1023-fracbits;
    return int32_t(uint32_t(exp)<<8)|table[ival&127];
}
int32_t compute_lodbase(int64_t dsdx,int64_t dsdy,int64_t dtdx,int64_t dtdy) {
    const double fdsdx=double(dsdx),fdsdy=double(dsdy),fdtdx=double(dtdx),fdtdy=double(dtdy);
    const double texdx=fdsdx*fdsdx+fdtdx*fdtdx,texdy=fdsdy*fdsdy+fdtdy*fdtdy;
    return fast_log2(std::max(texdx,texdy),64)/2;
}
uint8_t expand(unsigned nbits,uint32_t v) {
    switch(nbits) {
    case 1:return (v&1)?0xff:0;
    case 2:v&=3;return uint8_t((v<<6)|(v<<4)|(v<<2)|v);
    case 3:v&=7;return uint8_t((v<<5)|(v<<2)|(v>>1));
    case 4:v&=15;return uint8_t((v<<4)|v);
    case 5:v&=31;return uint8_t((v<<3)|(v>>2));
    case 6:v&=63;return uint8_t((v<<2)|(v>>4));
    default:return uint8_t(v);
    }
}
uint32_t argb(uint32_t a,uint32_t r,uint32_t g,uint32_t b){return (a<<24)|(r<<16)|(g<<8)|b;}
// MAME ARGB -> bytes R,G,B,A in memory (little-endian dword A<<24|B<<16|G<<8|R).
uint32_t to_rgba8(uint32_t c){return (c&0xff00ff00u)|((c>>16)&0xff)|((c&0xff)<<16);}
uint64_t mix(uint64_t h,uint64_t v){h^=v+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2);h*=0xff51afd7ed558ccdull;return h^(h>>33);}
uint64_t hash_bytes(uint64_t h,const uint8_t* data,size_t size) {
    size_t i=0;
    for(;i+8<=size;i+=8){uint64_t w;std::memcpy(&w,data+i,8);h=(std::rotl(h,27)^w)*0x9fb21c651e98df25ull;}
    uint64_t tail=0;
    if(i<size)std::memcpy(&tail,data+i,size-i);
    h=(std::rotl(h,27)^tail^(uint64_t(size)<<56))*0x9fb21c651e98df25ull;
    return h^(h>>29);
}
struct Tables {
    std::array<uint32_t,256> rgb332,alpha8,int8,ai44;
    std::vector<uint32_t> rgb565,argb1555,argb4444;
    Tables():rgb565(65536),argb1555(65536),argb4444(65536) {
        for(uint32_t v=0;v<256;++v) {
            rgb332[v]=argb(0xff,expand(3,v>>5),expand(3,v>>2),expand(2,v));
            alpha8[v]=argb(v,v,v,v);int8[v]=argb(0xff,v,v,v);
            ai44[v]=argb(expand(4,v>>4),expand(4,v),expand(4,v),expand(4,v));
        }
        for(uint32_t v=0;v<65536;++v) {
            rgb565[v]=argb(0xff,expand(5,v>>11),expand(6,v>>5),expand(5,v));
            argb1555[v]=argb(expand(1,v>>15),expand(5,v>>10),expand(5,v>>5),expand(5,v));
            argb4444[v]=argb(expand(4,v>>12),expand(4,v>>8),expand(4,v>>4),expand(4,v));
        }
    }
};
// Never destroyed: the renderer thread may still be decoding textures while the
// process runs its static destructors at exit (function-local statics first
// used on that thread are destroyed before the thread is joined).
const Tables& tables(){static const Tables* const t=new Tables;return *t;}
constexpr uint32_t tmu_ram_bytes=4u<<20,tmu_mask=tmu_ram_bytes-1,page_shift=12;
}

VoodooState::VoodooState(Backend* backend):backend_(backend),decoder_(std::make_unique<glide::Decoder>()),packet_(std::make_unique<glide::Packet>()){reset();}
VoodooState::~VoodooState()=default;

void VoodooState::set_backend(Backend* backend) {
    if(backend_==backend)return;
    backend_=backend;
    if(backend_) {
        fog_sent_=false;
        for(auto& t:tmu_)t.cache.clear();
        flush_checkpoint_fb();
    }
}

void VoodooState::reset() {
    fbi_.fill(0);fbi_startw_=fbi_dwdx_=fbi_dwdy_=0;
    for(auto& t:tmu_) {
        t=Tmu{};
        t.ram.assign(tmu_ram_bytes,0);
        t.page_epoch.assign(tmu_ram_bytes>>page_shift,1);
    }
    fogblend_.fill(0);fogdelta_.fill(0);++fog_epoch_;fog_sent_=false;
    sverts_=0;front_=0;back_=1;buffers_=2;
    lfb_raw_.clear();lfb_pipe_.clear();
    checkpoint_fb_.clear();
    ++census.resets;
}

void VoodooState::set_layout(const uint32_t* w,size_t count) {
    if(count<13)throw std::runtime_error("short layout record");
    flush_lfb();
    rowpixels_=w[0];buffers_=w[3]==0xffffffffu?2:3;front_=w[5];back_=w[6];lfb_stride_=w[7];yorigin_=w[8];
    ++census.layouts[(uint64_t(yorigin_)<<32)|rowpixels_];
}
void VoodooState::restore_checkpoint(const uint32_t* words,size_t count) {
    std::vector<uint8_t> data(count*4);std::memcpy(data.data(),words,data.size());
    const auto& input=data;gdl::StateArchive ar(input);
    std::array<int64_t,9> gradients{};
    ar(fbi_,gradients);fbi_startw_=gradients[2];fbi_dwdx_=gradients[5];fbi_dwdy_=gradients[8];
    for(auto& t:tmu_)ar(t.r,t.starts,t.startt,t.startw,t.dsdx,t.dtdx,t.dwdx,t.dsdy,t.dtdy,t.dwdy);
    for(auto& t:tmu_)ar(t.palette);
    ar(rowpixels_,yorigin_,fogblend_,fogdelta_,svert_,sverts_);
    for(auto& t:tmu_) {
        ar.bytes(t.ram.data(),t.ram.size());++t.ram_epoch;++t.palette_epoch;
        std::fill(t.page_epoch.begin(),t.page_epoch.end(),t.ram_epoch);
        t.params_dirty=true;t.ncc_dirty[0]=t.ncc_dirty[1]=true;t.cache.clear();
    }
    std::vector<uint8_t> fb(2*1024*1024);ar.bytes(fb.data(),fb.size());
    std::array<uint32_t,3> offsets{};uint32_t aux=0;ar(offsets,aux);
    fog_sent_=false;++fog_epoch_;lfb_raw_.clear();lfb_pipe_.clear();
    checkpoint_fb_=std::move(fb);checkpoint_offsets_=offsets;checkpoint_aux_=aux;
    flush_checkpoint_fb();
}

void VoodooState::flush_checkpoint_fb() {
    if(!backend_||checkpoint_fb_.empty())return;
    if(!rowpixels_||rowpixels_>4096||yorigin_>4095){checkpoint_fb_.clear();return;}
    const uint32_t rows=yorigin_+1;
    std::vector<LfbPixel> pixels;pixels.reserve(rowpixels_);
    auto word=[&](uint64_t at){return uint16_t(checkpoint_fb_[at]|uint16_t(checkpoint_fb_[at+1])<<8);};
    for(unsigned target=0;target<3;++target) {
        if(checkpoint_offsets_[target]==0xffffffffu)continue;
        for(uint32_t y=0;y<rows;++y) {
            pixels.clear();
            for(uint32_t x=0;x<rowpixels_;++x) {
                const uint64_t address=uint64_t(checkpoint_offsets_[target])+2*(uint64_t(y)*rowpixels_+x);
                if(address+1>=checkpoint_fb_.size())break;
                const auto color=word(address);LfbPixel p;p.x=x;p.y=y;p.has_rgb=true;
                p.rgba=0xff000000u|uint32_t(((color>>11)*255)/31)<<16|uint32_t((((color>>5)&63)*255)/63)<<8|uint32_t((color&31)*255/31);
                const uint64_t depth=uint64_t(checkpoint_aux_)+2*(uint64_t(y)*rowpixels_+x);
                if(depth+1<checkpoint_fb_.size()){p.depth=word(depth);p.has_depth=true;}
                pixels.push_back(p);
            }
            if(!pixels.empty())backend_->lfb_raw(target,(1u<<9)|(1u<<10),pixels.data(),pixels.size());
        }
    }
    checkpoint_fb_.clear();
}

void VoodooState::passive(uint32_t chipmask,uint32_t index,uint32_t value) {
    if(chipmask&1)fbi_[index]=value;
    if(chipmask&2)tmu_[0].r[index]=value;
    if(chipmask&4)tmu_[1].r[index]=value;
}

void VoodooState::write_register(uint32_t chipmask,uint32_t index,uint32_t value) {
    index&=255;
    const Handler handler=handlers()[index];
    ++census.register_handler[unsigned(handler)];
    auto each_tmu=[&](auto&& f){if(chipmask&2)f(tmu_[0]);if(chipmask&4)f(tmu_[1]);};
    switch(handler) {
    case Handler::passive:passive(chipmask,index,value);break;
    case Handler::fpassive_4:passive(chipmask,index-0x80/4,uint32_t(float_to_int32(value,4)));break;
    case Handler::fpassive_12:passive(chipmask,index-0x80/4,uint32_t(float_to_int32(value,12)));break;
    case Handler::starts:each_tmu([&](Tmu& t){t.starts=int64_t(int32_t(value))<<14;});break;
    case Handler::startt:each_tmu([&](Tmu& t){t.startt=int64_t(int32_t(value))<<14;});break;
    case Handler::dsdx:each_tmu([&](Tmu& t){t.dsdx=int64_t(int32_t(value))<<14;});break;
    case Handler::dtdx:each_tmu([&](Tmu& t){t.dtdx=int64_t(int32_t(value))<<14;});break;
    case Handler::dsdy:each_tmu([&](Tmu& t){t.dsdy=int64_t(int32_t(value))<<14;});break;
    case Handler::dtdy:each_tmu([&](Tmu& t){t.dtdy=int64_t(int32_t(value))<<14;});break;
    case Handler::fstarts:each_tmu([&](Tmu& t){t.starts=float_to_int64(value,32);});break;
    case Handler::fstartt:each_tmu([&](Tmu& t){t.startt=float_to_int64(value,32);});break;
    case Handler::fdsdx:each_tmu([&](Tmu& t){t.dsdx=float_to_int64(value,32);});break;
    case Handler::fdtdx:each_tmu([&](Tmu& t){t.dtdx=float_to_int64(value,32);});break;
    case Handler::fdsdy:each_tmu([&](Tmu& t){t.dsdy=float_to_int64(value,32);});break;
    case Handler::fdtdy:each_tmu([&](Tmu& t){t.dtdy=float_to_int64(value,32);});break;
    case Handler::startw:{const int64_t v=int64_t(int32_t(value))<<2;if(chipmask&1)fbi_startw_=v;each_tmu([&](Tmu& t){t.startw=v;});break;}
    case Handler::dwdx:{const int64_t v=int64_t(int32_t(value))<<2;if(chipmask&1)fbi_dwdx_=v;each_tmu([&](Tmu& t){t.dwdx=v;});break;}
    case Handler::dwdy:{const int64_t v=int64_t(int32_t(value))<<2;if(chipmask&1)fbi_dwdy_=v;each_tmu([&](Tmu& t){t.dwdy=v;});break;}
    case Handler::fstartw:{const int64_t v=float_to_int64(value,32);if(chipmask&1)fbi_startw_=v;each_tmu([&](Tmu& t){t.startw=v;});break;}
    case Handler::fdwdx:{const int64_t v=float_to_int64(value,32);if(chipmask&1)fbi_dwdx_=v;each_tmu([&](Tmu& t){t.dwdx=v;});break;}
    case Handler::fdwdy:{const int64_t v=float_to_int64(value,32);if(chipmask&1)fbi_dwdy_=v;each_tmu([&](Tmu& t){t.dwdy=v;});break;}
    case Handler::triangle:++census.register_triangles;triangle();break;
    case Handler::fastfill:fastfill();break;
    case Handler::begin_tri:begin_triangle();break;
    case Handler::draw_tri:draw_triangle();break;
    case Handler::texture:
        each_tmu([&](Tmu& t){if(t.r[index]!=value){t.r[index]=value;t.params_dirty=true;}});
        break;
    case Handler::palette:
        each_tmu([&](Tmu& t){ncc_write(t,index,value);});
        break;
    case Handler::fogtable:
        if(chipmask&1) {
            const uint32_t base=2*(index-fogTable);
            const uint32_t old=fogdelta_[base]|(uint32_t(fogblend_[base])<<8)|(uint32_t(fogdelta_[base+1])<<16)|(uint32_t(fogblend_[base+1])<<24);
            if(old!=value) {
                fogdelta_[base]=uint8_t(value);fogblend_[base]=uint8_t(value>>8);
                fogdelta_[base+1]=uint8_t(value>>16);fogblend_[base+1]=uint8_t(value>>24);
                ++fog_epoch_;fog_sent_=false;++census.fog_writes;
            }
        }
        break;
    case Handler::sargb:
        fbi_[sAlpha]=as_bits(float(value>>24));fbi_[sRed]=as_bits(float((value>>16)&0xff));
        fbi_[sGreen]=as_bits(float((value>>8)&0xff));fbi_[sBlue]=as_bits(float(value&0xff));
        break;
    case Handler::fbiinit:
        // Gated exactly like the device: FBI selected and PCI initEnable bit 0.
        if((chipmask&1)&&(init_enable_&1))fbi_[index]=value;
        break;
    case Handler::nop:case Handler::swapbuffer:case Handler::other:default:break;
    }
}

void VoodooState::ncc_write(Tmu& t,uint32_t index,uint32_t value) {
    const uint32_t regindex=index-nccTable;
    if((value&0x80000000u)&&regindex>=4&&regindex<12) {
        const uint32_t entry=(bits(value,24,7)<<1)|(regindex&1);
        const uint32_t rgb=0xff000000u|value;
        const uint32_t argb6666=argb(expand(6,value>>18),expand(6,value>>12),expand(6,value>>6),expand(6,value));
        if(t.palette[0][entry]!=rgb||t.palette[1][entry]!=argb6666) {
            t.palette[0][entry]=rgb;t.palette[1][entry]=argb6666;++t.palette_epoch;++census.palette_writes;
        }
        return;
    }
    if(t.r[index]==value)return;
    t.r[index]=value;t.ncc_dirty[regindex/12]=true;++t.palette_epoch;++census.ncc_writes;
}

void VoodooState::recompute_texture(Tmu& t) {
    const uint32_t texlod=t.r[tLOD],texmode=t.r[textureMode];
    t.lodmask=0x1ff;
    if(bits(texlod,19))t.lodmask=bits(texlod,18)?0x0aa:0x155;
    t.wmask=t.hmask=0xff;
    if(bits(texlod,20))t.hmask>>=bits(texlod,21,2);else t.wmask>>=bits(texlod,21,2);
    const unsigned bppscale=bits(texmode,8,4)>>3;
    uint32_t base=(t.r[texBaseAddr]&0xfffff)<<3;
    t.lodoffset[0]=base&tmu_mask;
    if(bits(texlod,24)&&bits(texlod,28,4)==0) {
        t.lodoffset[1]=((t.r[texBaseAddr_1]&0xfffff)<<3)&tmu_mask;
        t.lodoffset[2]=((t.r[texBaseAddr_2]&0xfffff)<<3)&tmu_mask;
        base=(t.r[texBaseAddr_3_8]&0xfffff)<<3;
        t.lodoffset[3]=base&tmu_mask;
    } else {
        for(unsigned lod=1;lod<=3;++lod) {
            if(t.lodmask&(1u<<(lod-1)))base+=(((t.wmask>>(lod-1))+1)*((t.hmask>>(lod-1))+1))<<bppscale;
            t.lodoffset[lod]=base&tmu_mask;
        }
    }
    for(unsigned lod=4;lod<=8;++lod) {
        if(t.lodmask&(1u<<(lod-1))) {
            uint32_t size=((t.wmask>>(lod-1))+1)*((t.hmask>>(lod-1))+1);
            if(size<4)size=4;
            base+=size<<bppscale;
        }
        t.lodoffset[lod]=base&tmu_mask;
    }
    t.params_dirty=false;
}

TextureInfo VoodooState::prepare_texture(unsigned index) {
    Tmu& t=tmu_[index];
    if(t.params_dirty)recompute_texture(t);
    ++census.texture_lookups;
    const uint32_t texmode=t.r[textureMode],texlod=t.r[tLOD],format=bits(texmode,8,4);
    const bool ncc=(format&7)==1;
    const bool paletted=!ncc&&(format==5||format==6||format==7||format==14||format==15);
    const uint32_t ncc_select=bits(texmode,5);
    // Levels the sampler can reach: LOD is clamped to [lodmin,lodmax], then a
    // level missing from the mask is replaced by the next one.
    auto reach=[&](uint32_t ilod){ilod=std::min(ilod,8u);ilod+=(~t.lodmask>>ilod)&1;return std::min(ilod,8u);};
    const uint32_t first=reach((bits(texlod,0,6)<<6)>>8),last=std::max(first,reach((bits(texlod,6,6)<<6)>>8));
    uint64_t key=mix(0x1234,t.r[texBaseAddr]);
    key=mix(key,(uint64_t(texlod&0x1fffffffu)<<32)|(format<<4)|(ncc_select<<1)|index);
    if(bits(texlod,24)&&bits(texlod,28,4)==0)
        key=mix(mix(mix(key,t.r[texBaseAddr_1]),t.r[texBaseAddr_2]),t.r[texBaseAddr_3_8]);
    const unsigned bpp=format<8?1:2;
    auto level_bytes=[&](unsigned lod){return ((t.wmask>>lod)+1)*((t.hmask>>lod)+1)*bpp;};
    if(backend_) {
        // The backend evicted textures: every cached hash must be shown to it again (has_texture, or a new upload).
        const uint64_t epoch=backend_->texture_epoch();
        if(epoch!=backend_texture_epoch_){backend_texture_epoch_=epoch;for(auto& unit:tmu_)unit.cache.clear();}
    }
    auto& cached=t.cache[key];
    bool valid=cached.info.hash!=0;
    if(valid&&(ncc||paletted)&&cached.palette_epoch!=t.palette_epoch)valid=false;
    if(valid&&cached.ram_epoch!=t.ram_epoch) {
        // Some texture memory changed since validation: check only our pages.
        for(unsigned lod=first;lod<=last&&valid;++lod) {
            const uint32_t begin=t.lodoffset[lod]>>page_shift,pages=((t.lodoffset[lod]&((1u<<page_shift)-1))+level_bytes(lod)+(1u<<page_shift)-1)>>page_shift;
            for(uint32_t p=0;p<pages;++p)
                if(t.page_epoch[(begin+p)&((tmu_ram_bytes>>page_shift)-1)]>cached.ram_epoch){valid=false;break;}
        }
        if(valid)cached.ram_epoch=t.ram_epoch;
    }
    if(valid)return cached.info;

    // Hash the reachable levels plus everything that changes their decoded colours.
    ++census.texture_hashes;
    uint64_t h=mix(mix(0xabcdef,format),(uint64_t(t.wmask)<<32)|(t.hmask<<16)|(first<<8)|last);
    std::vector<uint8_t> scratch;
    auto level_data=[&](unsigned lod)->const uint8_t* {
        const uint32_t size=level_bytes(lod),at=t.lodoffset[lod];
        if(at+size<=tmu_ram_bytes)return t.ram.data()+at;
        scratch.resize(size);
        for(uint32_t i=0;i<size;++i)scratch[i]=t.ram[(at+i)&tmu_mask];
        return scratch.data();
    };
    for(unsigned lod=first;lod<=last;++lod)h=hash_bytes(h,level_data(lod),level_bytes(lod));
    const uint32_t* lookup8=nullptr;
    const std::vector<uint32_t>* lookup16=nullptr;
    const auto& tb=tables();
    if(ncc) {
        if(t.ncc_dirty[ncc_select]) {
            const uint32_t* regs=&t.r[nccTable+12*ncc_select];
            for(uint32_t i=0;i<256;++i) {
                const uint32_t yi=bits(i,4,4);
                const int32_t y=int32_t((regs[yi>>2]>>(8*(yi&3)))&0xff);
                const uint32_t ii=regs[4+bits(i,2,2)],qq=regs[8+bits(i,0,2)];
                auto sext9=[](uint32_t v){return int32_t(v<<23)>>23;};
                const int32_t r=std::clamp(y+sext9(ii>>18)+sext9(qq>>18),0,255);
                const int32_t g=std::clamp(y+sext9(ii>>9)+sext9(qq>>9),0,255);
                const int32_t b=std::clamp(y+sext9(ii)+sext9(qq),0,255);
                t.ncc[ncc_select][i]=argb(0xff,uint32_t(r),uint32_t(g),uint32_t(b));
            }
            t.ncc_dirty[ncc_select]=false;
        }
        lookup8=t.ncc[ncc_select].data();
        h=hash_bytes(h,reinterpret_cast<const uint8_t*>(lookup8),1024);
    } else if(paletted) {
        lookup8=t.palette[format==6?1:0].data();
        h=hash_bytes(h,reinterpret_cast<const uint8_t*>(lookup8),1024);
    } else switch(format) {
        case 0:case 8:lookup8=tb.rgb332.data();break;
        case 2:lookup8=tb.alpha8.data();break;
        case 3:case 13:lookup8=tb.int8.data();break;
        case 4:lookup8=tb.ai44.data();break;
        case 10:lookup16=&tb.rgb565;break;
        case 11:lookup16=&tb.argb1555;break;
        case 12:lookup16=&tb.argb4444;break;
        default:lookup8=tb.int8.data();break;
    }
    if(!h)h=1;
    TextureInfo info;
    info.hash=h;info.wmask=t.wmask;info.hmask=t.hmask;info.first_lod=first;info.last_lod=last;
    if(!backend_||!backend_->has_texture(h)) {
        DecodedTexture decoded;
        decoded.width=t.wmask+1;decoded.height=t.hmask+1;decoded.first_lod=first;decoded.last_lod=last;
        for(unsigned lod=0;lod<9;++lod) {
            const uint32_t w=(t.wmask>>lod)+1,hh=(t.hmask>>lod)+1;
            decoded.level[lod].assign(size_t(w)*hh,0);
            if(lod<first||lod>last)continue;
            const uint8_t* src=level_data(lod);
            uint32_t* dst=decoded.level[lod].data();
            for(uint32_t i=0;i<w*hh;++i) {
                uint32_t color;
                if(format<8)color=lookup8[src[i]];
                else {
                    const uint32_t texel=uint32_t(src[2*i])|(uint32_t(src[2*i+1])<<8);
                    if(lookup16)color=(*lookup16)[texel];
                    else color=(lookup8[texel&0xff]&0xffffff)|((texel&0xff00)<<16);
                }
                dst[i]=to_rgba8(color);
            }
        }
        if(backend_)backend_->define_texture(h,std::move(decoded));
    }
    if(seen_textures_.emplace(h,true).second)++census.distinct_textures;
    cached.info=info;cached.ram_epoch=t.ram_epoch;cached.palette_epoch=t.palette_epoch;
    return info;
}

void VoodooState::write_texture(uint32_t byte_offset,uint32_t data) {
    const uint32_t offset=byte_offset/4,tmunum=bits(offset,19,2),lod=bits(offset,15,4);
    if(tmunum>=2||lod>8){++census.texture_words_ignored;return;}
    ++census.texture_words[tmunum];
    Tmu& t=tmu_[tmunum];
    if(t.params_dirty)recompute_texture(t);
    const bool seq=bits(tmu_[0].r[textureMode],31);
    const uint32_t texlod=t.r[tLOD];
    if(bits(texlod,25))data=__builtin_bswap32(data);
    if(bits(texlod,26))data=std::rotl(data,16);
    const uint32_t bytes=bits(t.r[textureMode],8,4)<8?1:2;
    const uint32_t tt=bits(offset,7,8),ts=(offset<<((seq&&bytes==1)?2:1))&0xff;
    const uint32_t offs=tt*((t.wmask>>lod)+1)+ts;
    const uint32_t at=(t.lodoffset[lod]+((bytes*offs)&~3u))&tmu_mask;
    if(at+4>tmu_ram_bytes)return;
    uint32_t old;std::memcpy(&old,t.ram.data()+at,4);
    if(old==data)return;
    std::memcpy(t.ram.data()+at,&data,4);
    ++t.ram_epoch;
    t.page_epoch[at>>page_shift]=t.ram_epoch;t.page_epoch[(at+3)>>page_shift]=t.ram_epoch;
}

VoodooState::SetupVertex VoodooState::register_vertex() const {
    SetupVertex v;
    v.x=as_float(fbi_[sVx]);v.y=as_float(fbi_[sVy]);v.wb=as_float(fbi_[sWb]);
    v.w0=as_float(fbi_[sWtmu0]);v.s0=as_float(fbi_[sS_W0]);v.t0=as_float(fbi_[sT_W0]);
    v.w1=as_float(fbi_[sWtmu1]);v.s1=as_float(fbi_[sS_Wtmu1]);v.t1=as_float(fbi_[sT_Wtmu1]);
    v.a=as_float(fbi_[sAlpha]);v.r=as_float(fbi_[sRed]);v.g=as_float(fbi_[sGreen]);v.b=as_float(fbi_[sBlue]);
    return v;
}
void VoodooState::begin_triangle(){svert_[2]=register_vertex();svert_[0]=svert_[1]=svert_[2];sverts_=1;}
void VoodooState::draw_triangle() {
    if(!bits(fbi_[sSetupMode],16))svert_[0]=svert_[1];
    svert_[1]=svert_[2];svert_[2]=register_vertex();
    if(++sverts_>=3)setup_and_draw_triangle();
}

void VoodooState::vertex_packet(const uint32_t* words,size_t count) {
    if(!backend_) {
        if(count) {
            // Packet type 3 header word carries sSetupMode assumptions via decoder; only decode if tiny,
            // otherwise skip full vertex unpacking and triangle setup while Source B owns display.
            const uint32_t header=words[0];
            if((header&7u)==3u) {
                // Packet 3 load/draw triangles: sverts_ resets at end of strip/list; no GPU consumer is attached.
                sverts_=0;
                return;
            }
        }
    }
    // Scratch owned by this object, not function-local statics: see tables().
    glide::Packet& packet=*packet_;
    const auto status=decoder_->decode_into(packet,words,count,0);
    if(status.status!=glide::DecodeResult::Status::complete)throw std::runtime_error("vertex packet does not decode: "+status.error);
    for(const auto& op:packet.operations) {
        const auto* batch=std::get_if<glide::VertexBatch>(&op);
        if(!batch)continue;
        fbi_[sSetupMode]=batch->setup_mode;
        ++census.setup_mode[batch->setup_mode];
        for(size_t i=0;i<batch->vertices.size();++i) {
            const auto& v=batch->vertices[i];using V=glide::Vertex;
            const SetupVertex s{v.value(V::x),v.value(V::y),v.value(V::z),v.value(V::wb),v.value(V::r),v.value(V::g),v.value(V::b),v.value(V::a),
                v.value(V::s0),v.value(V::t0),v.value(V::w0),v.value(V::s1),v.value(V::t1),v.value(V::w1)};
            if((batch->command==1&&i==0)||(batch->command==0&&i%3==0)){sverts_=1;svert_[0]=svert_[1]=svert_[2]=s;}
            else {
                if(!bits(batch->setup_mode,16))svert_[0]=svert_[1];
                svert_[1]=svert_[2];svert_[2]=s;
                if(++sverts_>=3)setup_and_draw_triangle();
            }
        }
    }
}

void VoodooState::setup_and_draw_triangle() {
    ++census.setup_triangles;
    if(!backend_)return;
    // Same rule as the software device (check_setup): coordinates outside
    // signed 12.4 or not finite saturate, every vertex alike. An unclipped
    // triangle that leaves the framebuffer needs nothing here: the render
    // target's scissor clips it.
    for(auto& sv:svert_){
        if(!setup_math::coordinate_in_range(sv.x))sv.x=setup_math::saturate_coordinate(sv.x);
        if(!setup_math::coordinate_in_range(sv.y))sv.y=setup_math::saturate_coordinate(sv.y);
    }
    const auto& sv0=svert_[0];const auto& sv1=svert_[1];const auto& sv2=svert_[2];
    float divisor=(sv0.x-sv1.x)*(sv0.y-sv2.y)-(sv0.x-sv2.x)*(sv0.y-sv1.y);
    const uint32_t mode=fbi_[sSetupMode];
    if(bits(mode,17)) {
        uint32_t culling_sign=bits(mode,18);
        const uint32_t divisor_sign=divisor<0;
        if(!bits(mode,16)&&!bits(mode,19))culling_sign^=(sverts_-3)&1;
        if(divisor_sign==culling_sign){++census.culled;return;}
    }
    divisor=1.0f/divisor;
    // Conversions as in the reference build (truncating x86 float-to-integer:
    // NaN, infinity and out-of-range values give the most negative integer),
    // the same helpers the software device uses.
    auto s16fix=[](float v){return uint32_t(int32_t(int16_t(setup_math::to_s32(v*16.0f))));};
    fbi_[vertexAx]=s16fix(sv0.x);fbi_[vertexAy]=s16fix(sv0.y);
    fbi_[vertexBx]=s16fix(sv1.x);fbi_[vertexBy]=s16fix(sv1.y);
    fbi_[vertexCx]=s16fix(sv2.x);fbi_[vertexCy]=s16fix(sv2.y);
    const float dx1=sv0.y-sv2.y,dx2=sv0.y-sv1.y,dy1=sv0.x-sv1.x,dy2=sv0.x-sv2.x;
    const float argbzscale=4096.0f,argbzdiv=argbzscale*divisor;
    auto fix32=[](float v){return uint32_t(setup_math::to_s32(v));};
    auto fix64=[](float v){return setup_math::to_s64(v);};
    auto plane32=[&](float SetupVertex::*m,Reg start,Reg ddx,Reg ddy) {
        fbi_[start]=fix32(sv0.*m*argbzscale);
        fbi_[ddx]=fix32(((sv0.*m-sv1.*m)*dx1-(sv0.*m-sv2.*m)*dx2)*argbzdiv);
        fbi_[ddy]=fix32(((sv0.*m-sv2.*m)*dy1-(sv0.*m-sv1.*m)*dy2)*argbzdiv);
    };
    if(bits(mode,0)) {
        plane32(&SetupVertex::r,startR,dRdX,dRdY);plane32(&SetupVertex::g,startG,dGdX,dGdY);plane32(&SetupVertex::b,startB,dBdX,dBdY);
    }
    if(bits(mode,1))plane32(&SetupVertex::a,startA,dAdX,dAdY);
    if(bits(mode,2))plane32(&SetupVertex::z,startZ,dZdX,dZdY);
    const float wscale=65536.0f*65536.0f,wdiv=wscale*divisor;
    auto plane64=[&](float SetupVertex::*m,int64_t& start,int64_t& ddx,int64_t& ddy) {
        start=fix64(sv0.*m*wscale);
        ddx=fix64(((sv0.*m-sv1.*m)*dx1-(sv0.*m-sv2.*m)*dx2)*wdiv);
        ddy=fix64(((sv0.*m-sv2.*m)*dy1-(sv0.*m-sv1.*m)*dy2)*wdiv);
    };
    Tmu& t0=tmu_[0];Tmu& t1=tmu_[1];
    if(bits(mode,3)) {
        plane64(&SetupVertex::wb,fbi_startw_,fbi_dwdx_,fbi_dwdy_);
        t0.startw=t1.startw=fbi_startw_;t0.dwdx=t1.dwdx=fbi_dwdx_;t0.dwdy=t1.dwdy=fbi_dwdy_;
    }
    if(bits(mode,4)) {
        plane64(&SetupVertex::w0,t0.startw,t0.dwdx,t0.dwdy);
        t1.startw=t0.startw;t1.dwdx=t0.dwdx;t1.dwdy=t0.dwdy;
    }
    if(bits(mode,5)) {
        plane64(&SetupVertex::s0,t0.starts,t0.dsdx,t0.dsdy);plane64(&SetupVertex::t0,t0.startt,t0.dtdx,t0.dtdy);
        t1.starts=t0.starts;t1.dsdx=t0.dsdx;t1.dsdy=t0.dsdy;t1.startt=t0.startt;t1.dtdx=t0.dtdx;t1.dtdy=t0.dtdy;
    }
    if(bits(mode,6))plane64(&SetupVertex::w1,t1.startw,t1.dwdx,t1.dwdy);
    if(bits(mode,7)) {
        plane64(&SetupVertex::s1,t1.starts,t1.dsdx,t1.dsdy);plane64(&SetupVertex::t1,t1.startt,t1.dtdx,t1.dtdy);
    }
    triangle();
}

bool VoodooState::fill_draw_state(DrawState& s) {
    s.fbzcp=fbi_[fbzColorPath];s.fogmode=fbi_[fogMode];s.alphamode=fbi_[alphaMode];s.fbzmode=fbi_[fbzMode];
    const uint32_t buffer=bits(s.fbzmode,14,2);
    if(buffer>1)return false;
    s.target=buffer==0?front_:back_;
    s.color0=fbi_[color0];s.color1=fbi_[color1];s.fogcolor=fbi_[fogColor];s.zacolor=fbi_[zaColor];
    s.chromakey=fbi_[chromaKey];s.chromarange=fbi_[chromaRange];s.stipple=fbi_[stipple];
    s.clip_left=bits(fbi_[clipLeftRight],16,10);s.clip_right=bits(fbi_[clipLeftRight],0,10);
    s.clip_top=bits(fbi_[clipLowYHighY],16,10);s.clip_bottom=bits(fbi_[clipLowYHighY],0,10);
    s.yorigin=yorigin_;s.fog_epoch=fog_epoch_;
    s.tex_present=0;s.tmu_config_texel=0;
    if(!bits(fbi_[fbiInit3],6)) {
        for(unsigned i=0;i<2;++i) {
            if(bits(tmu_[i].r[tLOD],0,6)>=32)continue;
            s.tex_present|=1u<<i;
            s.texmode[i]=tmu_[i].r[textureMode];s.tlod[i]=tmu_[i].r[tLOD];s.tdetail[i]=tmu_[i].r[tDetail];
        }
        if((s.tex_present&1)&&bits(tmu_[0].r[trexInit1],18))s.tmu_config_texel=1;
    }
    return true;
}

void VoodooState::triangle() {
    if(!backend_){++census.triangles;return;}
    flush_lfb();
    DrawState s;
    if(!fill_draw_state(s)){++census.null_target;return;}
    const int32_t ax=int16_t(fbi_[vertexAx]),ay=int16_t(fbi_[vertexAy]);
    // Subpixel adjustment is applied to the internal start registers (reference triangle()).
    if(bits(s.fbzcp,26)) {
        ++census.subpixel_adjust_draws;
        const int32_t dx=8-(ax&15),dy=8-(ay&15);
        auto adjust32=[&](Reg start,Reg ddx,Reg ddy,bool is24) {
            const int32_t st=is24?sext24(fbi_[start]):int32_t(fbi_[start]);
            const int32_t gx=is24?sext24(fbi_[ddx]):int32_t(fbi_[ddx]),gy=is24?sext24(fbi_[ddy]):int32_t(fbi_[ddy]);
            fbi_[start]=uint32_t(setup_math::subpixel<int32_t>(st,dx,dy,gx,gy)); // 32-bit wrapping, as the reference
        };
        adjust32(startR,dRdX,dRdY,true);adjust32(startG,dGdX,dGdY,true);adjust32(startB,dBdX,dBdY,true);
        adjust32(startA,dAdX,dAdY,true);adjust32(startZ,dZdX,dZdY,false);
        fbi_startw_=setup_math::subpixel<int64_t>(fbi_startw_,dx,dy,fbi_dwdx_,fbi_dwdy_);
        for(auto& t:tmu_) {
            t.startw=setup_math::subpixel<int64_t>(t.startw,dx,dy,t.dwdx,t.dwdy);
            t.starts=setup_math::subpixel<int64_t>(t.starts,dx,dy,t.dsdx,t.dsdy);
            t.startt=setup_math::subpixel<int64_t>(t.startt,dx,dy,t.dtdx,t.dtdy);
        }
    }
    for(unsigned pass=0;pass<2;++pass) {
        const uint64_t epoch=backend_->texture_epoch();
        for(unsigned i=0;i<2;++i)if(s.tex_present&(1u<<i))s.tex[i]=prepare_texture(i);
        if(backend_->texture_epoch()==epoch)break;   // an upload evicted textures: validate both units again
    }
    if(!fog_sent_&&backend_){backend_->set_fog_table(fogblend_,fogdelta_);fog_sent_=true;}

    // census
    ++census.triangles;
    {
        Census::Combo c{s.fbzmode,s.fbzcp,s.alphamode&0x00ffffffu,s.fogmode,
            (s.tex_present&1)?s.texmode[0]:0xffffffffu,(s.tex_present&2)?s.texmode[1]:0xffffffffu,
            (s.tex_present&1)?s.tlod[0]:0xffffffffu,(s.tex_present&2)?s.tlod[1]:0xffffffffu,s.tex_present};
        ++census.combos[c];
        ++census.fbzmode[s.fbzmode];++census.fbzcp[s.fbzcp];++census.alphamode[s.alphamode&0x00ffffffu];++census.fogmode[s.fogmode];
        if(bits(s.alphamode,0))++census.alpha_ref[s.alphamode>>24];
        if(bits(s.fbzmode,2))++census.stipple[s.stipple];
        if(bits(s.fbzmode,1)){++census.chromakey[s.chromakey];++census.chromarange[s.chromarange];}
        if(bits(s.fbzmode,16)){++census.depth_bias_draws;++census.zacolor[s.zacolor&0xffff];}
        if(bits(s.fogmode,0))++census.fogcolor_count[s.fogcolor];
        ++census.clip[bits(s.fbzmode,0)?((uint64_t(s.clip_left)<<48)|(uint64_t(s.clip_right)<<32)|(uint64_t(s.clip_top)<<16)|s.clip_bottom):~0ull];
        for(unsigned i=0;i<2;++i)if(s.tex_present&(1u<<i)) {
            ++census.texmode[i][s.texmode[i]];++census.tlod[i][s.tlod[i]];++census.tdetail[i][s.tdetail[i]];
            ++census.tex_format[i][bits(s.texmode[i],8,4)];
            ++census.tex_size[i][((s.tex[i].wmask+1)<<16)|(s.tex[i].hmask+1)];
            ++census.trex_init1[i][tmu_[i].r[trexInit1]];
        }
        const bool uses_texel=bits(s.fbzcp,0,2)==1||bits(s.fbzcp,2,2)==1||bits(s.fbzcp,10,3)==4||bits(s.fbzcp,10,3)==5||bits(s.fbzcp,19,3)==4||bits(s.fbzcp,7);
        if(s.tex_present){if(uses_texel)++census.tex_used_by_color_path;else ++census.tex_unused_by_color_path;}
        const uint32_t mode=fbi_[sSetupMode];
        const bool uses_iter_rgb=bits(s.fbzcp,0,2)==0||(!bits(s.fbzcp,4)&&!bits(s.fbzcp,7));
        if(uses_iter_rgb&&!bits(mode,0))++census.stale_iterator_draws;
    }
    if(!backend_)return;

    const int32_t vx[3]={ax,int16_t(fbi_[vertexBx]),int16_t(fbi_[vertexCx])};
    const int32_t vy[3]={ay,int16_t(fbi_[vertexBy]),int16_t(fbi_[vertexCy])};
    const int32_t sr=sext24(fbi_[startR]),sg=sext24(fbi_[startG]),sb=sext24(fbi_[startB]),sa=sext24(fbi_[startA]),sz=int32_t(fbi_[startZ]);
    const int32_t rx=sext24(fbi_[dRdX]),gx=sext24(fbi_[dGdX]),bx=sext24(fbi_[dBdX]),axg=sext24(fbi_[dAdX]),zx=int32_t(fbi_[dZdX]);
    const int32_t ry=sext24(fbi_[dRdY]),gy=sext24(fbi_[dGdY]),by=sext24(fbi_[dBdY]),ayg=sext24(fbi_[dAdY]),zy=int32_t(fbi_[dZdY]);
    const int32_t lod0=(s.tex_present&1)?compute_lodbase(tmu_[0].dsdx,tmu_[0].dsdy,tmu_[0].dtdx,tmu_[0].dtdy):0;
    const int32_t lod1=(s.tex_present&2)?compute_lodbase(tmu_[1].dsdx,tmu_[1].dsdy,tmu_[1].dtdx,tmu_[1].dtdy):0;
    TriangleSetup out;
    for(unsigned k=0;k<3;++k){out.x[k]=float(vx[k]/16.0);out.y[k]=float(vy[k]/16.0);}
    TriPlanes& p=out.planes;
    p.ref_x=ax>>4;p.ref_y=ay>>4;
    const int32_t c[5][3]={{sr,rx,ry},{sg,gx,gy},{sb,bx,by},{sa,axg,ayg},{sz,zx,zy}};
    std::memcpy(p.c,c,sizeof c);
    p.lodbase[0]=lod0;p.lodbase[1]=lod1;
    const Tmu& a=tmu_[0];const Tmu& b=tmu_[1];
    const int64_t w[7][3]={{fbi_startw_,fbi_dwdx_,fbi_dwdy_},{a.starts,a.dsdx,a.dsdy},{a.startt,a.dtdx,a.dtdy},{a.startw,a.dwdx,a.dwdy},
        {b.starts,b.dsdx,b.dsdy},{b.startt,b.dtdx,b.dtdy},{b.startw,b.dwdx,b.dwdy}};
    for(unsigned i=0;i<7;++i)for(unsigned j=0;j<3;++j){p.w[i][j][0]=int32_t(uint32_t(uint64_t(w[i][j])));p.w[i][j][1]=int32_t(w[i][j]>>32);}
    if(int64_t(vx[1]-vx[0])*(vy[2]-vy[0])==int64_t(vx[2]-vx[0])*(vy[1]-vy[0])){++census.degenerate;return;}
    backend_->triangle(s,out);
}

void VoodooState::fastfill() {
    if(!backend_){++census.fastfills;return;}
    flush_lfb();
    DrawState s;
    ++census.fastfills;
    if(!fill_draw_state(s)){++census.null_target;return;}
    ++census.fastfill_fbzmode[s.fbzmode];
    if(!bits(s.fbzmode,9)&&!bits(s.fbzmode,10))return;
    if(!backend_||s.clip_left>=s.clip_right||s.clip_top>=s.clip_bottom)return;
    uint32_t top=s.clip_top,bottom=s.clip_bottom;
    if(bits(s.fbzmode,17)) {
        // rows y in [top,bottom) land on yorigin-y
        const int64_t t=int64_t(yorigin_)-(int64_t(bottom)-1),b=int64_t(yorigin_)-int64_t(top)+1;
        if(b<=0)return;
        top=uint32_t(std::max<int64_t>(t,0));bottom=uint32_t(b);
    }
    backend_->fastfill(s,s.clip_left,s.clip_right,top,bottom);
}

void VoodooState::swap(uint32_t command) {
    flush_lfb();
    checkpoint_fb_.clear();
    ++census.swaps;++census.swap_command[command];
    if(!bits(command,9)){front_=(front_+1)%buffers_;back_=(front_+1)%buffers_;}
}

uint32_t VoodooState::expand_lfb(uint32_t lfbmode,uint32_t data,uint32_t color[2],uint16_t depth[2]) const {
    // Returns the reference mask: per pixel nibble bit0 RGB, bit1 alpha, bit2 depth, bit3 depth-in-MSW.
    depth[0]=depth[1]=uint16_t(fbi_[zaColor]);
    const uint32_t src_alpha=fbi_[zaColor]>>24,lanes=bits(lfbmode,9,2),format=bits(lfbmode,0,4);
    auto rgb=[&](unsigned rb,unsigned gb,unsigned bb,unsigned rs,unsigned gs,unsigned bs){return argb(src_alpha,expand(rb,data>>rs),expand(gb,data>>gs),expand(bb,data>>bs));};
    auto argbx=[&](unsigned ab,unsigned rb,unsigned gb,unsigned bb,unsigned as,unsigned rs,unsigned gs,unsigned bs){return argb(expand(ab,data>>as),expand(rb,data>>rs),expand(gb,data>>gs),expand(bb,data>>bs));};
    const uint32_t two_rgb=0x11,two_argb=0x33,one_rgb=0x01,one_argb=0x03;
    switch(16*lanes+format) {
    case 0:case 32:color[0]=rgb(5,6,5,11,5,0);color[1]=rgb(5,6,5,27,21,16);return two_rgb;
    case 16:case 48:color[0]=rgb(5,6,5,0,5,11);color[1]=rgb(5,6,5,16,21,27);return two_rgb;
    case 1:color[0]=rgb(5,5,5,10,5,0);color[1]=rgb(5,5,5,26,21,16);return two_rgb;
    case 17:color[0]=rgb(5,5,5,0,5,10);color[1]=rgb(5,5,5,16,21,26);return two_rgb;
    case 33:color[0]=rgb(5,5,5,11,6,1);color[1]=rgb(5,5,5,27,22,17);return two_rgb;
    case 49:color[0]=rgb(5,5,5,1,6,11);color[1]=rgb(5,5,5,17,22,27);return two_rgb;
    case 2:color[0]=argbx(1,5,5,5,15,10,5,0);color[1]=argbx(1,5,5,5,31,26,21,16);return two_argb;
    case 18:color[0]=argbx(1,5,5,5,15,0,5,10);color[1]=argbx(1,5,5,5,31,16,21,26);return two_argb;
    case 34:color[0]=argbx(1,5,5,5,0,11,6,1);color[1]=argbx(1,5,5,5,16,27,22,17);return two_argb;
    case 50:color[0]=argbx(1,5,5,5,0,1,6,11);color[1]=argbx(1,5,5,5,16,17,22,27);return two_argb;
    case 4:color[0]=rgb(8,8,8,16,8,0);return one_rgb;
    case 20:color[0]=rgb(8,8,8,0,8,16);return one_rgb;
    case 36:color[0]=rgb(8,8,8,24,16,8);return one_rgb;
    case 52:color[0]=rgb(8,8,8,8,16,24);return one_rgb;
    case 5:color[0]=argbx(8,8,8,8,24,16,8,0);return one_argb;
    case 21:color[0]=argbx(8,8,8,8,24,0,8,16);return one_argb;
    case 37:color[0]=argbx(8,8,8,8,0,24,16,8);return one_argb;
    case 53:color[0]=argbx(8,8,8,8,0,8,16,24);return one_argb;
    case 12:case 44:color[0]=rgb(5,6,5,11,5,0);depth[0]=uint16_t(data>>16);return one_rgb|0x08;
    case 28:case 60:color[0]=rgb(5,6,5,0,5,11);depth[0]=uint16_t(data>>16);return one_rgb|0x08;
    case 13:color[0]=rgb(5,5,5,10,5,0);depth[0]=uint16_t(data>>16);return one_rgb|0x08;
    case 29:color[0]=rgb(5,5,5,0,5,10);depth[0]=uint16_t(data>>16);return one_rgb|0x08;
    case 45:color[0]=rgb(5,5,5,11,6,1);depth[0]=uint16_t(data>>16);return one_rgb|0x08;
    case 61:color[0]=rgb(5,5,5,1,6,11);depth[0]=uint16_t(data>>16);return one_rgb|0x08;
    case 14:color[0]=argbx(1,5,5,5,15,10,5,0);depth[0]=uint16_t(data>>16);return one_argb|0x08;
    case 30:color[0]=argbx(1,5,5,5,15,0,5,10);depth[0]=uint16_t(data>>16);return one_argb|0x08;
    case 46:color[0]=argbx(1,5,5,5,0,11,6,1);depth[0]=uint16_t(data>>16);return one_argb|0x08;
    case 62:color[0]=argbx(1,5,5,5,0,1,6,11);depth[0]=uint16_t(data>>16);return one_argb|0x08;
    case 15:case 31:case 47:case 63:depth[0]=uint16_t(data);depth[1]=uint16_t(data>>16);return 0x44;
    default:return 0;
    }
}

void VoodooState::write_lfb(uint32_t byte_offset,uint32_t data,uint32_t mem_mask) {
    ++census.lfb_words;
    if(!backend_)return;
    const uint32_t lfbmode=fbi_[lfbMode],fbzmode=fbi_[fbzMode];
    ++census.lfb_mode[lfbmode];++census.lfb_fbzmode[fbzmode];
    if(bits(lfbmode,12)){data=__builtin_bswap32(data);mem_mask=__builtin_bswap32(mem_mask);}
    if(bits(lfbmode,11)){data=std::rotl(data,16);mem_mask=std::rotl(mem_mask,16);}
    uint32_t color[2]={0,0};uint16_t depth[2]={0,0};
    uint32_t present=expand_lfb(lfbmode,data,color,depth);
    uint32_t offset=byte_offset/4;
    if(present&0xf0)offset<<=1;
    uint32_t x=offset&((1u<<lfb_stride_)-1);
    const uint32_t y=(offset>>lfb_stride_)&0x3ff;
    if(!(mem_mask&0x0000ffffu))present&=~(0x0fu-0x08u);
    if(!(mem_mask&0xffff0000u))present&=~(0xf0u+0x08u);
    const uint32_t selection=bits(lfbmode,4,2);
    if(selection>1)return;
    const uint32_t target=selection==0?front_:back_;
    const bool pipeline=bits(lfbmode,8);
    for(unsigned pix=0;present;++pix,++x,present>>=4) {
        if(!(present&0x0f))continue;
        LfbPixel p;
        p.x=x;p.rgba=color[pix];p.depth=depth[pix];
        p.has_rgb=present&1;p.has_alpha=present&2;p.has_depth=present&0x0c;
        if(!pipeline) {
            const int64_t row=bits(lfbmode,13)?int64_t(yorigin_)-y:int64_t(y);
            if(row<0)continue;
            p.y=uint32_t(row);
            ++census.lfb_pixels_raw;
            if(!backend_)continue;
            if(!lfb_raw_.empty()&&(lfb_raw_target_!=target||lfb_raw_fbzmode_!=fbzmode))flush_lfb();
            if(!lfb_pipe_.empty())flush_lfb();
            lfb_raw_target_=target;lfb_raw_fbzmode_=fbzmode;lfb_raw_.push_back(p);
        } else {
            p.y=y;
            ++census.lfb_pixels_pipeline;
            if(!backend_)continue;
            DrawState s;
            if(!fill_draw_state(s))continue;
            s.target=target;s.tex_present=0;
            if(!lfb_raw_.empty())flush_lfb();
            if(!lfb_pipe_.empty()&&(std::memcmp(&s,&lfb_pipe_state_,offsetof(DrawState,tex))!=0||lfb_pipe_mode_!=lfbmode))flush_lfb();
            lfb_pipe_state_=s;lfb_pipe_mode_=lfbmode;lfb_pipe_.push_back(p);
        }
    }
}

void VoodooState::flush_lfb() {
    if(!lfb_raw_.empty()) {
        if(backend_)backend_->lfb_raw(lfb_raw_target_,lfb_raw_fbzmode_,lfb_raw_.data(),lfb_raw_.size());
        lfb_raw_.clear();
    }
    if(!lfb_pipe_.empty()) {
        if(backend_) {
            if(!fog_sent_){backend_->set_fog_table(fogblend_,fogdelta_);fog_sent_=true;}
            backend_->lfb_pipeline(lfb_pipe_state_,lfb_pipe_mode_,lfb_pipe_.data(),lfb_pipe_.size());
        }
        lfb_pipe_.clear();
    }
}

std::string Census::json() const {
    std::ostringstream o;
    auto map32=[&](const char* name,const CountMap<uint32_t>& m) {
        o<<"\""<<name<<"\":{";bool first=true;
        for(const auto& [k,v]:m){o<<(first?"":",")<<"\""<<k<<"\":"<<v;first=false;}
        o<<"},\n";
    };
    auto map64=[&](const char* name,const CountMap<uint64_t>& m) {
        o<<"\""<<name<<"\":{";bool first=true;
        for(const auto& [k,v]:m){o<<(first?"":",")<<"\""<<k<<"\":"<<v;first=false;}
        o<<"},\n";
    };
    o<<"{\n";
#define SCALAR(n) o<<"\""#n"\":"<<n<<",\n";
    SCALAR(triangles) SCALAR(culled) SCALAR(setup_triangles) SCALAR(register_triangles) SCALAR(null_target) SCALAR(degenerate)
    SCALAR(fastfills) SCALAR(lfb_words) SCALAR(lfb_pixels_raw) SCALAR(lfb_pixels_pipeline) SCALAR(lfb_reads)
    SCALAR(texture_words_ignored) SCALAR(fbraw_words) SCALAR(swaps) SCALAR(frames) SCALAR(resets)
    SCALAR(texture_lookups) SCALAR(texture_hashes) SCALAR(distinct_textures) SCALAR(palette_writes) SCALAR(ncc_writes) SCALAR(fog_writes)
    SCALAR(tex_used_by_color_path) SCALAR(tex_unused_by_color_path) SCALAR(depth_bias_draws) SCALAR(subpixel_adjust_draws) SCALAR(stale_iterator_draws)
#undef SCALAR
    o<<"\"texture_words\":["<<texture_words[0]<<","<<texture_words[1]<<"],\n";
    map32("fbzmode",fbzmode);map32("fbzcp",fbzcp);map32("alphamode",alphamode);map32("fogmode",fogmode);
    map32("setup_mode",setup_mode);map32("stipple",stipple);map32("chromakey",chromakey);map32("chromarange",chromarange);
    map32("alpha_ref",alpha_ref);map32("zacolor_bias",zacolor);map32("fogcolor",fogcolor_count);
    map32("texmode0",texmode[0]);map32("texmode1",texmode[1]);map32("tlod0",tlod[0]);map32("tlod1",tlod[1]);
    map32("tdetail0",tdetail[0]);map32("tdetail1",tdetail[1]);map32("tex_format0",tex_format[0]);map32("tex_format1",tex_format[1]);
    map32("tex_size0",tex_size[0]);map32("tex_size1",tex_size[1]);map32("trex_init1_0",trex_init1[0]);map32("trex_init1_1",trex_init1[1]);
    map32("fastfill_fbzmode",fastfill_fbzmode);map32("lfb_mode",lfb_mode);map32("lfb_fbzmode",lfb_fbzmode);map32("swap_command",swap_command);
    o<<"\"register_handler\":{";
    {bool first=true;for(unsigned k=0;k<std::size(register_handler);++k){const uint64_t v=register_handler[k];if(!v)continue;o<<(first?"":",")<<"\""<<handler_names[k]<<"\":"<<v;first=false;}}
    o<<"},\n";
    map64("clip",clip);map64("layouts",layouts);
    o<<"\"combos\":[\n";
    bool first=true;
    for(const auto& [c,n]:combos) {
        o<<(first?"":",\n")<<"["<<c.fbzmode<<","<<c.fbzcp<<","<<c.alphamode<<","<<c.fogmode<<","<<c.texmode0<<","<<c.texmode1<<","<<c.tlod0<<","<<c.tlod1<<","<<c.tex_present<<","<<n<<"]";
        first=false;
    }
    o<<"\n]}\n";
    return o.str();
}
}
