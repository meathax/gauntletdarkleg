// SPDX-License-Identifier: BSD-3-Clause
// Included in the generated rasterizer. Keep the TMU's own alpha for cutouts, tests and blending.
static void gdl_outfit_rgb(const gdl::outfits::Image& image, rgbaint_t& texel, reg_texture_mode mode,
                           double s, double t, double w, s32 lod)
{
    if (mode.enable_perspective()) {
        if (w <= 0) return;
        const double inv_w = 1.0 / w;
        s *= inv_w;
        t *= inv_w;
        lod -= fast_log2(w, 32);
    } else {
        constexpr double inv_2p32 = 1.0 / 4294967296.0;
        s *= inv_2p32;
        t *= inv_2p32;
    }
    // Start two levels above the original texture. Use the unclamped footprint so that
    // close-ups see the full 4x detail and distant heroes do not shimmer.
    const int level = std::clamp(((lod + 128) >> 8) + 2 - int(image.lod), 0, int(image.levels.size()) - 1);
    const auto& mip = image.levels[level];
    const double scale = 4.0 / double(1u << (image.lod + level));
    s = s * scale - 0.5;
    t = t * scale - 0.5;
    if (!(std::abs(s) < 2147483646.0 && std::abs(t) < 2147483646.0)) return;
    const double fx_floor = std::floor(s), fy_floor = std::floor(t);
    const int x = int(fx_floor), y = int(fy_floor);
    auto coord = [](int a, unsigned extent, bool clamp) {
        return clamp ? unsigned(std::clamp(a, 0, int(extent) - 1)) : unsigned(a) & (extent - 1);
    };
    const auto x0 = coord(x, mip.w, mode.clamp_s()), x1 = coord(x+1, mip.w, mode.clamp_s());
    const auto y0 = coord(y, mip.h, mode.clamp_t()) * mip.w, y1 = coord(y+1, mip.h, mode.clamp_t()) * mip.w;
    const auto& p = mip.pixels;
    const unsigned sf = std::min(255u, unsigned(std::max(0.0, (s - fx_floor) * 256.0)));
    const unsigned tf = std::min(255u, unsigned(std::max(0.0, (t - fy_floor) * 256.0)));
    rgbaint_t colour;
    colour.bilinear_filter_rgbaint(p[y0+x0], p[y0+x1], p[y1+x0], p[y1+x1], sf, tf);
    colour.merge_alpha16(texel);
    texel = colour;
}
