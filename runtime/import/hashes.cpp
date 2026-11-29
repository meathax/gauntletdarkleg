#include "hashes.h"
#include <cstdlib>
#include <cstring>
#if defined(__x86_64__)&&(defined(__clang__)||defined(__GNUC__))
#define GDL_SHA1_NI 1
#include <cpuid.h>
#include <immintrin.h>
#else
#define GDL_SHA1_NI 0
#endif
namespace gdl::import {
namespace {
uint32_t rol(uint32_t x,unsigned n){return (x<<n)|(x>>(32-n));}
uint32_t ror(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
uint32_t be32(const uint8_t *p){return (uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];}
template<class Hash> void feed(Hash h,uint8_t *buffer,size_t &used,uint64_t &bytes,const void *data,size_t size){
    const uint8_t *p=static_cast<const uint8_t*>(data);bytes+=size;
    if(used){const size_t take=size<64-used?size:64-used;std::memcpy(buffer+used,p,take);used+=take;p+=take;size-=take;if(used==64){h(buffer);used=0;}}
    while(size>=64){h(p);p+=64;size-=64;}
    if(size){std::memcpy(buffer,p,size);used=size;}
}
std::string to_hex(const uint32_t *words,unsigned count){
    static constexpr char digits[]="0123456789abcdef";std::string text;
    for(unsigned i=0;i<count;++i)for(int s=28;s>=0;s-=4)text.push_back(digits[(words[i]>>s)&15]);
    return text;
}
}
namespace {
void sha1_portable(uint32_t *h,const uint8_t *p,size_t count){
    for(;count--;p+=64){
        uint32_t w[80];
        for(unsigned i=0;i<16;++i)w[i]=be32(p+4*i);
        for(unsigned i=16;i<80;++i)w[i]=rol(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4];
        for(unsigned i=0;i<80;++i){
            uint32_t f,k;
            if(i<20){f=(b&c)|(~b&d);k=0x5A827999u;}else if(i<40){f=b^c^d;k=0x6ED9EBA1u;}
            else if(i<60){f=(b&c)|(b&d)|(c&d);k=0x8F1BBCDCu;}else{f=b^c^d;k=0xCA62C1D6u;}
            const uint32_t t=rol(a,5)+f+e+k+w[i];e=d;d=c;c=rol(b,30);b=a;a=t;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;
    }
}
#if GDL_SHA1_NI
// SHA-NI (Intel SHA extensions): the 3.2 GB disk image check is SHA-1 bound in the first-boot import.
// Message schedule W[16..79] per four-round group g: M[g]=sha1msg2(sha1msg1(M[g-4],M[g-3])^M[g-2],M[g-1]).
__attribute__((target("sha,sse4.1,ssse3")))
void sha1_ni(uint32_t *h,const uint8_t *p,size_t count){
    const __m128i mask=_mm_set_epi64x(0x0001020304050607ll,0x08090a0b0c0d0e0fll);
    __m128i abcd=_mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h)),0x1B);
    __m128i e0=_mm_set_epi32(int(h[4]),0,0,0);
    for(;count--;p+=64){
        const __m128i abcd_save=abcd,e_save=e0;
        __m128i m[4];
        for(int i=0;i<4;++i)m[i]=_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p+16*i)),mask);
        __m128i prev=abcd;
        abcd=_mm_sha1rnds4_epu32(abcd,_mm_add_epi32(e0,m[0]),0);
#define GDL_SHA1_GROUP(g) { \
            if((g)>=4)m[(g)&3]=_mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(m[(g)&3],m[((g)+1)&3]),m[((g)+2)&3]),m[((g)+3)&3]); \
            const __m128i e=_mm_sha1nexte_epu32(prev,m[(g)&3]);prev=abcd;abcd=_mm_sha1rnds4_epu32(abcd,e,(g)/5); }
        GDL_SHA1_GROUP(1) GDL_SHA1_GROUP(2) GDL_SHA1_GROUP(3) GDL_SHA1_GROUP(4) GDL_SHA1_GROUP(5) GDL_SHA1_GROUP(6)
        GDL_SHA1_GROUP(7) GDL_SHA1_GROUP(8) GDL_SHA1_GROUP(9) GDL_SHA1_GROUP(10) GDL_SHA1_GROUP(11) GDL_SHA1_GROUP(12)
        GDL_SHA1_GROUP(13) GDL_SHA1_GROUP(14) GDL_SHA1_GROUP(15) GDL_SHA1_GROUP(16) GDL_SHA1_GROUP(17) GDL_SHA1_GROUP(18)
        GDL_SHA1_GROUP(19)
