// GDL synchronous raster-service compatibility layer with bounded parallel flushes.
// This supplies host containers/callbacks only. It does not emulate MAME time,
// device lifecycle, PCI status, FIFO completion, or save-state serialization.
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
#include "palette.h"
#include "work_queue.h"
#include "anisotropic.h"

using u8=uint8_t; using u16=uint16_t; using u32=uint32_t; using u64=uint64_t;
using s8=int8_t; using s16=int16_t; using s32=int32_t; using s64=int64_t;
using offs_t=u32;
#if defined(__clang__) || defined(__GNUC__)
#define ATTR_FORCE_INLINE __attribute__((always_inline))
#else
#define ATTR_FORCE_INLINE
#endif
#define UNEXPECTED(x) (x)
#define EXPECTED(x) (x)
#define NAME(x) x, #x
#define FUNC(x) &x
#define COMBINE_DATA(p) (*(p) = (*(p) & ~mem_mask) | (data & mem_mask))
#define ACCESSING_BITS_0_15 ((mem_mask & 0x0000ffffu)!=0)
#define ACCESSING_BITS_16_31 ((mem_mask & 0xffff0000u)!=0)
template<class T> constexpr auto BIT(T value, unsigned shift, unsigned count=1) {
    using U=std::make_unsigned_t<T>;
    return U(U(value)>>shift) & (count==sizeof(U)*8 ? ~U(0) : U((U(1)<<count)-1));
}
namespace util {
template<class T> constexpr auto sext(T value, unsigned bits) {
    using U=std::make_unsigned_t<T>; using S=std::make_signed_t<T>;
    const U sign=U(1)<<(bits-1), mask=bits==8*sizeof(T)?~U(0):((U(1)<<bits)-1);
    return std::bit_cast<S>(U(((U(value)&mask)^sign)-sign));
}
}
inline u32 rotl_32(u32 value, unsigned count) { return std::rotl(value,int(count)); }
inline u32 rotr_32(u32 value, unsigned count) { return std::rotr(value,int(count)); }
inline u32 swapendian_int32(u32 value) { return __builtin_bswap32(value); }
inline std::string string_format(const char* text){return text;}
template<class... A> std::string string_format(const char* format,A... args) {
    int size=std::snprintf(nullptr,0,format,args...);
    if(size<0) throw std::runtime_error("Voodoo diagnostic formatting failed");
    std::string result(size,'\0');std::snprintf(result.data(),result.size()+1,format,args...);return result;
}
inline void osd_printf_info(const char* text){std::fputs(text,stderr);}
template<class... A> void osd_printf_info(const char* format,A... args) { std::fprintf(stderr,format,args...); }
template<class... A> void logerror(const char* format,A... args){osd_printf_info(format,args...);}
template<class... A> [[noreturn]] void fatalerror(const char* format,A... args) { throw std::runtime_error(string_format(format,args...)); }

class rectangle {
    int l_,r_,t_,b_;
public:
    constexpr rectangle(int l,int r,int t,int b):l_(l),r_(r),t_(t),b_(b){}
    constexpr int left() const{return l_;} constexpr int right() const{return r_;}
    constexpr int top() const{return t_;} constexpr int bottom() const{return b_;}
};
template<class Signature> class delegate;
template<class R,class... A> class delegate<R(A...)> {
    std::function<R(A...)> fn_;
public:
    delegate()=default;
    template<class T> delegate(R(T::*method)(A...),T* object):fn_([=](A... a)->R{return (object->*method)(a...);}){}
    R operator()(A... a) const{return fn_(a...);}
};
using save_prepost_delegate=delegate<void()>;
class gdl_raster_save_callbacks {
    std::vector<save_prepost_delegate> callbacks_;
public:
    void register_presave(save_prepost_delegate callback){callbacks_.push_back(std::move(callback));}
    void synchronize(){for(auto& callback:callbacks_)callback();}
};
// Compatibility spelling used only by the upstream poly_manager constructor.
class running_machine {
    gdl_raster_save_callbacks callbacks_;
public: gdl_raster_save_callbacks& save(){return callbacks_;}
};
using osd_ticks_t=u64;
using osd_work_queue=gdl::graphics::raster_work::Queue;
constexpr int WORK_MAX_THREADS=gdl::graphics::raster_work::max_threads;
constexpr int WORK_QUEUE_FLAG_MULTI=1, WORK_QUEUE_FLAG_HIGH_FREQ=2, WORK_ITEM_FLAG_AUTO_RELEASE=1;
// Jobs remain deferred until wait. The wait returns only after all workers
// finish, preserving the existing device and host-memory ownership boundary.
inline osd_work_queue* osd_work_queue_alloc(int){return gdl::graphics::raster_work::create();}
inline void osd_work_queue_free(osd_work_queue* q){gdl::graphics::raster_work::destroy(q);}
inline void osd_work_queue_wait(osd_work_queue* q,osd_ticks_t){gdl::graphics::raster_work::wait(q);}
inline void osd_work_item_queue_multiple(osd_work_queue* q,void*(*fn)(void*,int),u32 count,void* base,size_t stride,int){gdl::graphics::raster_work::enqueue(q,fn,count,base,stride);}
inline osd_ticks_t osd_ticks_per_second(){return 1;}
