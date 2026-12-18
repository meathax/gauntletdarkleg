#pragma once
// Four-lane float helpers for the hero solver (GCC/Clang vector extensions: SSE2, AVX2 and NEON builds alike).
// Every kernel built on them evaluates the scalar expression per lane, in the scalar order, so results stay bit-identical
// across instruction sets and to the scalar form.
#include <cmath>
#include <cstdint>
#include <cstring>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace gdl::hero {
typedef float F4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));
inline F4 splat(float x){return F4{x,x,x,x};}
inline F4 load4(const float* p){F4 v;std::memcpy(&v,p,16);return v;}
inline void store4(float* p,F4 v){std::memcpy(p,&v,16);}
inline F4 sqrt4(F4 v){
#if defined(__SSE2__)
    return (F4)_mm_sqrt_ps((__m128)v);
#elif defined(__aarch64__)
    return (F4)vsqrtq_f32((float32x4_t)v);
#else
    for(int i=0;i<4;++i)v[i]=std::sqrt(v[i]);
    return v;
#endif
}
// Lanes of a where the mask is set, else of b.
inline F4 select4(I4 mask,F4 a,F4 b){return (F4)((mask&(I4)a)|(~mask&(I4)b));}
// std::max(a,b) and std::min(a,b) per lane, including which operand wins a tie.
inline F4 max4(F4 a,F4 b){return select4((I4)(a<b),b,a);}
inline F4 min4(F4 a,F4 b){return select4((I4)(b<a),b,a);}
inline F4 clamp4(F4 v,float lo,float hi){
    const F4 l=splat(lo),h=splat(hi);
    return select4((I4)(v<l),l,select4((I4)(h<v),h,v));
}
inline bool any4(I4 mask){
#if defined(__SSE2__)
    return _mm_movemask_ps((__m128)mask)!=0;
#else
    uint64_t w[2];std::memcpy(w,&mask,16);
    return (w[0]|w[1])!=0;
#endif
}
inline void transpose4(F4& a,F4& b,F4& c,F4& d){
    const F4 t0=__builtin_shufflevector(a,b,0,4,1,5),t1=__builtin_shufflevector(a,b,2,6,3,7);
    const F4 t2=__builtin_shufflevector(c,d,0,4,1,5),t3=__builtin_shufflevector(c,d,2,6,3,7);
    a=__builtin_shufflevector(t0,t2,0,1,4,5);b=__builtin_shufflevector(t0,t2,2,3,6,7);
    c=__builtin_shufflevector(t1,t3,0,1,4,5);d=__builtin_shufflevector(t1,t3,2,3,6,7);
}
} // namespace gdl::hero
