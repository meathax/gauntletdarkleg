#pragma once
// De-lit albedo for the ray-traced lighting (docs/NEXTGEN_OPTIONS_delit.md).
//
// The game's textures have their lighting painted in: a broad light gradient, dark ambient occlusion along every
// crevice and joint, and bright highlight strokes on edges and metal. Under the arcade lighting that is the look. Under
// ray-traced lighting / GI / path tracing the renderer adds shadows, occlusion, bounce and highlights of its own on top,
// so the painted ones count twice (dark crevices turn black under RT AO, painted highlights glow under dynamic light).
//
// delit_texture() estimates the painted shading of one decoded RGBA8 texture and divides it out, in the luminance of
// linear colour only (chromaticity is kept, so hue and saturation do not change):
//   l = log2 Y (linear luminance), alpha-weighted (cut-out texels do not take part)
//   low  = Gaussian(l, size / 5)                           broad painted gradient       -> scaled by (1 - k_low)
//   mid  = Gaussian(l, ~size / 24) - low                   painted shading of shapes    -> scaled by (1 - k_mid)
//   fine = l - Gaussian(l, ~size / 24)                     material detail, AO, glints  -> soft knee: |fine| below
//          `knee` stops is kept unchanged (the material's own detail), the excess beyond it is compressed by k_shadow
//          (dark side) / k_highlight (bright side)
//   l' = mean + the scaled bands; the change l' - l is clamped to [-max_darken, +max_brighten] stops, applied to linear
//   rgb, and the result is renormalised to the texture's original mean linear luminance (same overall level, so the
//   picture stays as bright as the arcade one before the ray-traced light is added). Wrap-around per axis follows the
//   texture's clamp bits, so tiling stays seamless.
// Deterministic, plain C++ (no Direct3D), any thread. Runs from the player's own decoded texels at load time; nothing is
// stored or shipped. The original texels are never modified (the de-lit copy is a second texture).
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace gdl::scene_render {

// GDL_SCENE_DELIT / delit_albedo: off | auto | strong (0 | 1 | 2). auto (default) = on whenever ray-traced lighting, RT GI
// or path tracing is on; nothing changes without them.
inline int parse_delit_level(const char* text) {
    if (!text || !*text) return 1;
    std::string s(text);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "off" || s == "0" || s == "false" || s == "none") return 0;
    if (s == "strong" || s == "2" || s == "high" || s == "max") return 2;
    return 1;
}

struct DelitParams {
    // auto: tuned on castle / temple / ice under RT High so the 5 and 15 px local contrast stays at about 0.9 of the RT picture
    // with the original texels (0.83 with the first, stronger set, which flattened stone and lost moss and carpet pile)
    // 2026-11-26: softened (was 0.55 / 0.15 / 0.35 / 0.55 / 0.70; strong 0.75 / 0.40 / 0.60 / 0.75 / 0.45). The ray-traced light
    // does not put back the shape shading the painting carried, so the old sets left wood, stone and skin flat and pale (swamp
    // forest-d1: texture contrast 45 -> 25 levels with strong). Now auto keeps 0.81 and strong 0.76 of the arcade contrast.
    float k_low = 0.30f;          // share of the broad painted gradient removed
    float k_mid = 0.06f;          // share of the shape-scale painted shading removed
    float k_shadow = 0.25f;       // compression of painted occlusion beyond the knee
    float k_highlight = 0.40f;    // compression of painted highlights beyond the knee
    float knee = 0.70f;           // fine detail up to this many stops either way is kept as material detail
    float max_brighten = 1.2f;    // stops: dark texels are never lifted more than this (noise in black crevices)
    float max_darken = 1.0f;
};
inline DelitParams delit_params(int level) {
    DelitParams p;
    if (level >= 2) { p.k_low = 0.40f; p.k_mid = 0.12f; p.k_shadow = 0.40f; p.k_highlight = 0.55f; p.knee = 0.60f;
                      p.max_brighten = 1.6f; p.max_darken = 1.3f; }
    return p;
}

