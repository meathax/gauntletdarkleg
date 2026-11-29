#pragma once
// Palettes extracted from the effect art (docs/EFFECTS_OVERHAUL_PLAN.md §6.5): computed once when a texture is prepared,
// from its own texels. Core = mean colour of the brightest 5 % of the visible texels; rim = the dominant hue of the
// texels at 30..70 % brightness (a 12-bin hue histogram weighted by saturation and coverage); smoke = the mean of the dim
// visible texels, pulled towards grey. assets/fx/palette_overrides.json may replace them (art direction, starts empty).

#include "spfx_api.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gdl::spfx {

inline float luma(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

// rgba: w x h texels, 8 bits per channel, the colour as drawn (additive art: black is transparent; alpha weighs the rest).
inline SpfxPalette extract_palette(const uint8_t* rgba, uint32_t w, uint32_t h) {
    SpfxPalette p;
    if (!rgba || !w || !h) return p;
    const size_t n = static_cast<size_t>(w) * h;
    const size_t step = n > 65536 ? n / 65536 : 1;          // at most 64 K samples (HD replacements are 4x)
    uint32_t hist[256] = {};
    uint32_t visible = 0;
    auto bright = [](const uint8_t* q) { return std::max({q[0], q[1], q[2]}); };
    for (size_t i = 0; i < n; i += step) {
        const uint8_t* q = rgba + i * 4;
        if (q[3] < 16) continue;
        const uint8_t b = bright(q);
        if (b < 8) continue;
        ++hist[b]; ++visible;
    }
    if (!visible) return p;
    // brightness of the top 5 %
    uint32_t acc = 0, top = 255;
    for (int b = 255; b >= 0; --b) { acc += hist[b]; if (acc * 20u >= visible) { top = static_cast<uint32_t>(b); break; } }
    uint32_t vmax = 255;
    for (int b = 255; b >= 0; --b) if (hist[b]) { vmax = static_cast<uint32_t>(b); break; }
    const float lo = 0.30f * vmax, hi = 0.70f * vmax;
    double core[3] = {}, core_w = 0, smoke[3] = {}, smoke_w = 0;
    double bins[12][3] = {}, bin_w[12] = {};
    double peak[16] = {}, peak_w = 0;
    for (size_t i = 0; i < n; i += step) {
        const uint8_t* q = rgba + i * 4;
        if (q[3] < 16) continue;
        const uint8_t b = bright(q);
        if (b < 8) continue;
        const double a = q[3] / 255.0;
        peak[b >> 4] += a; peak_w += a;
        if (b >= top) { for (int c = 0; c < 3; ++c) core[c] += q[c] * a; core_w += a; }
        if (b >= lo && b <= hi) {
            const float r = q[0] / 255.0f, g = q[1] / 255.0f, bl = q[2] / 255.0f;
            const float mx = std::max({r, g, bl}), mn = std::min({r, g, bl});
            const float sat = mx > 0 ? (mx - mn) / mx : 0.0f;
            float hue = 0.0f;
            if (mx - mn > 1e-4f) {
                if (mx == r) hue = std::fmod((g - bl) / (mx - mn) + 6.0f, 6.0f);
                else if (mx == g) hue = (bl - r) / (mx - mn) + 2.0f;
                else hue = (r - g) / (mx - mn) + 4.0f;
            }
            const int bin = std::clamp(static_cast<int>(hue * 2.0f), 0, 11);
            const double wgt = a * (0.15 + sat);
            for (int c = 0; c < 3; ++c) bins[bin][c] += q[c] * wgt;
            bin_w[bin] += wgt;
        }
        if (b < lo) { for (int c = 0; c < 3; ++c) smoke[c] += q[c] * a; smoke_w += a; }
    }
    if (core_w > 0) for (int c = 0; c < 3; ++c) p.core[c] = static_cast<float>(core[c] / (255.0 * core_w));
    int best = -1;
    for (int k = 0; k < 12; ++k) if (bin_w[k] > 0 && (best < 0 || bin_w[k] > bin_w[best])) best = k;
    if (best >= 0) {
        for (int c = 0; c < 3; ++c) p.rim[c] = static_cast<float>(bins[best][c] / (255.0 * bin_w[best]));
        // normalise the rim to full brightness: it is a hue, the layers set its strength
        const float m = std::max({p.rim[0], p.rim[1], p.rim[2]});
        if (m > 1e-3f) for (float& c : p.rim) c /= m;
    } else {
        std::memcpy(p.rim, p.core, sizeof p.rim);
    }
    if (smoke_w > 0) {
        float s[3];
        for (int c = 0; c < 3; ++c) s[c] = static_cast<float>(smoke[c] / (255.0 * smoke_w));
        const float l = luma(s);
        for (int c = 0; c < 3; ++c) p.smoke[c] = 0.6f * l + 0.4f * s[c];
    } else {
        for (int c = 0; c < 3; ++c) p.smoke[c] = 0.25f * p.rim[c];
    }
    p.core_luma = luma(p.core);
    if (peak_w > 0) for (int k = 0; k < 16; ++k) p.peak_hist[k] = static_cast<float>(peak[k] / peak_w);
    p.valid = true;
    return p;
}

// (fxcore4) Mean L1 lift per unit gain of the visible texels (alpha-weighted) at hot threshold `thr`, from the palette's
// peak histogram. The main pass adds c x gain x hot + 0.25 x gain x hot^2 x peak, hot = smoothstep(thr, 1, peak)
// (scene_shaders.h), i.e. about peak x hot x (1 + 0.25 hot) per unit gain on the brightest channel. Bin centres: exact enough
// to budget a lever. 0 = no histogram.
inline float l1_lift(const SpfxPalette& p, float thr) {
    float s = 0.0f;
    for (int k = 0; k < 16; ++k) {
        if (p.peak_hist[k] <= 0.0f) continue;
        const float pk = (static_cast<float>(k) + 0.5f) / 16.0f;
        const float x = std::clamp((pk - thr) / std::max(1.0f - thr, 1e-3f), 0.0f, 1.0f);
        const float hot = x * x * (3.0f - 2.0f * x);
        s += p.peak_hist[k] * pk * hot * (1.0f + 0.25f * hot);
    }
    return s;
}

// Player-slot accent colours (colour sets sfxred / sfxblu / sfxyel / sfxgre).
inline const float* slot_colour(int slot) {
    static const float c[5][3] = {{1.0f, 0.25f, 0.2f}, {0.3f, 0.5f, 1.0f}, {1.0f, 0.9f, 0.25f}, {0.3f, 1.0f, 0.35f}, {1.0f, 1.0f, 1.0f}};
    return c[(slot >= 0 && slot < 4) ? slot : 4];
}

// Fallback colours of an element (used when an effect has no extracted palette yet).
inline void element_colour(Element e, float out[3]) {
    static const float c[static_cast<int>(Element::kCount)][3] = {
        {1.0f, 1.0f, 1.0f},   // none
        {1.0f, 0.55f, 0.18f}, // fire
        {0.45f, 0.85f, 1.0f}, // electric
        {1.0f, 0.92f, 0.55f}, // light
        {0.45f, 1.0f, 0.3f},  // acid
        {0.65f, 0.85f, 1.0f}, // ice
        {1.0f, 0.8f, 0.35f},  // arcane gold
        {0.45f, 0.95f, 0.4f}, // nature
        {1.0f, 0.45f, 0.12f}, // earth-fire
        {0.75f, 0.85f, 1.0f}, // steel
        {0.5f, 1.0f, 0.35f},  // venom
        {1.0f, 1.0f, 1.0f},   // cartoon
        {1.0f, 0.2f, 0.15f},  // blood
    };
    const int i = std::clamp(static_cast<int>(e), 0, static_cast<int>(Element::kCount) - 1);
    std::memcpy(out, c[i], sizeof c[i]);
}

} // namespace gdl::spfx
