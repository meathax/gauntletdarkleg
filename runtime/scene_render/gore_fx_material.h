#pragma once
// Fluid material table for the next-generation gore effects (docs/NEXTGEN_GORE.md section 6.3). Header-only, no renderer state: colours are the vertex colours the gore draws already use
// (scene_gore_draw.inl), ageing is closed form in game time.
#include "scene/gore_fx.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gdl::scene_render {

struct FluidLook {
    float fresh[3];       // wet colour (vertex colour, before the scene light estimate)
    float dried[3];       // fully aged colour
    float gloss;          // 0..1 strength of the wet specular highlight while fresh
    float opacity;        // peak alpha of stains and airborne liquid
    float dry_time;       // seconds to dry when no GoreFxStainAge entry says otherwise
    float glow;           // luminous share (acid core only; blood never glows)
    float accent[3];      // fresh accent (infernal embers in demon blood, acid vapour tint); 0 = none
    bool additive;        // spectral residue: additive, fades instead of drying
};

inline const FluidLook& fluid_look(scene::GoreFluid fluid) {
    static const std::array<FluidLook, static_cast<size_t>(scene::GoreFluid::kCount)> table = {{
        // fresh                  dried                     gloss  opac  dry   glow  accent               additive
        {{0.36f, 0.016f, 0.014f}, {0.130f, 0.020f, 0.016f}, 0.90f, 0.92f, 15.f, 0.00f, {0.0f, 0.0f, 0.0f}, false},  // blood
        {{0.25f, 0.008f, 0.040f}, {0.095f, 0.010f, 0.022f}, 0.80f, 0.94f, 15.f, 0.00f, {1.0f, 0.34f, 0.05f}, false}, // demon
        {{0.24f, 0.095f, 0.040f}, {0.100f, 0.052f, 0.026f}, 0.35f, 1.00f, 26.f, 0.00f, {0.0f, 0.0f, 0.0f}, false},  // zombie
        {{0.30f, 0.560f, 0.080f}, {0.130f, 0.240f, 0.050f}, 0.85f, 0.62f, 18.f, 0.00f, {0.0f, 0.0f, 0.0f}, false},  // insect
        {{0.62f, 0.880f, 0.110f}, {0.280f, 0.400f, 0.060f}, 0.70f, 0.78f, 12.f, 0.22f, {0.55f, 1.0f, 0.25f}, false}, // acid
        {{0.58f, 0.310f, 0.050f}, {0.300f, 0.150f, 0.030f}, 0.95f, 0.84f, 40.f, 0.00f, {0.0f, 0.0f, 0.0f}, false},  // sap
        {{0.22f, 0.820f, 1.000f}, {0.000f, 0.000f, 0.000f}, 0.00f, 0.55f,  8.f, 1.00f, {0.0f, 0.0f, 0.0f}, true},   // spectral cyan
        {{0.62f, 0.280f, 1.000f}, {0.000f, 0.000f, 0.000f}, 0.00f, 0.55f,  8.f, 1.00f, {0.0f, 0.0f, 0.0f}, true},   // spectral violet
    }};
    const size_t i = std::min(static_cast<size_t>(fluid), table.size() - 1);
    return table[i];
}

// Dryness 0 (fresh) .. 1 (dry): fast at first, then levelling off, like the pool drying curve (gore_dryness).
inline float fluid_dryness(float age, float dry_time) {
    if (!(age > 0.0f)) return 0.0f;
    const float t = std::clamp(age / std::max(dry_time, 0.5f), 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t);
}

// Scene light estimate for unlit gore draws: the game's own pre-lit world shade scale (FrameState::shade[2]) and the
// level's clear colour put blood in the same light as the floor it lies on. Never below `floor` so that blood stays
// readable in the darkest dungeons (the highlight, not emission, carries it there).
inline float fluid_ambient(float prelit_scale, float floor_luma) {
    float a = prelit_scale > 0.0f && std::isfinite(prelit_scale) ? prelit_scale : 255.0f;
    if (a > 4.0f) a /= 255.0f;                       // FrameState::shade holds the 0..255 Voodoo scale
    a = std::clamp(a, 0.0f, 1.25f);
    return std::clamp(0.30f + 0.62f * a + 0.25f * floor_luma, 0.52f, 1.08f);
}

// Shaded colour of a fluid at a given dryness. `light` is the added colour of nearby destruction lights (already
// scaled), `ambient` the scene estimate. Returns rgb and writes the alpha factor (spectral residue fades as it ages).
inline void fluid_colour(scene::GoreFluid fluid, float dry, float ambient, const float light[3], float out[3], float& alpha) {
    const FluidLook& l = fluid_look(fluid);
    alpha = l.opacity;
    if (l.additive) {
        const float fade = 1.0f - dry;
        for (int k = 0; k < 3; ++k) out[k] = l.fresh[k] * fade;
        alpha *= fade;
        return;
    }
    for (int k = 0; k < 3; ++k) {
        const float base = l.fresh[k] + (l.dried[k] - l.fresh[k]) * dry;
        // light reflected by the pigment (dark liquids still catch a coloured flash), plus the acid's own faint core
        const float lit = base * ambient + std::min(base * 0.8f * light[k], 0.18f) + l.fresh[k] * l.glow * (1.0f - dry);
        out[k] = std::clamp(lit, 0.0f, 1.0f);
    }
}

// Wet specular colour added on top of a fresh fluid (view-dependent glint); 0 when dry or for spectral residue.
inline float fluid_gloss(scene::GoreFluid fluid, float dry) {
    const FluidLook& l = fluid_look(fluid);
    return l.additive ? 0.0f : l.gloss * (1.0f - dry) * (1.0f - dry);
}

} // namespace gdl::scene_render
