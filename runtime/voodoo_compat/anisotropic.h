// SPDX-License-Identifier: BSD-3-Clause
// Host texture filtering. Only enhanced modes evaluate the footprint.
#pragma once
#include <algorithm>
#include <cmath>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace gdl::graphics {
#if defined(__SSE2__)
// Keep the four filtered channels in registers across the sampler call.
// Match the x86 rgbutil rounding: discard one bit after the horizontal
// interpolation, then divide the vertical weighted sum by 32768.
inline __m128i bilinear_channels(unsigned tl, unsigned tr, unsigned bl, unsigned br,
                                 unsigned u, unsigned v) noexcept {
    const auto weights = [](unsigned f) { return _mm_set1_epi32(int((f << 16) | (256u - f))); };
    const auto wx = weights(u);
    const auto row = [wx](unsigned a, unsigned b) {
        const auto pairs = _mm_unpacklo_epi8(_mm_cvtsi32_si128(int(a)), _mm_cvtsi32_si128(int(b)));
        return _mm_madd_epi16(_mm_unpacklo_epi8(pairs, _mm_setzero_si128()), wx);
    };
    const auto top = _mm_srli_epi32(row(tl, tr), 1);
    const auto bottom = _mm_slli_epi32(row(bl, br), 15);
    const auto both = _mm_or_si128(top, _mm_and_si128(bottom, _mm_set1_epi32(-65536)));
    return _mm_srli_epi32(_mm_madd_epi16(both, weights(v)), 15);
}
#endif
struct AnisotropicFootprint {
    double axis_s = 0, axis_t = 0;
    double major = 0, minor = 1;
    unsigned taps = 1;
};

inline AnisotropicFootprint anisotropic_footprint(double dsdx, double dsdy,
    double dtdx, double dtdy, unsigned maximum) noexcept {
    AnisotropicFootprint result;
    if (maximum <= 1 || maximum > 16) return result;
    // J*transpose(J) gives the two texture-space footprint axes, including
    // sheared/rotated polygons, not merely horizontal and vertical lengths.
    const double a = dsdx * dsdx + dsdy * dsdy;
    const double c = dtdx * dtdx + dtdy * dtdy;
    // Both eigenvalues are nonnegative, so the trace bounds the major
    // eigenvalue. Leave a rounding margin at the one-texel boundary.
    if (a + c < 0.999999999999) return result;
    const double b = dsdx * dtdx + dsdy * dtdy;
    // Plain square roots: std::hypot's extra range is useless here (the results are checked) and cost ~15 % of the pixels.
    const double major_squared = 0.5 * (a + c + std::sqrt((a - c) * (a - c) + 4 * b * b));
    if (!std::isfinite(major_squared) || major_squared <= 1) return result;
    result.major = std::sqrt(major_squared);
    const double determinant = dsdx * dtdy - dsdy * dtdx;
    // det(J)^2/major^2 avoids cancellation for an extremely narrow footprint.
    const double minor_squared = determinant * determinant / major_squared;
    if (!std::isfinite(minor_squared)) return {};
    result.minor = std::max({1.0, std::sqrt(std::max(0.0, minor_squared)),
                             result.major / maximum});
    result.taps = std::min(maximum, unsigned(std::ceil(result.major / result.minor)));
    if (result.taps <= 1) return {};
    if (b == 0) {
        result.axis_s = a >= c ? 1.0 : 0.0;
        result.axis_t = a >= c ? 0.0 : 1.0;
    } else {
        // Pick the numerically stronger equivalent eigenvector.
        const double xs = major_squared - c, yt = major_squared - a;
        if (std::abs(xs) >= std::abs(yt)) {
            result.axis_s = xs; result.axis_t = b;
        } else {
            result.axis_s = b; result.axis_t = yt;
        }
        const double length = std::sqrt(result.axis_s * result.axis_s + result.axis_t * result.axis_t);
        if (!std::isfinite(length) || length == 0) return {};
        result.axis_s /= length; result.axis_t /= length;
    }
    return result;
}
} // namespace gdl::graphics
