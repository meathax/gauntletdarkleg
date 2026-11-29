// SPDX-License-Identifier: BSD-3-Clause
// Where the picture and its 2D layer (HUD, text, 2D screens) go on the target. Pure arithmetic, no Direct3D: the
// presenter (builtin_post and composite_layer) and tests/hud_layout_tests.cpp use these functions, so the matrix test
// checks the layout the presenter really applies. docs/pc_graphics_options.md "HUD centring".
//
// The rule (user requirement 2026-11-24): with the HUD in its 4:3 layout (layer_aspect > 0, widescreen) the HUD is
// ALWAYS centred in the target's picture rectangle and covers the picture's full height; the extra width at the left
// and right is the wide 3D picture itself. The layer rectangle is derived from the picture rectangle, never from the
// window, so a picture whose shape differs from the window's (fixed shape, letterbox) keeps HUD and 3D band aligned.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gdl::gpu::hud_layout {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float centre_x() const { return x + w * 0.5f; }
    float centre_y() const { return y + h * 0.5f; }
};

struct PictureInput {
    uint32_t target_w = 0, target_h = 0;   // back buffer
    uint32_t image_w = 0, image_h = 0;     // valid region of the picture
    uint32_t base_w = 0, base_h = 0;       // arcade size of the picture (integer scaling grid); 0 = image size
    float image_aspect = 0;                // shape the picture is meant to have (0 = 4:3)
    bool integer_scaling = false;
    bool fit_shape = true;                 // AspectMode::original_4_3 (false: stretch)
    bool hud_4_3 = false;                  // layer present with layer_aspect > 0.1
};

// The rectangle the picture gets on the target. Identical to the presenter's earlier arithmetic, except that with the
// HUD in its 4:3 layout a stretch that would change the picture's shape (window shape != picture shape) fits instead:
// stretching the wide picture would stretch the HUD with it.
inline Rect picture_rect(const PictureInput& in) {
    float w = float(in.target_w), h = float(in.target_h);
    const uint32_t bw = in.base_w ? in.base_w : in.image_w, bh = in.base_h ? in.base_h : in.image_h;
    const float shape = in.image_aspect > 0.1f ? in.image_aspect : 4.0f / 3.0f;
    bool fit = in.fit_shape;
    if (!fit && in.hud_4_3) {
        const float window = float(in.target_w) / float(std::max<uint32_t>(in.target_h, 1));
        fit = std::fabs(window - shape) > 0.004f * shape;
    }
    if (in.integer_scaling && !in.hud_4_3) {
        const unsigned multiple = bw && bh ? std::min(in.target_w / bw, in.target_h / bh) : 0u;
        const float scale = multiple >= 1 ? float(multiple) : std::min(w / float(std::max(bw, 1u)), h / float(std::max(bh, 1u)));
        w = float(bw) * scale; h = float(bh) * scale;
    } else if (fit) {
        const float scale = std::min(w / shape, h);
        w = shape * scale; h = scale;
        // shape * (w / shape) can land a hair above the target: floor() of the margin then gave -1 (a one pixel shift)
        if (std::fabs(w - float(in.target_w)) < 1e-2f) w = float(in.target_w);
        if (std::fabs(h - float(in.target_h)) < 1e-2f) h = float(in.target_h);
    }
    if (in.hud_4_3) {
        // equal margins at both sides: the picture (and with it the centred HUD) gets the target's parity, at most one pixel smaller
        const auto parity = [](float v, uint32_t like) { const long a = std::lround(v); return float(((a ^ long(like)) & 1) ? a - 1 : a); };
        w = std::min(float(in.target_w), parity(w, in.target_w));
        h = std::min(float(in.target_h), parity(h, in.target_h));
    }
    Rect r;
    r.w = w; r.h = h;
    r.x = std::floor((float(in.target_w) - w) * 0.5f);
    r.y = std::floor((float(in.target_h) - h) * 0.5f);
    return r;
}

struct LayerInput {
    uint32_t layer_w = 0, layer_h = 0;     // texels
    float layer_aspect = 0;                // > 0.1: the 4:3 layout
    float image_aspect = 0;                // shape of the picture the layer belongs to
    bool integer = false;                  // hud_scale=integer: whole multiples of the layer's own size
};

// Largest value <= v that has the parity of `like` (a centred rectangle then has equal margins to the pixel).
inline float same_parity(float v, float like) {
    const long a = std::lround(v), b = std::lround(like);
    return float(((a ^ b) & 1) ? a - 1 : a);
}

// The 2D layer's rectangle inside the picture rectangle `p`.
inline Rect layer_rect(const Rect& p, const LayerInput& in) {
    Rect r = p;
    const bool hud_4_3 = in.layer_aspect > 0.1f;
    if (hud_4_3) {
        // the centred full-height part of the picture of the layer's shape (the 4:3 columns of a wide picture)
        const float shape = in.image_aspect > 0.1f ? in.image_aspect : 4.0f / 3.0f;
        r.w = std::min(p.w, same_parity(std::round(p.w * in.layer_aspect / shape), p.w));
        r.h = p.h;
        // an output-resolution layer (hud_style high_res) that is within a pixel or two of the band: 1:1 texels, no resampling blur
        if (!in.integer && in.layer_w && std::fabs(r.w - float(in.layer_w)) <= 2.0f && std::lround(in.layer_w) % 2 == std::lround(p.w) % 2) r.w = std::min(p.w, float(in.layer_w));
        r.x = p.x + (p.w - r.w) * 0.5f;
        r.y = p.y;
    }
    if (in.integer && in.layer_w && in.layer_h) {
        const float multiple = std::max(1.0f, std::floor(std::min(r.w / float(in.layer_w), r.h / float(in.layer_h))));
        const float lw = float(in.layer_w) * multiple, lh = float(in.layer_h) * multiple;
        r.x = r.x + std::floor((r.w - lw) * 0.5f);
        r.y = r.y + std::floor((r.h - lh) * 0.5f);
        r.w = lw; r.h = lh;
    } else {
        r.x = std::floor(r.x); r.y = std::floor(r.y);
    }
    return r;
}

}  // namespace gdl::gpu::hud_layout
