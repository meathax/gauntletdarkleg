// SPDX-License-Identifier: BSD-3-Clause
// Included in the generated raster TU after the pinned single-texel sampler.
// Native/default mode calls the pinned function directly and never enters here.
struct gdl_scanline_filter {
    // Pixels sharing one footprint: 8-pixel screen columns, or the whole scanline where it cannot change.
    static constexpr s32 none = -0x7fffffff, whole_line = none + 1;
    s32 block = none;
    unsigned taps;
    double step_s, step_t; // texels per tap
    s32 lod;
};
static rgbaint_t gdl_fetch_anisotropic(rasterizer_texture &texture,
    reg_texture_mode mode, const dither_helper &dither, s32 x,
    double s, double t, double w, s32 &lod, u8 bilinear_mask,
    double dsdx, double dsdy, double dtdx, double dtdy,
    double dwdx, double dwdy, unsigned maximum, gdl_scanline_filter &cache)
{
    const s32 native_lod = lod;
    const auto original = [&] {
        lod = native_lod;
        return texture.fetch_texel(mode, dither, x, s, t, w, lod, bilinear_mask);
    };
    const bool perspective = mode.enable_perspective();
    if (!std::isfinite(s) || !std::isfinite(t) || !std::isfinite(w) ||
        (perspective && w <= 0)) return original();
    const double scale = perspective ? w : 4294967296.0;
    // Each TMU has its own scanline cache. With a W gradient the footprint drifts slowly along the line:
    // evaluating it (two divisions, three square roots) for every pixel took a third of the software renderer's
    // time on water and floors, so eight neighbours share one. Constant W and affine UVs need one per line.
    if (cache.block != gdl_scanline_filter::whole_line && cache.block != (x >> 3)) {
        double sx, sy, tx, ty;
        if (perspective) {
#if defined(__SSE2__)
            // Evaluate S and T together, retaining double division and
            // the scalar operation order (no reciprocal approximation).
            const auto divisor = _mm_set1_pd(w);
            const auto uv = _mm_div_pd(_mm_set_pd(t, s), divisor);
            const auto dx = _mm_div_pd(_mm_sub_pd(_mm_set_pd(dtdx, dsdx),
                _mm_mul_pd(uv, _mm_set1_pd(dwdx))), divisor);
            const auto dy = _mm_div_pd(_mm_sub_pd(_mm_set_pd(dtdy, dsdy),
                _mm_mul_pd(uv, _mm_set1_pd(dwdy))), divisor);
            _mm_storel_pd(&sx, dx); _mm_storeh_pd(&tx, dx);
            _mm_storel_pd(&sy, dy); _mm_storeh_pd(&ty, dy);
#else
            const double u = s / w, v = t / w;
            sx = (dsdx - u * dwdx) / w;
            sy = (dsdy - u * dwdy) / w;
            tx = (dtdx - v * dwdx) / w;
            ty = (dtdy - v * dwdy) / w;
#endif
        } else {
            sx = dsdx / scale; sy = dsdy / scale;
            tx = dtdx / scale; ty = dtdy / scale;
        }
        const auto footprint = gdl::graphics::anisotropic_footprint(sx, sy, tx, ty, maximum);
        cache.block = !perspective || (dwdx == 0 && dwdy == 0) ? gdl_scanline_filter::whole_line : x >> 3;
        cache.taps = footprint.taps;
        if (cache.taps > 1) {
            cache.step_s = footprint.axis_s * footprint.major / cache.taps;
            cache.step_t = footprint.axis_t * footprint.major / cache.taps;
            cache.lod = fast_log2(footprint.minor, 0);
        }
    }
    const unsigned taps = cache.taps;
    if (taps <= 1) return original();
    const double step_s = cache.step_s * scale, step_t = cache.step_t * scale;
    const double midpoint = (taps - 1) * 0.5;
    const s32 selected_lod = cache.lod;
    const double coordinate_scale = 256.0 / scale;
    for (double endpoint : {-midpoint, midpoint}) {
        const double ss = (s + endpoint * step_s) * coordinate_scale;
        const double tt = (t + endpoint * step_t) * coordinate_scale;
        if (!(ss >= -2147483648.0 && ss < 2147483648.0 &&
              tt >= -2147483648.0 && tt < 2147483648.0)) return original();
    }
    // Project once for all taps. The affine sampler scales by 2^-24,
    // so this exact power-of-two shift preserves its 24.8 coordinates.
    // Clearing perspective also removes the cancelling W log2 terms.
    const double project = coordinate_scale * 16777216.0;
    const reg_texture_mode filtered_mode((mode.raw() | 6u) & ~1u);
    unsigned a = 0, r = 0, g = 0, b = 0;
    s32 center_lod = selected_lod;
    for (unsigned tap = 0; tap < taps; ++tap) {
        const double distance = double(tap) - midpoint;
        s32 tap_lod = selected_lod;
        const auto color = texture.fetch_texel(filtered_mode, dither, x,
            (s + distance * step_s) * project, (t + distance * step_t) * project, w, tap_lod, bilinear_mask);
        a += color.get_a(); r += color.get_r(); g += color.get_g(); b += color.get_b();
        center_lod = tap_lod;
    }
    lod = center_lod;
    // Exact division for every channel sum: numerator <= 4088 and
    // reciprocal error < 1/65536, below the smallest 1/16 step.
    static constexpr unsigned inv[] = {0, 0, 32768, 21846, 16384, 13108, 10923, 9363,
        8192, 7282, 6554, 5958, 5462, 5042, 4682, 4370, 4096};
    const auto average = [taps](unsigned sum) { return s32(((sum + taps / 2) * inv[taps]) >> 16); };
    return rgbaint_t(average(a), average(r), average(g), average(b));
}
