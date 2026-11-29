#pragma once
// SHA-256 for the castle checkpoint, the game program and the sound ROM checks (runtime/native_boot.cpp).
// x86-64 builds use the SHA extensions (SHA-NI) when the CPU has them; GDL_SHA256_PORTABLE=1 forces the portable rounds.
// Header-only so tests/sha256_tests.cpp can compare both paths without the rest of the runtime.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#if defined(__x86_64__)&&(defined(__clang__)||defined(__GNUC__))
#define GDL_SHA256_NI 1
#include <cpuid.h>
#include <immintrin.h>
#else
#define GDL_SHA256_NI 0
#endif
namespace gdl::sha256_fast {
#if GDL_SHA256_NI
// SHA-NI SHA-256 (Intel SHA extensions): the castle checkpoint (24 MB) is hashed when it is written and on every
// warm start. Same digest as the portable rounds below (tests/sha256_tests.cpp; GDL_SHA256_PORTABLE=1 forces those).
inline bool ni_available(){
    static const bool on=[]{
        const char *v=std::getenv("GDL_SHA256_PORTABLE");if(v&&*v&&std::string(v)!="0")return false;
        unsigned a=0,b=0,c=0,d=0;
        if(!__get_cpuid(1,&a,&b,&c,&d)||!(c&(1u<<9))||!(c&(1u<<19)))return false;   // SSSE3, SSE4.1
        return __get_cpuid_count(7,0,&a,&b,&c,&d)&&(b&(1u<<29));                     // SHA
    }();
    return on;
}
__attribute__((target("sha,sse4.1,ssse3")))
inline void ni_blocks(uint32_t *h,const uint8_t *p,size_t count){
    alignas(16) static constexpr uint32_t k[64]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    const __m128i mask=_mm_set_epi64x(0x0c0d0e0f08090a0bll,0x0405060700010203ll);
    __m128i tmp=_mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h)),0xB1);     // CDAB
    __m128i s1=_mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h+4)),0x1B);    // EFGH
    __m128i s0=_mm_alignr_epi8(tmp,s1,8);                                                         // ABEF
    s1=_mm_blend_epi16(s1,tmp,0xF0);                                                              // CDGH
    for(;count--;p+=64){
        const __m128i abef=s0,cdgh=s1;
        __m128i m[4];
        for(int i=0;i<4;++i)m[i]=_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p+16*i)),mask);
        for(int g=0;g<16;++g){
            // Message schedule: W[4g..4g+3]=msg2(msg1(W-16,W-12)+W-7,W-4) for g>=4.
            if(g>=4)m[g&3]=_mm_sha256msg2_epu32(_mm_add_epi32(_mm_sha256msg1_epu32(m[g&3],m[(g+1)&3]),_mm_alignr_epi8(m[(g+3)&3],m[(g+2)&3],4)),m[(g+3)&3]);
            __m128i w=_mm_add_epi32(m[g&3],_mm_load_si128(reinterpret_cast<const __m128i*>(k+4*g)));
            s1=_mm_sha256rnds2_epu32(s1,s0,w);
            w=_mm_shuffle_epi32(w,0x0E);
            s0=_mm_sha256rnds2_epu32(s0,s1,w);
        }
        s0=_mm_add_epi32(s0,abef);s1=_mm_add_epi32(s1,cdgh);
    }
    tmp=_mm_shuffle_epi32(s0,0x1B);                                                               // FEBA
    s1=_mm_shuffle_epi32(s1,0xB1);                                                                // DCHG
    _mm_storeu_si128(reinterpret_cast<__m128i*>(h),_mm_blend_epi16(tmp,s1,0xF0));                 // DCBA
    _mm_storeu_si128(reinterpret_cast<__m128i*>(h+4),_mm_alignr_epi8(s1,tmp,8));                  // HGFE
}
#endif
inline std::string hex(const uint8_t *data,size_t size){
    static constexpr uint32_t k[64]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    // The whole blocks straight from `data` (the castle checkpoint is 24 MB: no copy), then the padded tail.
    const size_t whole=size&~size_t(63);
    uint8_t tail[128]={};const size_t rest=size-whole;
    if(rest)std::memcpy(tail,data+whole,rest);
    tail[rest]=0x80;
    const size_t tail_bytes=rest<56?64:128;
    for(int i=0;i<8;++i)tail[tail_bytes-1-i]=uint8_t((uint64_t(size)*8)>>(8*i));
#if GDL_SHA256_NI
    if(ni_available()){
        ni_blocks(h,data,whole/64);ni_blocks(h,tail,tail_bytes/64);
        static constexpr char digits[]="0123456789abcdef";std::string text;
        for(uint32_t word:h)for(int shift=28;shift>=0;shift-=4)text.push_back(digits[(word>>shift)&15]);
        return text;
    }
#endif
    auto rotr=[](uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));};
    for(size_t block=0;block<whole+tail_bytes;block+=64){
        const uint8_t *base=block<whole?data+block:tail+(block-whole);
        uint32_t w[64];
        for(unsigned i=0;i<16;++i){const uint8_t *p=base+4*i;w[i]=(uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];}
        for(unsigned i=16;i<64;++i){
            const uint32_t s0=rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>3),s1=rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>10);
            w[i]=w[i-16]+s0+w[i-7]+s1;
        }
        uint32_t v[8];std::memcpy(v,h,sizeof(v));
        for(unsigned i=0;i<64;++i){
            const uint32_t s1=rotr(v[4],6)^rotr(v[4],11)^rotr(v[4],25),ch=(v[4]&v[5])^(~v[4]&v[6]);
            const uint32_t t1=v[7]+s1+ch+k[i]+w[i];
            const uint32_t s0=rotr(v[0],2)^rotr(v[0],13)^rotr(v[0],22),maj=(v[0]&v[1])^(v[0]&v[2])^(v[1]&v[2]);
            const uint32_t t2=s0+maj;
            v[7]=v[6];v[6]=v[5];v[5]=v[4];v[4]=v[3]+t1;v[3]=v[2];v[2]=v[1];v[1]=v[0];v[0]=t1+t2;
        }
        for(unsigned i=0;i<8;++i)h[i]+=v[i];
    }
    static constexpr char digits[]="0123456789abcdef";
    std::string text;
    for(uint32_t word:h)for(int shift=28;shift>=0;shift-=4)text.push_back(digits[(word>>shift)&15]);
    return text;
}
}
