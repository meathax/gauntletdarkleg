// SPDX-License-Identifier: BSD-3-Clause
// Included in the generated raster TU after the pinned single-texel sampler.
// Native/default mode calls the pinned function directly and never enters here.
static rgbaint_t gdl_fetch_anisotropic(rasterizer_texture &texture,
    reg_texture_mode mode, const dither_helper &dither, s32 x,
    double s, double t, double w, s32 &lod, u8 bilinear_mask,
    double dsdx, double dsdy, double dtdx, double dtdy,
    double dwdx, double dwdy, unsigned maximum)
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
    double sx, sy, tx, ty;
    if (perspective) {
        const double u = s / w, v = t / w;
        sx = (dsdx - u * dwdx) / w;
        sy = (dsdy - u * dwdy) / w;
        tx = (dtdx - v * dwdx) / w;
        ty = (dtdy - v * dwdy) / w;
    } else {
        sx = dsdx / scale; sy = dsdy / scale;
        tx = dtdx / scale; ty = dtdy / scale;
    }
    const auto footprint = gdl::graphics::anisotropic_footprint(sx, sy, tx, ty, maximum);
    if (footprint.taps <= 1) return original();
    const double step_s = footprint.axis_s * footprint.major * scale / footprint.taps;
    const double step_t = footprint.axis_t * footprint.major * scale / footprint.taps;
    const double midpoint = (footprint.taps - 1) * 0.5;
    // Retain the original sampler's mip bias/dither/clamping. Compensate its
    // perspective LOD subtraction to select the minor-axis footprint mip.
    const s32 selected_lod = fast_log2(footprint.minor, 0) +
                            (perspective ? fast_log2(w, 32) : 0);
    const double coordinate_scale = 256.0 / scale;
    for (double endpoint : {-midpoint, midpoint}) {
        const double ss = (s + endpoint * step_s) * coordinate_scale;
        const double tt = (t + endpoint * step_t) * coordinate_scale;
        if (!(ss >= -2147483648.0 && ss < 2147483648.0 &&
              tt >= -2147483648.0 && tt < 2147483648.0)) return original();
    }
    const reg_texture_mode filtered_mode(mode.raw() | 6u);
    unsigned a = 0, r = 0, g = 0, b = 0;
    s32 center_lod = selected_lod;
    for (unsigned tap = 0; tap < footprint.taps; ++tap) {
        const double distance = double(tap) - midpoint;
        s32 tap_lod = selected_lod;
        const auto color = texture.fetch_texel(filtered_mode, dither, x,
            s + distance * step_s, t + distance * step_t, w, tap_lod, bilinear_mask);
        a += color.get_a(); r += color.get_r(); g += color.get_g(); b += color.get_b();
        center_lod = tap_lod;
    }
    lod = center_lod;
    const unsigned half = footprint.taps / 2;
    return rgbaint_t(s32((a + half) / footprint.taps), s32((r + half) / footprint.taps),
                     s32((g + half) / footprint.taps), s32((b + half) / footprint.taps));
}
