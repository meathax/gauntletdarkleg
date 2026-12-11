// SPDX-License-Identifier: BSD-3-Clause
// Defined equivalents of the pinned x86-64 MAME setup conversions and wrapping
// subpixel arithmetic. See docs/voodoo_setup_degenerate.md and its binary fixture.
#pragma once
#include <bit>
#include <cfenv>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <type_traits>
#if defined(_WIN32) && (defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1))
#include <xmmintrin.h>
#define GDL_VOODOO_HAS_MXCSR_ENV 1
#else
#define GDL_VOODOO_HAS_MXCSR_ENV 0
#endif
// Inline save/restore of the exact CRT effect (x86-64 MinGW only; tools/perf/fenv_equivalence.cpp).
#if GDL_VOODOO_HAS_MXCSR_ENV && defined(__MINGW32__) && defined(__x86_64__) && !defined(GDL_VOODOO_CRT_ENV)
#define GDL_VOODOO_FAST_ENV 1
#else
#define GDL_VOODOO_FAST_ENV 0
#endif
// Inline save/restore of the exact glibc x86-64 effect (fegetenv, fesetenv(FE_DFL_ENV), fesetenv(saved));
// checked bit for bit (MXCSR, x87 control word, x87 status bits 0-13) by tools/perf/fenv_equivalence_glibc.cpp.
// The glibc sequence (fnstenv/fldenv three times) cost about 330 ns per scope on Linux, measured 2026-12-11.
#if !GDL_VOODOO_FAST_ENV && defined(__linux__) && defined(__GLIBC__) && defined(__x86_64__) && \
    !defined(GDL_VOODOO_CRT_ENV)
#include <xmmintrin.h>
#define GDL_VOODOO_GLIBC_FAST_ENV 1
#else
#define GDL_VOODOO_GLIBC_FAST_ENV 0
#endif