namespace delit_detail {
inline float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
inline float linear_to_srgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }
// Scratch buffers of one delit_texture() call (reused by both blurs, no allocation per pass).
struct BlurScratch {
    std::vector<float> cv, cw;           // copy of the input of a column pass
    std::vector<double> sv, sw;          // running column sums
    std::vector<float> pv, pw;           // padded line of a row pass
    std::vector<uint32_t> src;           // source position of every padded sample
};
// Source position of every padded sample of a line of n samples and box radius r, wrapping or clamping.
inline void box_sources(std::vector<uint32_t>& src, int n, int r, bool wrap) {
    src.resize(static_cast<size_t>(n + 2 * r + 1));
    for (int j = 0; j < n + 2 * r + 1; ++j) {
        int i = j - r;
        if (wrap) { i %= n; if (i < 0) i += n; } else i = std::clamp(i, 0, n - 1);
        src[j] = static_cast<uint32_t>(i);
    }
}
// One box pass of radius r along x on (value, weight) pairs: per line a running double sum over the padded line.
inline void box_pass_x(float* v, float* wt, uint32_t w, uint32_t h, int r, bool wrap, BlurScratch& s) {
    if (r <= 0) return;
    const int n = static_cast<int>(w);
    box_sources(s.src, n, r, wrap);
    const uint32_t* src = s.src.data();
    const size_t m = s.src.size();
    s.pv.resize(m * 4); s.pw.resize(m * 4);
    float* pv = s.pv.data(); float* pw = s.pw.data();
    // four lines at a time: each line keeps its own running sums (same additions, same order), the four chains overlap
    uint32_t line = 0;
    for (; line + 4 <= h; line += 4) {
        float* lv[4]; float* lw[4]; double sv[4], sw[4];
        for (int k = 0; k < 4; ++k) {
            lv[k] = v + static_cast<size_t>(line + k) * w; lw[k] = wt + static_cast<size_t>(line + k) * w;
            float* qv = pv + m * k; float* qw = pw + m * k;
            for (size_t j = 0; j < m; ++j) { qv[j] = lv[k][src[j]]; qw[j] = lw[k][src[j]]; }
            sv[k] = 0; sw[k] = 0;
            for (int j = 0; j < 2 * r + 1; ++j) { sv[k] += qv[j]; sw[k] += qw[j]; }
        }
        const float* qv = pv; const float* qw = pw;
        for (int i = 0; i < n; ++i)
            for (int k = 0; k < 4; ++k) {
                lv[k][i] = static_cast<float>(sv[k]); lw[k][i] = static_cast<float>(sw[k]);
                sv[k] += qv[m * k + i + 2 * r + 1] - qv[m * k + i]; sw[k] += qw[m * k + i + 2 * r + 1] - qw[m * k + i];
            }
    }
    for (; line < h; ++line) {
        float* lv = v + static_cast<size_t>(line) * w;
        float* lw = wt + static_cast<size_t>(line) * w;
        for (size_t j = 0; j < m; ++j) { pv[j] = lv[src[j]]; pw[j] = lw[src[j]]; }
        double sv = 0, sw = 0;
        for (int j = 0; j < 2 * r + 1; ++j) { sv += pv[j]; sw += pw[j]; }
        for (int i = 0; i < n; ++i) {
            lv[i] = static_cast<float>(sv); lw[i] = static_cast<float>(sw);
            sv += pv[i + 2 * r + 1] - pv[i]; sw += pw[i + 2 * r + 1] - pw[i];
        }
    }
}
// The same pass along y for all columns at once (row-major sweep, one running sum per column). Every column sees exactly
// the additions of the per-column form, in the same order, so the result is bit-identical; it only reads memory by rows.
inline void box_pass_y(float* v, float* wt, uint32_t w, uint32_t h, int r, bool wrap, BlurScratch& s) {
    if (r <= 0) return;
    const int n = static_cast<int>(h);
    box_sources(s.src, n, r, wrap);
    const size_t count = static_cast<size_t>(w) * h;
    s.cv.assign(v, v + count); s.cw.assign(wt, wt + count);
    s.sv.assign(w, 0.0); s.sw.assign(w, 0.0);
    const float* cv = s.cv.data(); const float* cw = s.cw.data();
    double* sv = s.sv.data(); double* sw = s.sw.data();
    const uint32_t* src = s.src.data();
    for (int j = 0; j < 2 * r + 1; ++j) {
        const float* rv = cv + static_cast<size_t>(src[j]) * w; const float* rw = cw + static_cast<size_t>(src[j]) * w;
        for (uint32_t x = 0; x < w; ++x) { sv[x] += rv[x]; sw[x] += rw[x]; }
    }
    for (int i = 0; i < n; ++i) {
        float* ov = v + static_cast<size_t>(i) * w; float* ow = wt + static_cast<size_t>(i) * w;
        const size_t add = static_cast<size_t>(src[i + 2 * r + 1]) * w, sub = static_cast<size_t>(src[i]) * w;
        const float* av = cv + add; const float* aw = cw + add; const float* bv = cv + sub; const float* bw = cw + sub;
        for (uint32_t x = 0; x < w; ++x) {
            ov[x] = static_cast<float>(sv[x]); ow[x] = static_cast<float>(sw[x]);
            sv[x] += av[x] - bv[x]; sw[x] += aw[x] - bw[x];
        }
    }
}
// Reference form of one box pass (one line at a time, strided along y), as first written; kept for the equivalence test.
inline void box_pass(std::vector<float>& v, std::vector<float>& wt, uint32_t w, uint32_t h, int r, bool along_x, bool wrap) {
    if (r <= 0) return;
    const int n = static_cast<int>(along_x ? w : h);
    const uint32_t lines = along_x ? h : w;
    const size_t stride = along_x ? 1 : w, line_step = along_x ? w : 1;
    std::vector<uint32_t> src;
    box_sources(src, n, r, wrap);
    std::vector<float> pv(src.size()), pw(src.size());
    for (uint32_t line = 0; line < lines; ++line) {
        float* lv = v.data() + line * line_step;
        float* lw = wt.data() + line * line_step;
        for (size_t j = 0; j < src.size(); ++j) { pv[j] = lv[src[j] * stride]; pw[j] = lw[src[j] * stride]; }
        double sv = 0, sw = 0;
        for (int j = 0; j < 2 * r + 1; ++j) { sv += pv[j]; sw += pw[j]; }
        for (int i = 0; i < n; ++i) {
            lv[i * stride] = static_cast<float>(sv); lw[i * stride] = static_cast<float>(sw);
            sv += pv[i + 2 * r + 1] - pv[i]; sw += pw[i + 2 * r + 1] - pw[i];
        }
    }
}
// Box radius of three passes for this sigma (sum of variances), at most half the side.
inline int blur_radius(uint32_t side, float sigma) {
    const float ideal = std::sqrt(12.0f * sigma * sigma / 3.0f + 1.0f);
    return std::clamp(static_cast<int>(std::lround((ideal - 1.0f) * 0.5f)), 0, static_cast<int>(side / 2) - 1);
}
// Normalised, alpha-weighted Gaussian (three box passes per axis) of l, into v (wt is scratch).
inline void blur(const std::vector<float>& l, const std::vector<float>& weight, uint32_t w, uint32_t h, float sigma,
                 bool wrap_s, bool wrap_t, std::vector<float>& v, std::vector<float>& wt, BlurScratch& s) {
    const size_t n = l.size();
    v.resize(n); wt.assign(weight.begin(), weight.end());
    for (size_t i = 0; i < n; ++i) v[i] = l[i] * weight[i];
    const int rx = blur_radius(w, sigma), ry = blur_radius(h, sigma);
    for (int pass = 0; pass < 3; ++pass) {
        box_pass_x(v.data(), wt.data(), w, h, rx, wrap_s, s);
        box_pass_y(v.data(), wt.data(), w, h, ry, wrap_t, s);
    }
    for (size_t i = 0; i < n; ++i) v[i] = wt[i] > 1e-6f ? v[i] / wt[i] : l[i];
}
// Reference form (as first written); kept for the equivalence test.
inline std::vector<float> blur(const std::vector<float>& l, const std::vector<float>& weight, uint32_t w, uint32_t h, float sigma,
                               bool wrap_s, bool wrap_t) {
    std::vector<float> v(l.size()), wt(weight);
    for (size_t i = 0; i < l.size(); ++i) v[i] = l[i] * weight[i];
    const int rx = blur_radius(w, sigma), ry = blur_radius(h, sigma);
    for (int pass = 0; pass < 3; ++pass) { box_pass(v, wt, w, h, rx, true, wrap_s); box_pass(v, wt, w, h, ry, false, wrap_t); }
    for (size_t i = 0; i < v.size(); ++i) v[i] = wt[i] > 1e-6f ? v[i] / wt[i] : l[i];
    return v;
}
// linear -> 8-bit sRGB: the smallest code whose decoded value lies above the midpoint to the next code (exact rounding in
// the encoded domain, no pow per texel). Same result as upper_bound over the 255 code edges: a 4096-bucket table of the
// edges at or below each bucket start replaces the binary search (the edges are at least 1/3300 apart: one or two steps).
struct SrgbEncoder {
    float edge[256];                     // edge[i] = decoded value of code i + 0.5; edge[255] = +inf sentinel
    uint8_t start[4097];                 // number of edges at or below k / 4096
    SrgbEncoder() {
        for (int i = 0; i < 255; ++i) edge[i] = srgb_to_linear((i + 0.5f) / 255.0f);
        edge[255] = std::numeric_limits<float>::infinity();
        for (int k = 0; k <= 4096; ++k)
            start[k] = static_cast<uint8_t>(std::upper_bound(edge, edge + 255, static_cast<float>(k) / 4096.0f) - edge);
    }
    uint8_t operator()(float v) const {
        if (!(v >= 0.0f)) return static_cast<uint8_t>(std::upper_bound(edge, edge + 255, v) - edge);   // negative / NaN
        const float scaled = v * 4096.0f;                    // exact (power of two), so floor(scaled) / 4096 <= v
        const unsigned c = start[scaled >= 4096.0f ? 4096u : static_cast<unsigned>(scaled)];
        // a bucket is narrower than the closest two edges (1/4096 < 1/(255 x 12.92)), so at most one edge lies in it;
        // checked against upper_bound for every float in [0, 1] (the sentinel keeps c <= 255)
        return static_cast<uint8_t>(c + (edge[c] <= v ? 1u : 0u));
    }
    static const SrgbEncoder& get() { static const SrgbEncoder e; return e; }
};
} // namespace delit_detail

