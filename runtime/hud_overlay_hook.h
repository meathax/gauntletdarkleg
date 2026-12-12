// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// HD HUD overlay, rasteriser side (runtime/hud_overlay.h). Dependency free: the Voodoo raster library includes it.
//
// For every independent three-vertex setup packet, VoodooRaster offers the triangle and its current state to
// raster_triangle_hook. When the hook takes it (true) the triangle still runs the depth, alpha and chroma tests with
// the same cost and statistics, but stores no colour: the host draws it at output resolution instead. Guest state and
// timing never change. raster_swap_hook runs when a buffer swap completes (the drawn frame goes on screen).

#include <cstdint>

namespace gdl::hud_overlay {

struct RasterTriangle {
    float x[3], y[3];                  // screen pixels as the rasteriser sees them (before the y-origin flip)
    float oow[3], sow[3], tow[3];      // 1/w, s/w, t/w (one set: MBEmitTriangle sends S0/T0, which both TMUs use)
    uint32_t fbz_color_path, alpha_mode, fbz_mode, color0;
    uint32_t texture_mode, tlod, tex_base;   // the texture's TMU (tmu)
    uint32_t tmu;                      // 0, or 1 when TMU 0 passes TMU 1 through
    const uint32_t* ncc;               // the 12 words of the NCC table textureMode selects
    const uint8_t* tmem;               // that TMU's texture memory
    uint32_t tmem_size;
    uint64_t texture_writes;           // changes whenever texture memory is written
    int32_t yorigin;                   // y-origin flip: row = yorigin - y (fbzMode bit 17)
};

inline bool (*raster_triangle_hook)(const RasterTriangle& triangle) = nullptr;
inline void (*raster_swap_hook)() = nullptr;

} // namespace gdl::hud_overlay
