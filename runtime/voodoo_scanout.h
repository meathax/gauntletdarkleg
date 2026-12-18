// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <cstdint>

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__clang__) || defined(__GNUC__))
#include <immintrin.h>
#define GDL_SCANOUT_AVX2 1

namespace gdl::scanout {
// RGB565 -> RGBA. Each 128-bit lane looks up 16 channel values at once.
// Bit 4 selects the second table and green's bit 5 selects the upper pair.
__attribute__((target("avx2"))) inline __m256i table(const uint8_t* data) {
    return _mm256_broadcastsi128_si256(_mm_loadu_si128(reinterpret_cast<const __m128i*>(data)));
}
__attribute__((target("avx2"))) inline __m256i lookup32(__m256i i,const uint8_t* values) {
    return _mm256_blendv_epi8(_mm256_shuffle_epi8(table(values),i),
                              _mm256_shuffle_epi8(table(values+16),i),_mm256_slli_epi16(i,3));
}
__attribute__((target("avx2"))) inline void store16(uint32_t* dst,__m256i rg,__m256i ba) {
    const auto a=_mm256_unpacklo_epi16(rg,ba),b=_mm256_unpackhi_epi16(rg,ba);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst),_mm256_permute2x128_si256(a,b,0x20));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst+8),_mm256_permute2x128_si256(a,b,0x31));
}
__attribute__((target("avx2"))) inline void convert(uint32_t* dst,const uint8_t* src,uint32_t width,
        const uint8_t* red,const uint8_t* green,const uint8_t* blue) {
    uint32_t x=0;
    const auto alpha=_mm256_set1_epi8(-1);

    // A shared upper byte fixes red and reduces green to one shuffle table.
    // Reject mixed rows cheaply before checking the complete vector prefix.
    if(width>=128 && src[1]==src[(width/2)*2+1] && src[1]==src[2*width-1]) {
        const unsigned hi=src[1];
        const auto upper=_mm256_set1_epi16(static_cast<short>(hi<<8));
        __m256i diff=_mm256_setzero_si256();
        for(;width-x>=16;x+=16) {
            const auto p=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(src+2*x));
            diff=_mm256_or_si256(diff,_mm256_xor_si256(p,upper));
        }
        x=0;
        if(_mm256_testz_si256(diff,_mm256_set1_epi16(-256))) {
            const auto r=_mm256_set1_epi8(red[hi>>3]);
            const auto gt=table(green+(hi&6)*8);
            for(;width-x>=32;x+=32) {
                const auto a=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(src+2*x));
                const auto b=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(src+2*x+32));
                const auto lo=_mm256_packus_epi16(_mm256_xor_si256(a,upper),_mm256_xor_si256(b,upper));
                const auto bl=lookup32(_mm256_and_si256(lo,_mm256_set1_epi8(31)),blue);
                const auto gi=_mm256_packus_epi16(
                    _mm256_and_si256(_mm256_srli_epi16(a,5),_mm256_set1_epi16(15)),
                    _mm256_and_si256(_mm256_srli_epi16(b,5),_mm256_set1_epi16(15)));
                const auto g=_mm256_shuffle_epi8(gt,gi);
                store16(dst+x,_mm256_unpacklo_epi8(r,g),_mm256_unpacklo_epi8(bl,alpha));
                store16(dst+x+16,_mm256_unpackhi_epi8(r,g),_mm256_unpackhi_epi8(bl,alpha));
            }
        }
    }
    for(;width-x>=32;x+=32) {
        const auto a=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(src+2*x));
        const auto b=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(src+2*x+32));
        const auto ri=_mm256_packus_epi16(_mm256_srli_epi16(a,11),_mm256_srli_epi16(b,11));
        const auto gi=_mm256_packus_epi16(_mm256_and_si256(_mm256_srli_epi16(a,5),_mm256_set1_epi16(63)),
                                          _mm256_and_si256(_mm256_srli_epi16(b,5),_mm256_set1_epi16(63)));
        const auto bi=_mm256_packus_epi16(_mm256_and_si256(a,_mm256_set1_epi16(31)),
                                          _mm256_and_si256(b,_mm256_set1_epi16(31)));
        const auto r=lookup32(ri,red),bl=lookup32(bi,blue);
        const auto g=_mm256_blendv_epi8(lookup32(gi,green),lookup32(gi,green+32),_mm256_slli_epi16(gi,2));
        store16(dst+x,_mm256_unpacklo_epi8(r,g),_mm256_unpacklo_epi8(bl,alpha));
        store16(dst+x+16,_mm256_unpackhi_epi8(r,g),_mm256_unpackhi_epi8(bl,alpha));
    }
    for(;x<width;++x) {
        const unsigned p=src[2*x]|(unsigned(src[2*x+1])<<8);
        dst[x]=red[p>>11]|(unsigned(green[(p>>5)&63])<<8)|(unsigned(blue[p&31])<<16)|0xff000000u;
    }
}
} // namespace gdl::scanout
#else
#define GDL_SCANOUT_AVX2 0
#endif