namespace delit_detail {
struct DelitWork {
    std::vector<float> l, weight, lin, low, mid, wt, ratio, log_val;
    std::vector<uint32_t> log_key;
    BlurScratch scratch;
};
} // namespace delit_detail

struct DelitStats {
    bool changed = false;
    float mean_abs_stops = 0.0f;      // mean |l' - l| over the weighted texels
    float skipped_reason = 0.0f;      // 0 processed, 1 too small, 2 nearly no opaque texels, 3 flat, 4 emitter-like
};

// Returns false (out untouched) when the texture is left as it is: tiny, mostly see-through, flat, or a light / glow
// texture (most of it bright and saturated: fire, lava, gems, light sprites keep their painted look and emission).
inline bool delit_texture(const uint8_t* rgba, uint32_t w, uint32_t h, bool clamp_s, bool clamp_t, const DelitParams& p,
                          std::vector<uint8_t>& out, DelitStats* stats = nullptr) {
    using namespace delit_detail;
    DelitStats st;
    auto done = [&](bool r) { if (stats) *stats = st; return r; };
    if (w < 8 || h < 8) { st.skipped_reason = 1; return done(false); }
    const size_t n = static_cast<size_t>(w) * h;
    static float lut[256];
    static const bool lut_ready = [] { for (int i = 0; i < 256; ++i) lut[i] = srgb_to_linear(i / 255.0f); return true; }();
    (void)lut_ready;
    // per-thread work buffers, reused from texture to texture (every element read below is written first)
    thread_local DelitWork work;
    std::vector<float>& l = work.l; std::vector<float>& weight = work.weight; std::vector<float>& lin = work.lin;
    l.resize(n); weight.resize(n); lin.resize(n * 3);
    constexpr uint32_t kLogCacheBits = 11;
    std::vector<uint32_t>& log_key = work.log_key;
    std::vector<float>& log_val = work.log_val;
    log_key.assign(1u << kLogCacheBits, 0xFFFFFFFFu);   // no rgb has this key
    log_val.resize(1u << kLogCacheBits);
    double sum_w = 0, sum_y = 0, sum_l = 0, hot = 0;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* q = rgba + i * 4;
        const float r = lut[q[0]], g = lut[q[1]], b = lut[q[2]];
        lin[i * 3] = r; lin[i * 3 + 1] = g; lin[i * 3 + 2] = b;
        const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        const float a = q[3] >= 128 ? 1.0f : 0.0f;
        weight[i] = a;
        // log2 per distinct colour (16-bit and palette textures repeat a few hundred colours): a direct-mapped cache of
        // the value log2 gave for the same rgb, so every texel gets exactly what the direct call returns
        const uint32_t key = static_cast<uint32_t>(q[0]) | static_cast<uint32_t>(q[1]) << 8 | static_cast<uint32_t>(q[2]) << 16;
        const uint32_t slot = (key * 2654435761u) >> (32 - kLogCacheBits);
        if (log_key[slot] != key) { log_key[slot] = key; log_val[slot] = std::log2(y + 0.002f); }
        l[i] = log_val[slot];
        sum_w += a; sum_y += a * y; sum_l += a * l[i];
        const uint8_t mx = std::max({q[0], q[1], q[2]}), mn = std::min({q[0], q[1], q[2]});
        if (a > 0 && mx > 200 && mx - mn > 110) hot += 1;      // bright and saturated: glow / fire / gem paint
    }
    if (sum_w < 0.25 * n) { st.skipped_reason = 2; return done(false); }
    if (hot > 0.30 * sum_w) { st.skipped_reason = 4; return done(false); }
    const float mean_l = static_cast<float>(sum_l / sum_w);
    double var = 0;
    for (size_t i = 0; i < n; ++i) var += weight[i] * (l[i] - mean_l) * (l[i] - mean_l);
    if (var / sum_w < 0.004) { st.skipped_reason = 3; return done(false); }          // flat colour: nothing painted

    const float side = static_cast<float>(std::max(w, h));
    BlurScratch& scratch = work.scratch;
    std::vector<float>& low = work.low; std::vector<float>& mid = work.mid; std::vector<float>& wt = work.wt;
    blur(l, weight, w, h, std::max(2.0f, side / 5.0f), !clamp_s, !clamp_t, low, wt, scratch);
    blur(l, weight, w, h, std::clamp(side / 24.0f, 1.5f, 6.0f), !clamp_s, !clamp_t, mid, wt, scratch);
    std::vector<float>& ratio = work.ratio;          // written and read only where weight > 0
    ratio.resize(n);
    double new_y = 0, moved = 0;
    for (size_t i = 0; i < n; ++i) {
        if (weight[i] <= 0.0f) continue;
        const float band_low = low[i] - mean_l, band_mid = mid[i] - low[i], fine = l[i] - mid[i];
        const float a = std::abs(fine);
        float fine2 = fine;
        if (a > p.knee) fine2 = std::copysign(p.knee + (a - p.knee) * (1.0f - (fine < 0.0f ? p.k_shadow : p.k_highlight)), fine);
        const float l2 = mean_l + band_low * (1.0f - p.k_low) + band_mid * (1.0f - p.k_mid) + fine2;
        const float d = std::clamp(l2 - l[i], -p.max_darken, p.max_brighten);
        ratio[i] = std::exp2(d);
        moved += std::abs(d);
        const float y = 0.2126f * lin[i * 3] + 0.7152f * lin[i * 3 + 1] + 0.0722f * lin[i * 3 + 2];
        new_y += y * ratio[i];
    }
    // keep the texture's mean linear luminance
    const float norm = new_y > 1e-9 ? static_cast<float>(sum_y / new_y) : 1.0f;
    const SrgbEncoder& encode = SrgbEncoder::get();      // linear -> 8-bit sRGB, exact rounding in the encoded domain
    out.assign(rgba, rgba + n * 4);
    for (size_t i = 0; i < n; ++i) {
        if (weight[i] <= 0.0f) continue;            // cut-out texels keep their colour (their alpha is unchanged anyway)
        const float k = ratio[i] * norm;
        float r = lin[i * 3] * k, g = lin[i * 3 + 1] * k, b = lin[i * 3 + 2] * k;
        const float m = std::max({r, g, b});
        if (m > 1.0f) { r /= m; g /= m; b /= m; }    // no clipping: keep the hue
        out[i * 4] = encode(r); out[i * 4 + 1] = encode(g); out[i * 4 + 2] = encode(b);
    }
    st.changed = true;
    st.mean_abs_stops = static_cast<float>(moved / sum_w);
    return done(true);
}

} // namespace gdl::scene_render