namespace gdl::graphics::setup_math {
// The guest CPU installs its FCSR rounding mode on the simulation thread. The
// Voodoo is a separate device: pinned MAME -nodrc keeps its arithmetic in the
// default host environment. Scope every setup/render/flush entry, including
// queued pixel work, and restore the full CPU environment on every exit.
class ScopedDeviceEnvironment {
public:
    ScopedDeviceEnvironment() {
        if (depth_) { ++depth_; return; }
#if GDL_VOODOO_GLIBC_FAST_ENV
        // glibc FE_DFL_ENV: x87 control word gets every exception mask, round to nearest and extended
        // precision (other bits kept); the x87 exception flags are cleared (rest of the status word
        // kept); MXCSR becomes exactly 0x1f80 (flags, FTZ, DAZ cleared, masks set, nearest).
        saved_mxcsr_ = _mm_getcsr();
        __asm__ __volatile__("fnstcw %0" : "=m"(saved_cw_));
        uint16_t sw;
        __asm__ __volatile__("fnstsw %0" : "=a"(sw));
        saved_flags_ = uint16_t(sw & 0x3fu);
        const uint16_t cw = uint16_t((saved_cw_ | 0x033fu) & ~0x0c00u);
        if (saved_flags_) {
            X87Env e;
            __asm__ __volatile__("fnstenv %0" : "=m"(e) : : "memory");
            e.cw = cw; e.sw = uint16_t(e.sw & ~0x3fu); e.ip = 0; e.cs = 0; e.op = 0; e.dp = 0; e.ds = 0;
            __asm__ __volatile__("fldenv %0" : : "m"(e) : "memory");
        } else if (cw != saved_cw_) {
            __asm__ __volatile__("fldcw %0" : : "m"(cw));
        }
        _mm_setcsr(0x1f80u);
#elif GDL_VOODOO_FAST_ENV
        // Fast path (2026-11-18, agent perf_pacing): the same states as the CRT sequence below
        // (fegetenv, fesetenv(FE_DFL_ENV), MXCSR 0x1f80; fesetenv(saved), MXCSR restore), checked
        // bit for bit by tools/perf/fenv_equivalence.cpp. The CRT path cost about 270 ns per scope.
        saved_mxcsr_ = _mm_getcsr();
        __asm__ __volatile__("fnstcw %0" : "=m"(saved_cw_));
        uint16_t sw;
        __asm__ __volatile__("fnstsw %0" : "=a"(sw));
        if (sw & 0x3fffu) {
            // FE_DFL_ENV clears the whole x87 status; fesetenv(saved) later brings back only its
            // exception flags (bits 0-5), measured.
            saved_flags_ = uint16_t(sw & 0x3fu);
            __asm__ __volatile__("fldenv %0" : : "m"(default_x87()) : "memory");
        } else if (saved_cw_ != kDefaultCw) {
            const uint16_t cw = kDefaultCw;
            __asm__ __volatile__("fldcw %0" : : "m"(cw));
        }
        _mm_setcsr(0x1f80u);
#else
#if GDL_VOODOO_HAS_MXCSR_ENV
        saved_mxcsr_ = _mm_getcsr();
#endif
        if (std::fegetenv(&saved_) != 0)
            throw std::runtime_error("cannot save Voodoo caller floating-point environment");
        if (std::fesetenv(FE_DFL_ENV) != 0) {
            restore();
            throw std::runtime_error("cannot install Voodoo default floating-point environment");
        }
#if GDL_VOODOO_HAS_MXCSR_ENV
        // Older MinGW CRTs implement FE_DFL_ENV with _fpreset(), which resets
        // only x87. The observed Windows build leaves SSE rounding, FTZ/DAZ
        // and flags untouched. Install the architectural SSE default too.
        _mm_setcsr(0x1f80u);
#endif
#endif
        owns_environment_ = true;
        depth_ = 1;
    }
    ~ScopedDeviceEnvironment() noexcept {
        --depth_;
        if (owns_environment_) restore();
    }
    ScopedDeviceEnvironment(const ScopedDeviceEnvironment&) = delete;
    ScopedDeviceEnvironment& operator=(const ScopedDeviceEnvironment&) = delete;
private:
#if GDL_VOODOO_GLIBC_FAST_ENV
    struct X87Env { uint16_t cw, r0, sw, r1, tw, r2; uint32_t ip; uint16_t cs, op; uint32_t dp; uint16_t ds, r3; };
    void restore() noexcept {
        // glibc fesetenv(saved): control word bits 0-5 and 8-11 and the exception flags come from the
        // saved environment, every other x87 bit stays as it is; MXCSR is the saved one.
        uint16_t sw, current;
        __asm__ __volatile__("fnstsw %0" : "=a"(sw));
        __asm__ __volatile__("fnstcw %0" : "=m"(current));
        const uint16_t cw = uint16_t((current & ~0x0f3fu) | (saved_cw_ & 0x0f3fu));
        if ((sw & 0x3fu) != saved_flags_) {
            X87Env e;
            __asm__ __volatile__("fnstenv %0" : "=m"(e) : : "memory");
            e.cw = cw; e.sw = uint16_t((e.sw & ~0x3fu) | saved_flags_);
            __asm__ __volatile__("fldenv %0" : : "m"(e) : "memory");
        } else if (cw != current) {
            __asm__ __volatile__("fldcw %0" : : "m"(cw));
        }
        _mm_setcsr(saved_mxcsr_);
    }
    unsigned saved_mxcsr_ = 0x1f80u;
    uint16_t saved_cw_ = 0x037f, saved_flags_ = 0;
#elif GDL_VOODOO_FAST_ENV
    // fesetenv of this CRT turns the reserved x87 precision control 01 into 11.
    static uint16_t restored_cw(uint16_t cw) noexcept { return (cw & 0x300u) == 0x100u ? uint16_t(cw | 0x300u) : cw; }
    struct X87Env { uint16_t cw, r0, sw, r1, tw, r2; uint32_t ip; uint16_t cs, op; uint32_t dp; uint16_t ds, r3; };
    static constexpr uint16_t kDefaultCw = 0x037f;   // FE_DFL_ENV control word of this CRT (checked by the equivalence test)
    static const X87Env& default_x87() noexcept {
        static const X87Env image = [] { X87Env e{}; e.cw = kDefaultCw; e.tw = 0xffff; return e; }();
        return image;
    }
    void restore() noexcept {
        uint16_t sw;
        __asm__ __volatile__("fnstsw %0" : "=a"(sw));
        const uint16_t cw = restored_cw(saved_cw_);
        if ((sw & 0x3fu) != saved_flags_) {
            // Exception flags differ from the saved ones: rewrite them in the current x87 environment
            // (condition bits and stack top stay as they are, as with the CRT's fesetenv).
            X87Env e;
            __asm__ __volatile__("fnstenv %0" : "=m"(e) : : "memory");
            e.cw = cw; e.sw = uint16_t((e.sw & ~0x80bfu) | saved_flags_);
            __asm__ __volatile__("fldenv %0" : : "m"(e) : "memory");
        } else {
            uint16_t current;
            __asm__ __volatile__("fnstcw %0" : "=m"(current));
            if (cw != current) __asm__ __volatile__("fldcw %0" : : "m"(cw));
        }
        _mm_setcsr(saved_mxcsr_);
    }
    uint16_t saved_cw_ = kDefaultCw, saved_flags_ = 0;
#else
    void restore() noexcept {
        std::fesetenv(&saved_);
#if GDL_VOODOO_HAS_MXCSR_ENV
        // Preserve distinct raw SSE flags/control bits even on CRTs whose
        // compact fenv_t merges x87 and SSE exception state.
        _mm_setcsr(saved_mxcsr_);
#endif
    }
    std::fenv_t saved_{};
#endif
    inline static thread_local unsigned depth_ = 0;
#if GDL_VOODOO_HAS_MXCSR_ENV
    unsigned saved_mxcsr_ = 0x1f80u;
#endif
    bool owns_environment_ = false;
};

// Decision 2026-11-11 (GOAL.md 8b): a setup vertex coordinate outside the
// signed 12.4 range saturates to the nearest representable value, every
// vertex alike (the reference saturates two vertices and wraps the third, a
// compiler artefact). Positive infinity and negative infinity saturate; NaN
// becomes 0. Used by the software device and the GPU renderer.
inline constexpr float coordinate_min = -2048.0f;
inline constexpr float coordinate_max = 2047.9375f;
inline bool coordinate_in_range(float value) noexcept {
    return value >= coordinate_min && value < 2048.0f;
}
inline float saturate_coordinate(float value) noexcept {
    if (value != value) return 0.0f;
    return value < coordinate_min ? coordinate_min : value > coordinate_max ? coordinate_max : value;
}

inline int32_t to_s32(float value) noexcept {
    // The x86 conversion's integer-indefinite result for NaN, infinity and an
    // unrepresentable signed result is INT_MIN. Never perform an undefined cast.
    if (!(value >= -0x1p31f && value < 0x1p31f))
        return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(value);
}

inline int64_t to_s64(float value) noexcept {
    if (!(value >= -0x1p63f && value < 0x1p63f))
        return std::numeric_limits<int64_t>::min();
    return static_cast<int64_t>(value);
}

template<class T>
inline T subpixel(T start, int32_t dx, int32_t dy, T gradient_x, T gradient_y) noexcept {
    static_assert(std::is_same_v<T, int32_t> || std::is_same_v<T, int64_t>);
    using U = std::make_unsigned_t<T>;
    constexpr unsigned bits = sizeof(T) * 8;
    // Preserve source order: wrapped products and sum, arithmetic >>4, then
    // wrapped addition to the starting value. Unsigned operations define every
    // overflow, and the explicit sign fill does not rely on signed shifting.
    const U sum = U(dy) * U(gradient_y) + U(dx) * U(gradient_x);
    const U shifted = (sum >> 4) | ((sum >> (bits - 1)) ? (U(~U(0)) << (bits - 4)) : U(0));
    return std::bit_cast<T>(U(start) + shifted);
}
}
