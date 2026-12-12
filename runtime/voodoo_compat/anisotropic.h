// SPDX-License-Identifier: BSD-3-Clause
// Optional host texture filtering. Native mode never calls this computation.
#pragma once
#include <algorithm>
#include <cmath>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace gdl::graphics {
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
    const double major_squared = 0.5 * (a + c + std::hypot(a - c, 2 * b));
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
        const double length = std::hypot(result.axis_s, result.axis_t);
        if (!std::isfinite(length) || length == 0) return {};
        result.axis_s /= length; result.axis_t /= length;
    }
    return result;
}
} // namespace gdl::graphics