#undef GDL_SHA1_GROUP
        e0=_mm_sha1nexte_epu32(prev,e_save);
        abcd=_mm_add_epi32(abcd,abcd_save);
    }
    _mm_storeu_si128(reinterpret_cast<__m128i*>(h),_mm_shuffle_epi32(abcd,0x1B));
    h[4]=uint32_t(_mm_extract_epi32(e0,3));
}
bool cpu_has_sha(){
    unsigned a=0,b=0,c=0,d=0;
    if(!__get_cpuid(1,&a,&b,&c,&d)||!(c&(1u<<9))||!(c&(1u<<19)))return false;   // SSSE3, SSE4.1
    if(!__get_cpuid_count(7,0,&a,&b,&c,&d))return false;
    return (b&(1u<<29))!=0;                                                     // SHA
}
#endif
bool use_sha_ni(){
#if GDL_SHA1_NI
    static const bool on=[]{const char *v=std::getenv("GDL_SHA1_PORTABLE");return !(v&&*v&&std::string(v)!="0")&&cpu_has_sha();}();
    return on;
#else
    return false;
#endif
}
}
Sha1::Sha1():h_{0x67452301u,0xEFCDAB89u,0x98BADCFEu,0x10325476u,0xC3D2E1F0u}{}
bool Sha1::hardware(){return use_sha_ni();}
void Sha1::blocks(const uint8_t *p,size_t count){
#if GDL_SHA1_NI
    if(use_sha_ni()){sha1_ni(h_,p,count);return;}
#endif
    sha1_portable(h_,p,count);
}
void Sha1::update(const void *data,size_t size){
    const uint8_t *p=static_cast<const uint8_t*>(data);bytes_+=size;
    if(used_){const size_t take=size<64-used_?size:64-used_;std::memcpy(buffer_+used_,p,take);used_+=take;p+=take;size-=take;if(used_==64){blocks(buffer_,1);used_=0;}}
    if(size>=64){blocks(p,size/64);p+=size&~size_t(63);size&=63;}
    if(size){std::memcpy(buffer_,p,size);used_=size;}
}
std::string Sha1::hex(){
    const uint64_t bits=bytes_*8;uint8_t pad=0x80;update(&pad,1);pad=0;
    while(used_!=56)update(&pad,1);
    uint8_t length[8];for(int i=0;i<8;++i)length[i]=uint8_t(bits>>(56-8*i));update(length,8);
    return to_hex(h_,5);
}
static constexpr uint32_t k256[64]={
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
Sha256::Sha256():h_{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}{}
void Sha256::block(const uint8_t *p){
    uint32_t w[64];
    for(unsigned i=0;i<16;++i)w[i]=be32(p+4*i);
    for(unsigned i=16;i<64;++i){const uint32_t s0=ror(w[i-15],7)^ror(w[i-15],18)^(w[i-15]>>3),s1=ror(w[i-2],17)^ror(w[i-2],19)^(w[i-2]>>10);w[i]=w[i-16]+s0+w[i-7]+s1;}
    uint32_t v[8];std::memcpy(v,h_,sizeof(v));
    for(unsigned i=0;i<64;++i){
        const uint32_t s1=ror(v[4],6)^ror(v[4],11)^ror(v[4],25),ch=(v[4]&v[5])^(~v[4]&v[6]),t1=v[7]+s1+ch+k256[i]+w[i];
        const uint32_t s0=ror(v[0],2)^ror(v[0],13)^ror(v[0],22),maj=(v[0]&v[1])^(v[0]&v[2])^(v[1]&v[2]),t2=s0+maj;
        v[7]=v[6];v[6]=v[5];v[5]=v[4];v[4]=v[3]+t1;v[3]=v[2];v[2]=v[1];v[1]=v[0];v[0]=t1+t2;
    }
    for(unsigned i=0;i<8;++i)h_[i]+=v[i];
}
void Sha256::update(const void *data,size_t size){feed([this](const uint8_t *p){block(p);},buffer_,used_,bytes_,data,size);}
std::string Sha256::hex(){
    const uint64_t bits=bytes_*8;uint8_t pad=0x80;update(&pad,1);pad=0;
    while(used_!=56)update(&pad,1);
    uint8_t length[8];for(int i=0;i<8;++i)length[i]=uint8_t(bits>>(56-8*i));update(length,8);
    return to_hex(h_,8);
}
uint32_t crc32(const void *data,size_t size,uint32_t crc){
    // Function-local static initialisation is thread-safe; the former unguarded
    // "ready" flag raced when two import checks hashed at once.
    struct Table {uint32_t v[256];Table(){for(uint32_t i=0;i<256;++i){uint32_t c=i;for(int k=0;k<8;++k)c=c&1?0xEDB88320u^(c>>1):c>>1;v[i]=c;}}};
    static const Table table;
    const uint8_t *p=static_cast<const uint8_t*>(data);crc=~crc;
    while(size--)crc=table.v[(crc^*p++)&0xFF]^(crc>>8);
    return ~crc;
}
}
