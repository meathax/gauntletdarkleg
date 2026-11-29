// SPDX-License-Identifier: BSD-3-Clause
// Direct3D 12 Voodoo2 renderer backend (offline prototype).
#pragma once
#include "voodoo_state.h"
#include <memory>
#include <string>
#include <vector>

namespace gdl::gpu {
class GpuBackend : public Backend {
public:
    virtual void reset()=0;
    // Framebuffer size at 1x (row pitch by rows). Recreates the render targets when it changes.
    virtual void set_dimensions(uint32_t width,uint32_t height)=0;
    // Flushes pending draws and returns colour buffer `index` as RGBA8
    // (R in the low byte), width*scale by height*scale, framebuffer row order.
    virtual std::vector<uint32_t> read_color(uint32_t index)=0;
    // The alpha byte is a tag from the last colour write: bit0 dithering was
    // enabled, bit1 2x2 matrix, bit2 fastfill row order (dither row = yorigin-row).
    virtual uint32_t target_width() const=0;   // 1x
    virtual uint32_t target_height() const=0;
    // Live presentation. latch_scanout converts rows first..last (1x, display
    // order) of colour buffer `front` to display RGBA (RGB565 store, dither,
    // CLUT) into the scanout image; it is queued like a draw. read_scanout
    // waits for the GPU and returns the scanout image cropped to
    // width*scale by height*scale, bytes R,G,B,A with A = 255.
    virtual void latch_scanout(uint32_t front,uint32_t first_row,uint32_t last_row,bool blank,
        const uint8_t* clut128,uint32_t yorigin)=0;
    virtual void read_scanout(uint32_t width,uint32_t height,std::vector<uint32_t>& rgba)=0;
    // Presentation without a CPU copy: copies the scanout image (width*scale by
    // height*scale) into a texture of the shared source exchange
    // (gpu_context.h) and makes it the newest image. Does not wait for the GPU.
    virtual void publish_scanout(uint32_t width,uint32_t height,uint64_t sequence,uint64_t bus_ticks,uint64_t refresh_attoseconds)=0;
    virtual unsigned scale() const=0;
    virtual void finish()=0;
    virtual std::string statistics() const=0;
};
// exact: emulate the dithered RGB565 framebuffer and its blending read-back bit for bit
// (one destination copy per blended triangle; verification mode, slow by design).
std::unique_ptr<GpuBackend> create_d3d12_backend(unsigned scale,bool warp,bool exact);
}
