// Character material class maps (docs/NEXTGEN_OPTIONS_characters.md, option `character_shading`).
//
// One pass per character texture, run on the CPU when a character draw first uses the texture (derived at run time from the
// player's own texels; nothing of the game's data is stored or shipped). The result is a small RGBA8 map of the texture's own
// size: R skin, G metal, B hair / fur, A leather (cloth is what remains). The pixel shader samples it with the texture's own
// coordinates (bilinear, so every class weight falls off smoothly) and adds the texel-level extras (gem glints, strand
// direction) itself.
//
// What makes it more robust than judging each texel alone:
//   * local colour-family statistics: in a 7 x 7 window, how many texels share the texel's colour family (a broad painted area
//     against a thin streak), the value range of that family (a flat colour against a shaded ramp) and the pale glints near it
//     (a smooth gold hilt and a yellow top have the same texel colours, but only gold is painted as a ramp of amber shadow,
//     saturated body and cream highlight; a pale blade is thin and streaked, a cheek is broad and smooth).
//   * spatial coherence: a colour-aware 3 x 3 smoothing of the class weights removes speckle.
//   * identity priors from the game's own records (boss of the level, creature type): the Genie's blue skin, stone golems
//     (no metal), ghosts, furred and scaled creatures, bones. The prior is chosen per draw; maps are cached per texture and prior.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace charclass {

enum Prior : uint32_t { kNone = 0, kBlueSkin = 1, kStone = 2, kFur = 3, kHide = 4, kGhost = 5, kBone = 6, kPaleSkin = 7 };

inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smoothstep(float a, float b, float x) { const float t = clamp01((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
inline float band(float x, float a, float b, float soft) { return smoothstep(a - soft, a + soft, x) * (1.0f - smoothstep(b - soft, b + soft, x)); }

struct Hsv { float h, s, v; };    // h in degrees
inline Hsv to_hsv(float r, float g, float b) {
    const float hi = std::max(r, std::max(g, b)), lo = std::min(r, std::min(g, b)), d = hi - lo;
    float h = 0.0f;
    if (d > 1e-4f) {
        if (hi == r) h = (g - b) / d;
        else if (hi == g) h = (b - r) / d + 2.0f;
        else h = (r - g) / d + 4.0f;
        h = h / 6.0f + 1.0f;
        h = (h - std::floor(h)) * 360.0f;
    }
    return {h, d / std::max(hi, 1e-4f), hi};
}
inline float hue_diff(float a, float b) { const float d = std::fabs(a - b); return d > 180.0f ? 360.0f - d : d; }

struct Features {                // what the shader's texel rules used, per texel
    float h, s, v;               // of the softened colour
    float contrast, coherence, ridge, noisy;      // noisy: second differences as large as the first (grain, not a painted ramp)
    float avg_dark;              // how much darker than its surround the texel is (cavity)
};

struct Params {
    bool clamp_s = false, clamp_t = false;
    uint32_t prior = kNone;
};

inline void classify(const uint8_t* rgba, uint32_t w, uint32_t h, const Params& p, std::vector<uint8_t>& out,
                     std::vector<float>* = nullptr) {
    const int W = static_cast<int>(w), H = static_cast<int>(h), N = W * H;
    out.assign(static_cast<size_t>(N) * 4, 0);
    if (W < 2 || H < 2) return;
    auto wrap = [&](int x, int y) {
        x = p.clamp_s ? std::min(std::max(x, 0), W - 1) : ((x % W) + W) % W;
        y = p.clamp_t ? std::min(std::max(y, 0), H - 1) : ((y % H) + H) % H;
        return y * W + x;
    };
    std::vector<float> rgb(static_cast<size_t>(N) * 3), soft(static_cast<size_t>(N) * 3), luma(N);
    std::vector<uint8_t> solid(N);
    for (int i = 0; i < N; ++i) {
        for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = rgba[i * 4 + c] / 255.0f;
        luma[i] = 0.2126f * rgb[i * 3] + 0.7152f * rgb[i * 3 + 1] + 0.0722f * rgb[i * 3 + 2];
        solid[i] = rgba[i * 4 + 3] >= 128;
    }
    // soft colour: binomial 3 x 3 over the solid texels (a see-through neighbour does not bleed black into the edge)
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            float acc[3] = {0, 0, 0}, wsum = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int j = wrap(x + dx, y + dy);
                    if (!solid[j] && !(dx == 0 && dy == 0)) continue;
                    const float wt = (dx == 0 ? 2.0f : 1.0f) * (dy == 0 ? 2.0f : 1.0f);
                    for (int c = 0; c < 3; ++c) acc[c] += rgb[j * 3 + c] * wt;
                    wsum += wt;
                }
            for (int c = 0; c < 3; ++c) soft[(y * W + x) * 3 + c] = acc[c] / std::max(wsum, 1e-3f);
        }
    // texel features
    std::vector<Features> f(N);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const int i = y * W + x;
            float t[9];
            for (int q = 0; q < 9; ++q) t[q] = luma[wrap(x + q % 3 - 1, y + q / 3 - 1)];
            const float l = t[4];
            const float avg = (t[0] + t[1] + t[2] + t[3] + t[5] + t[6] + t[7] + t[8]) * 0.125f;
            float jxx = 0, jyy = 0, jxy = 0, contrast = 0;
            for (int c = 0; c < 4; ++c) {
                const int cx = c & 1, cy = c >> 1;
                const float a = t[cy * 3 + cx], b = t[cy * 3 + cx + 1], d = t[cy * 3 + cx + 3], e = t[cy * 3 + cx + 4];
                const float ux = (b - a + e - d) * 0.5f, uy = (d - a + e - b) * 0.5f;
                jxx += ux * ux; jyy += uy * uy; jxy += ux * uy;
                contrast += std::fabs(ux) + std::fabs(uy);
            }
            contrast *= 0.25f;
            const float tr = jxx + jyy;
            const float disc = std::sqrt(std::max((jxx - jyy) * (jxx - jyy) + 4.0f * jxy * jxy, 0.0f));
            const float coherence = tr > 4e-4f ? disc / tr : 0.0f;
            const float hxx = t[3] + t[5] - 2 * l, hyy = t[1] + t[7] - 2 * l, hxy = (t[8] + t[0] - t[2] - t[6]) * 0.25f;
            const float hm = (hxx + hyy) * 0.5f, hd = std::sqrt((hxx - hyy) * (hxx - hyy) * 0.25f + hxy * hxy);
            const float e1 = std::fabs(hm + hd), e2 = std::fabs(hm - hd);
            const float big = std::max(e1, e2), small = std::min(e1, e2);
            const float ridge = smoothstep(0.035f, 0.09f, big) * smoothstep(0.5f, 0.85f, (big - small) / std::max(big + small, 1e-4f));
            const Hsv c = to_hsv(soft[i * 3], soft[i * 3 + 1], soft[i * 3 + 2]);
            const float noisy = smoothstep(0.7f, 1.3f, big / std::max(contrast, 0.01f)) * smoothstep(0.03f, 0.07f, contrast);
            f[i] = {c.h, c.s, c.v, contrast, coherence, ridge, noisy, std::max(avg - l, 0.0f)};
        }
    // local colour-family statistics: in the 7 x 7 window, how many texels share this texel's colour family (a broad painted
    // area against a thin streak), the value range of that family (a flat colour against a shaded ramp) and the pale glints
    // near it (the white specular streak that gold and steel are painted with). The window cannot leak across a whole
    // texture the way a connected-region search does on these 16 to 64 texel textures.
    struct Local { float same, spread, glint, gold_ramp; };
    std::vector<Local> loc(N);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const int i = y * W + x;
            if (!solid[i]) { loc[i] = {0, 0, 0, 0}; continue; }
            const Features& u = f[i];
            const bool du = u.v < 0.18f, gu = !du && u.s < 0.16f;
            int n = 0, cells = 0;
            float vmin = 1.0f, vmax = 0.0f, glint = 0.0f;
            float ymin_s = 1.0f, ymax_s = 0.0f, ymin_v = 1.0f, ymax_v = 0.0f;
            const bool yel = u.s > 0.25f && u.v > 0.30f && u.h > 22.0f && u.h < 68.0f;
            for (int dy = -3; dy <= 3; ++dy)
                for (int dx = -3; dx <= 3; ++dx) {
                    const int j = wrap(x + dx, y + dy);
                    ++cells;
                    if (!solid[j]) continue;
                    const Features& v = f[j];
                    if (v.v > 0.88f && v.s < 0.45f) glint += 1.0f;
                    if (yel && v.s > 0.15f && v.v > 0.30f && v.h > 18.0f && v.h < 72.0f) {   // the yellow-amber family, shade to highlight
                        ymin_s = std::min(ymin_s, v.s); ymax_s = std::max(ymax_s, v.s); ymin_v = std::min(ymin_v, v.v); ymax_v = std::max(ymax_v, v.v);
                    }
                    const bool dv = v.v < 0.18f, gv = !dv && v.s < 0.16f;
                    bool same;
                    if (du || dv) same = du && dv;
                    else if (gu || gv) same = gu && gv;
                    else same = hue_diff(u.h, v.h) < 24.0f && std::fabs(u.s - v.s) < 0.35f;
                    if (!same) continue;
                    ++n; vmin = std::min(vmin, v.v); vmax = std::max(vmax, v.v);
                }
            // gold is painted as a ramp: amber shadow, saturated body, desaturated cream highlight; yellow cloth keeps one saturation
            const float ramp = yel ? smoothstep(0.28f, 0.48f, ymax_s - ymin_s) * smoothstep(0.18f, 0.38f, ymax_v - ymin_v) : 0.0f;
            loc[i] = {static_cast<float>(n) / static_cast<float>(cells), vmax - vmin, glint, ramp};
        }
    // per-texel raw scores, then the region blend
    std::vector<float> sk(N), me(N), ha(N), le(N);
    const uint32_t prior = p.prior;
    for (int i = 0; i < N; ++i) {
        if (!solid[i]) continue;
        const Features& q = f[i];
        const Local& g = loc[i];
        const float h = q.h, s = q.s, v = q.v;
        const float warm = std::max(band(h, 2.0f, 44.0f, 6.0f), band(h, 342.0f, 372.0f, 6.0f));
        const float yellow = band(h, 40.0f, 64.0f, 5.0f);
        // ---- skin
        const float s_hi = 0.62f + 0.28f * (1.0f - smoothstep(0.35f, 0.6f, v));
        const float s_lo = prior == kPaleSkin ? 0.03f : 0.14f;      // porcelain skin (the Drider) is barely saturated
        float skin_colour = warm * band(s, s_lo, s_hi, 0.06f) * smoothstep(0.16f, 0.30f, v);
        if (prior == kBlueSkin) {          // the Genie: blue (and cyan / violet) skin; the gold stays gold
            const float blue = band(h, 170.0f, 265.0f, 10.0f) * band(s, 0.05f, 0.85f, 0.03f) * smoothstep(0.18f, 0.34f, v);
            skin_colour = std::max(skin_colour * 0.5f, blue);
        }
        // pale, low-saturation beige: a blade or bone rather than a cheek unless the region is broad and smooth
        const float pale = 1.0f - smoothstep(0.16f, 0.28f, s);
        const float broad = smoothstep(0.25f, 0.6f, g.same) * (1.0f - smoothstep(0.03f, 0.08f, q.contrast));
        float skin = skin_colour * (1.0f - (prior == kPaleSkin ? 0.0f : pale) * (1.0f - broad) * smoothstep(0.55f, 0.8f, v));
        skin *= 0.55f + 0.45f * smoothstep(0.04f, 0.2f, g.same);      // a lone dot is not skin
        // ---- leather: very dark warm brown
        float leather = band(h, 8.0f, 46.0f, 6.0f) * smoothstep(0.32f, 0.50f, s) * (1.0f - smoothstep(0.16f, 0.28f, v)) * smoothstep(0.04f, 0.08f, v);
        // ---- hair / fur
        const float hair_colour = std::max(std::max(1.0f - smoothstep(0.14f, 0.26f, v), band(h, 0.0f, 62.0f, 6.0f) * smoothstep(0.18f, 0.36f, s)),
                                           smoothstep(0.62f, 0.85f, v) * (1.0f - smoothstep(0.12f, 0.25f, s)));
        const float grey_strokes = (1.0f - smoothstep(0.12f, 0.25f, s)) * smoothstep(0.5f, 0.8f, q.coherence) * smoothstep(0.04f, 0.10f, q.contrast) * smoothstep(0.4f, 0.7f, v);
        // saturated bright yellow is brass or a yellow top, not blond hair (blond is paler and less saturated)
        const float not_hair_yellow = 1.0f - smoothstep(0.58f, 0.75f, s) * smoothstep(0.50f, 0.70f, v) * band(h, 36.0f, 66.0f, 6.0f);
        // grain in white, grey or pale texels reads as hair even where no single strand is resolved
        const float grain_hair = q.noisy * (1.0f - smoothstep(0.12f, 0.25f, s)) * smoothstep(0.45f, 0.75f, v) * 0.8f;
        float hair = std::max(std::max(hair_colour * q.ridge * not_hair_yellow, grey_strokes * 0.25f), grain_hair) * (1.0f - skin_colour * 0.6f);
        // ---- metal: painted steel (grey with highlights), pale blades, gold
        const float grey = 1.0f - smoothstep(0.10f, 0.24f, s);
        float grey_metal = grey * smoothstep(0.20f, 0.40f, v) * (1.0f - smoothstep(0.88f, 0.99f, v)) * smoothstep(0.015f, 0.06f, q.contrast) *
                           (1.0f - smoothstep(0.10f, 0.20f, q.contrast)) * 0.92f;
        // texture level: a flat grey region is plain grey cloth or stone; steel is painted with a value ramp and highlights
        const float ramp = smoothstep(0.14f, 0.34f, g.spread);
        grey_metal *= (0.35f + 0.65f * ramp) * (1.0f - 0.8f * q.noisy);       // grain is hair or fur, not plate
        // a pale warm streak (blade): thin or streaked, low saturation, bright
        const float blade = band(h, 0.0f, 70.0f, 10.0f) * (1.0f - smoothstep(0.16f, 0.30f, s)) * smoothstep(0.50f, 0.75f, v) *
                            std::max(1.0f - smoothstep(0.2f, 0.45f, g.same), smoothstep(0.035f, 0.08f, q.contrast)) * (1.0f - broad);
        // gold: a saturated yellow-amber region that ramps from dark amber to a pale glint; a flat yellow top has no ramp
        const float gold_region = std::max(g.gold_ramp, smoothstep(0.26f, 0.50f, g.spread) * smoothstep(0.5f, 2.5f, g.glint));
        const float gold_colour = band(h, 30.0f, 66.0f, 5.0f) * smoothstep(0.30f, 0.50f, s) * smoothstep(0.30f, 0.50f, v);
        const float gold_texel = gold_colour * smoothstep(0.06f, 0.14f, q.contrast) * (1.0f - smoothstep(0.55f, 0.85f, q.coherence));
        const float gold = std::max(gold_texel, gold_region * gold_colour);
        float metal = std::max(std::max(grey_metal, blade * 0.85f), gold) * (1.0f - q.ridge * 0.7f * (1.0f - gold));
        hair *= 1.0f - std::max(gold, blade * 0.85f);          // a painted highlight streak on gold or a blade is not a strand
        // the strongest of hair and metal take precedence over skin, and skin over leather (as the texel rules always did)
        { const float top = std::max(hair, metal); skin *= 1.0f - top; leather *= (1.0f - top) * (1.0f - skin); }
        // ---- identity priors
        switch (prior) {
            case kStone: case kGhost: skin = leather = hair = metal = 0.0f; break;
            case kBone: skin *= 0.1f; hair *= 0.3f; metal *= 0.25f; break;      // bone is pale and grey, not steel

            case kFur: {
                // fur is the body: white, grey, ice-blue or brown low-contrast texels; the face keeps its skin
                const float fur = std::max(smoothstep(0.30f, 0.6f, v) * (1.0f - smoothstep(0.30f, 0.50f, s)), band(h, 8.0f, 50.0f, 8.0f) * smoothstep(0.15f, 0.4f, s) * (1.0f - smoothstep(0.55f, 0.8f, s)));
                hair = std::max(hair, fur * (0.55f + 0.45f * q.ridge)) * (1.0f - skin * 0.5f);
                metal = 0.0f; leather *= 0.5f;
                break;
            }
            case kHide: {               // scales and hide: the glossy leather lobe instead of subsurface skin
                const float scale = std::max(skin_colour, band(h, -15.0f, 30.0f, 8.0f) * smoothstep(0.35f, 0.6f, s) * smoothstep(0.12f, 0.3f, v));
                leather = std::max(leather, scale * 0.9f);
                skin *= 0.25f; metal *= 0.3f; hair *= 0.4f;
                break;
            }
            default: break;
        }
#ifdef CHAR_TRACE
        if (i == CHAR_TRACE) std::fprintf(stderr, "texel %d h %.1f s %.2f v %.2f warm %.2f skin_colour %.2f skin %.2f leather %.2f hair %.2f metal %.2f region area %d s %.2f spread %.2f\n", i, h, s, v, warm, skin_colour, skin, leather, hair, metal, g.same, g.spread, g.glint);
#endif
        if (prior == kBlueSkin) metal *= 1.0f - band(h, 170.0f, 265.0f, 10.0f) * smoothstep(0.05f, 0.12f, s);
        sk[i] = clamp01(skin); me[i] = clamp01(metal); ha[i] = clamp01(hair); le[i] = clamp01(leather);
    }
    std::vector<float> o0(sk), o1(me), o2(ha), o3(le);
    // colour-aware 3 x 3 smoothing, then normalisation so the four weights never exceed one
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const int i = y * W + x;
            if (!solid[i]) continue;
            float acc[4] = {0, 0, 0, 0}, wsum = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int j = wrap(x + dx, y + dy);
                    if (!solid[j]) continue;
                    float d2 = 0;
                    for (int c = 0; c < 3; ++c) { const float d = soft[i * 3 + c] - soft[j * 3 + c]; d2 += d * d; }
                    const float wt = (dx == 0 ? 2.0f : 1.0f) * (dy == 0 ? 2.0f : 1.0f) * std::exp(-d2 * 14.0f);
                    acc[0] += o0[j] * wt; acc[1] += o1[j] * wt; acc[2] += o2[j] * wt; acc[3] += o3[j] * wt; wsum += wt;
                }
            float v[4];
            for (int c = 0; c < 4; ++c) v[c] = acc[c] / std::max(wsum, 1e-4f);
            v[2] = 0.5f * v[2] + 0.5f * o2[i];           // strands survive the smoothing
            const float sum = v[0] + v[1] + v[2] + v[3];
            const float norm = sum > 1.0f ? 1.0f / sum : 1.0f;
            for (int c = 0; c < 4; ++c) out[static_cast<size_t>(i) * 4 + c] = static_cast<uint8_t>(clamp01(v[c] * norm) * 255.0f + 0.5f);
        }
    for (int i = 0; i < N; ++i) if (!solid[i]) { out[i * 4 + 0] = out[i * 4 + 1] = out[i * 4 + 2] = out[i * 4 + 3] = 0; }
}

inline uint64_t texel_hash(const uint8_t* rgba, size_t bytes) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < bytes; ++i) { h ^= rgba[i]; h *= 1099511628211ull; }
    return h;
}

}  // namespace charclass
