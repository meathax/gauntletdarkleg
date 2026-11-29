#ifndef GDL_HOST_FP_ENVIRONMENT_H
#define GDL_HOST_FP_ENVIRONMENT_H

#include <cfenv>
#include <cstdint>

// The native x86-64 build uses SSE arithmetic, but C runtime functions may
// also leave x87 flags. Observe both banks. Other targets retain the C API.
#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
#include <xmmintrin.h>
#define GDL_NATIVE_X64_FP_ENVIRONMENT 1
#else
#define GDL_NATIVE_X64_FP_ENVIRONMENT 0
#endif

namespace gdl::host_fp {
struct Exceptions {
    unsigned bits;
#if GDL_NATIVE_X64_FP_ENVIRONMENT
    uint32_t mxcsr;
    uint16_t x87_status;
#endif
};

inline Exceptions capture() noexcept {
#if GDL_NATIVE_X64_FP_ENVIRONMENT
    const uint32_t mxcsr=_mm_getcsr();
    uint16_t x87;
    __asm__ __volatile__("fnstsw %0" : "=a"(x87) : : "memory");
    const uint32_t status=mxcsr|x87;
    // Hardware IE,ZE,OE,UE,PE (0x3d) map to guest V,Z,O,U,I.
    // Windows FE_* values are NOT the raw hardware bit positions.
    const unsigned bits=((status&0x01u)<<4)|((status&0x04u)<<1)|
                        ((status&0x08u)>>1)|((status&0x10u)>>3)|
                        ((status&0x20u)>>5);
    return {bits,mxcsr,x87};
#else
    const int flags=std::fetestexcept(FE_ALL_EXCEPT);
    unsigned bits=0;
    if(flags&FE_INEXACT)bits|=1;
    if(flags&FE_UNDERFLOW)bits|=2;
    if(flags&FE_OVERFLOW)bits|=4;
    if(flags&FE_DIVBYZERO)bits|=8;
    if(flags&FE_INVALID)bits|=16;
    return {bits};
#endif
}

// Only use a captured environment while no intervening operation can change
// host FP state. gdl_fp_end performs integer FCSR updates before this call;
// an enabled guest exception throws before the clear, as on the scalar path.
inline void clear(const Exceptions &state) noexcept {
#if GDL_NATIVE_X64_FP_ENVIRONMENT
    // Keep the exact CRT behavior for x87 exception, stack-fault, summary or
    // busy state. FNCLEX would also erase denormal/auxiliary flags, which are
    // outside FE_ALL_EXCEPT on this toolchain and must remain untouched.
    if(state.x87_status&0x80ffu) {
        std::feclearexcept(FE_ALL_EXCEPT);
    } else if(state.mxcsr&0x3du) {
        // Preserve DE, rounding, all masks, DAZ, FTZ and every other bit.
        _mm_setcsr(state.mxcsr&~uint32_t(0x3d));
    }
#else
    (void)state;
    std::feclearexcept(FE_ALL_EXCEPT);
#endif
}

inline void clear() noexcept { clear(capture()); }

// std::fesetround with the exact effect of this toolchain's CRT (mingw-w64,
// __mingw_setfp path), without its generic encode/decode (about 80 ns per call;
// the game writes FCR31 often). Measured rule (tools/perf/fenv_equivalence.cpp,
// 200,000 random x87/SSE states, 0 differences, 2026-11-18):
//  - x87 control word: rounding control = mode; precision control 01 (reserved)
//    becomes 11; every other bit kept. x87 status word untouched.
//  - MXCSR: unchanged when its rounding control already equals mode; otherwise
//    rounding control = mode and the six exception flags (0x3f) are cleared.
// `mode` must be one of FE_TONEAREST/FE_DOWNWARD/FE_UPWARD/FE_TOWARDZERO.
inline void set_rounding(int mode) noexcept {
#if GDL_NATIVE_X64_FP_ENVIRONMENT && defined(__MINGW32__) && FE_TOWARDZERO==0x300 && FE_UPWARD==0x200 && FE_DOWNWARD==0x100 && FE_TONEAREST==0
    uint16_t cw;
    __asm__ __volatile__("fnstcw %0" : "=m"(cw));
    uint16_t pc=uint16_t(cw&0x300u);
    if(pc==0x100u)pc=0x300u;
    const uint16_t next=uint16_t((cw&~0xf00u)|pc|(unsigned(mode)<<2));
    if(next!=cw)__asm__ __volatile__("fldcw %0" : : "m"(next));
    const uint32_t mxcsr=_mm_getcsr(),want=uint32_t(mode)<<5;
    if((mxcsr&0x6000u)!=want)_mm_setcsr((mxcsr&~0x603fu)|want);
#else
    std::fesetround(mode);
#endif
}
} // namespace gdl::host_fp

#endif
