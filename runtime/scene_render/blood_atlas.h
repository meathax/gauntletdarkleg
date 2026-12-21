#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace gdl::scene_render::blood {
// The first 128 x 224 texels remain reserved for debris and anatomy.
// Keep the larger masks aligned on mip boundaries and transparent around the perimeter.
constexpr unsigned width = 256, height = 512;
struct Tile {
    unsigned x, y, size;
};
constexpr Tile bead{128, 0, 128}, jet{128, 128, 128}, stain{0, 256, 256};
inline void uv(Tile tile, float u, float v, float out[2]) {
    out[0] = (tile.x + 1.5f + std::clamp(u, 0.f, 1.f) * (tile.size - 3)) / width;
    out[1] = (tile.y + 1.5f + std::clamp(v, 0.f, 1.f) * (tile.size - 3)) / height;
}

inline float smooth(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
inline float hash(unsigned x, unsigned y) {
    unsigned n = x * 0x9e3779b9u + y * 0x85ebca6bu;
    n = (n ^ (n >> 16)) * 0x7feb352du;
    n = (n ^ (n >> 15)) * 0x846ca68bu;
    return float((n ^ (n >> 16)) & 65535) / 65535;
}
inline float noise(float x, float y) {
    unsigned i = unsigned(x), j = unsigned(y);
    float u = smooth(x - i), v = smooth(y - j);
    return std::lerp(std::lerp(hash(i, j), hash(i + 1, j), u), std::lerp(hash(i, j + 1), hash(i + 1, j + 1), u), v);
}
inline void paint(uint8_t *rgba) {
    for (Tile tile : {bead, jet, stain}) {
        for (unsigned j = 0; j < tile.size; ++j)
            for (unsigned i = 0; i < tile.size; ++i) {
                float u = (i + .5f) / tile.size, v = (j + .5f) / tile.size, x = 2 * u - 1, y = 2 * v - 1;
                float a = 0, shade = 0, shine = 0;
                if (tile.y == bead.y) {
                    // Rounded leading bulb with a narrowing wake and pinched-off satellites.
                    float q = x / (.76f - .27f * y), t = (y + .28f) / .58f;
                    float bulb = q * q + t * t;
                    float wake = std::abs(x - .028f * std::sin(12 * y)) - .24f * std::max(0.f, 1 - 1.45f * y);
                    float tail = (1 - smooth(wake * 14 + .5f)) * smooth((.67f - y) * 9) * smooth((y + .52f) * 6);
                    float satellite = (x - .07f) * (x - .07f) + (y - .79f) * (y - .79f);
                    a = std::max({1 - smooth((bulb - .87f) * 4), tail * .88f, 1 - smooth((satellite - .004f) * 200)});
                    shade = .48f + .31f * std::max(0.f, 1 - bulb) + .12f * (1 - u);
                    shine = std::exp(-38 * (q + .35f) * (q + .35f) - 65 * (t + .41f) * (t + .41f));
                } else if (tile.y == jet.y) {
                    float ripple = noise(u * 4, v * 19) - .5f;
                    float axis = .10f * std::sin(17 * v) + .055f * std::sin(44 * v);
                    float w = .38f + .20f * v + .12f * std::sin(22 * v) + .09f * ripple;
                    float q = (x - axis) / w;
                    float strand = std::abs(x + .63f - .1f * std::sin(17 * v));
                    float filament = (1 - smooth((strand - .022f) * 25)) * smooth(4 * ripple + .3f);
                    a = std::max(1 - smooth((std::abs(q) - .82f) * 4), filament) * smooth(v * 18) *
                        smooth((1 - v) * 18);
                    shine = std::exp(-90 * (q + .46f) * (q + .46f)) * (.45f + ripple);
                    shade = .56f + .23f * (1 - std::min(1.f, std::abs(q))) + .12f * ripple;
                } else {
                    // A thin meniscus, branching streams and detached flecks beyond the pooled centre.
                    float r = std::sqrt(x * x + y * y), angle = std::atan2(y, x);
                    float broad = noise(4 * u, 4 * v) - .5f, fine = noise(21 * u, 21 * v) - .5f;
                    float vein = std::max(0.f, std::cos(17 * angle + 4 * broad));
                    vein *= vein;
                    vein *= vein;
                    vein *= vein;
                    float d =
                        r - (.64f + .21f * broad + .075f * fine + .16f * vein + .022f * (noise(58 * u, 58 * v) - .5f));
                    float gx = u * 27, gy = v * 27;
                    float dx = gx - std::floor(gx) - .5f, dy = gy - std::floor(gy) - .5f;
                    float seed = hash(unsigned(gx), unsigned(gy));
                    float fleck = seed > .78f ? 1 - smooth((dx * dx + dy * dy - .5f * (seed - .78f)) * 25) : 0;
                    a = std::max(1 - smooth((d + .018f) * 32), fleck * .91f) * smooth((.895f - r) * 15);
                    shade = .56f + .19f * broad + .065f * fine + .17f * smooth(-d * 11);
                    shine = std::exp(-1400 * (d + .048f) * (d + .048f)) * std::max(0.f, .22f - x - y * .7f);
                }
                auto byte = [](float c) { return uint8_t(255 * std::clamp(c, 0.f, 1.f) + .5f); };
                size_t p = ((j + tile.y) * width + i + tile.x) * 4;
                rgba[p] = byte(shade + .48f * shine);
                // Reserve the green/blue channels of airborne blood for a narrow wet reflection.
                rgba[p + 1] = rgba[p + 2] = byte(tile.y == stain.y ? .52f * shade + .85f * shine
                                                                 : .035f * shade + shine);
                rgba[p + 3] = byte(a * smooth((.97f - std::max(std::abs(x), std::abs(y))) * 20));
            }
    }
}
} // namespace gdl::scene_render::blood
