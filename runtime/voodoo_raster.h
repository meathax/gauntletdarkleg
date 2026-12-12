#include "state_archive.h"
// SPDX-License-Identifier: BSD-3-Clause
// Synchronous, framework-independent service around MAME0.289 Voodoo2 pixels.
// This is not a clocked PCI device. Status/FIFO-depth/vblank reads are rejected.
#pragma once
#include "glide_bridge.h"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace gdl::graphics {
class VoodooRaster {
public:
    enum class Surface { front, back, auxiliary };
    struct Layout {
        uint32_t rowpixels=64;
        uint32_t front=0,back=0x2000,auxiliary=0x4000;
        uint32_t lfb_stride_log2=10;
        int32_t yorigin=63;
    };
    struct DeviceLayout {
        uint32_t rowpixels=0;
        std::array<uint32_t,3> color_offsets={0,0,0};
        uint32_t auxiliary=0xffffffffu;
        uint8_t front_buffer=0,back_buffer=1;
        uint32_t lfb_stride_log2=10;
        int32_t yorigin=0;
    };
    VoodooRaster();
    ~VoodooRaster();
    VoodooRaster(const VoodooRaster&)=delete;
    VoodooRaster& operator=(const VoodooRaster&)=delete;
    // Explicit replay seed. GPU memory remains 2MiB FBI + 4MiB per TMU.
    void set_layout(const Layout&);
    Layout layout() const;
    // Exact device metadata, including power-on unconfigured pitch and triple
    // buffering. Invalid/unconfigured memory accesses still fail bounds checks.
    void set_device_layout(const DeviceLayout&);
    DeviceLayout device_layout() const;
    // FIFO register encoding: low8 register index, bits8..11 chip selects;
    // a zero chip mask selects all available chips as on Voodoo2.
    uint32_t write_register(uint16_t encoded_target,uint32_t value);
    uint32_t read_register(uint16_t byte_offset);
    void write_texture(uint32_t byte_offset,uint32_t value);
    void write_lfb(uint32_t byte_offset,uint32_t value,uint32_t mask=0xffffffffu);
    uint32_t read_lfb(uint32_t byte_offset);
    uint64_t replay(const glide::Packet&);
    void flush();
    struct RenderDiagnostics {
        uint64_t queued_units=0,serial_flushes=0,parallel_flushes=0,unsafe_serial_flushes=0;
        unsigned threads=1,anisotropy=1;
    };
    // Owner/simulation-thread only. Drain old work before changing options.
    // Threads: 0=automatic (up to4), 1=serial, 2..8=bounded host workers.
    // Anisotropy: 1=original sampler, 2/4/8/16=optional native texture filtering.
    // Host options never alter GPU operation costs or guest clock progression.
    void set_render_options(unsigned worker_threads,unsigned anisotropy);
    RenderDiagnostics render_diagnostics() const;
    // GPU renderer modes for triangles that arrive through the setup engine
    // (command-FIFO vertex packets, sDrawTriCMD). Every mode returns the same
    // operation cost and the same fbiPixelsIn as full software rendering: the
    // reference charges and counts covered span pixels before clipping and
    // before any test, and that count is obtained by RasterRenderer::span_pixels.
    //   full        software shades and stores every pixel (soft, both).
    //   tests_only  software runs the depth, chroma, alpha-mask and alpha tests
    //               and the depth write with the pinned rasteriser, but no fog,
    //               blending, dithering or colour store. fbiChromaFail,
    //               fbiZfuncFail, fbiAfuncFail and fbiPixelsOut keep the exact
    //               software values. Texturing is skipped when the alpha test
    //               provably passes.
    //   none        no pixel is touched; those four registers stop counting
    //               game triangles (docs/gpu_live.md).
    // Register-path triangles (triangleCMD/ftriangleCMD: the board
    // initialisation probes the guest reads back), fastfill and LFB writes
    // always keep full software pixels. skipped_triangles() counts triangles
    // whose colour was not produced; while it is non-zero an LFB colour read
    // no longer reflects those triangles.
    enum class PixelMode { full,tests_only,none };
    void set_pixel_mode(PixelMode mode);
    PixelMode pixel_mode() const;
    void set_pixel_work(bool enabled){set_pixel_mode(enabled?PixelMode::full:PixelMode::none);}
    bool pixel_work() const {return pixel_mode()==PixelMode::full;}
    uint64_t skipped_triangles() const;
    // HD HUD overlay (runtime/hud_overlay_queue.h): while set, setup triangles run as in tests_only (exact
    // statistics and cost, no colour store) whatever the pixel mode. Owner thread, around one vertex packet.
    void set_colour_suppressed(bool suppressed);
    // Setup triangles with a start or gradient outside the integer range of its
    // register (or a non-finite determinant). They are converted exactly as the
    // reference does (most negative integer) and drawn; never a stop.
    uint64_t setup_out_of_range_triangles() const;
    // Setup triangles with a vertex coordinate outside signed 12.4 or not
    // finite (saturated, all three vertices alike), and unclipped triangles
    // that would have left the framebuffer (clipped to it). Never a stop;
    // GDL_VOODOO_SETUP_LOG=FILE records each, GDL_VOODOO_SETUP_STOP=1 stops.
    uint64_t setup_saturated_triangles() const;
    uint64_t unclipped_clipped_triangles() const;
    // Clocked-device owner calls this when its real swap condition is satisfied.
    void complete_swap(uint32_t command,uint32_t elapsed_vblanks);
    uint8_t displayed_buffer() const;
    // Raw device metadata/backing store. These are not architectural reads and
    // do not synthesize status. bank0=FBI, bank1=TMU0, bank2=TMU1; index is a word.
    uint32_t register_value(unsigned bank,uint8_t index) const;
    // Raw signed64 setup fields, in source order: S/T/W starts, dS/dT/dW dx,
    // dS/dT/dW dy. These independent diagnostic reads have no bus side effects.
    std::array<int64_t,9> setup_parameters(unsigned bank) const;
    uint32_t setup_vertex_count() const;
    void set_device_register(uint8_t index,uint32_t value,bool recompute_layout=true);
    std::span<uint8_t> framebuffer_storage();
    std::span<const uint8_t> texture_storage(unsigned tmu) const;
    // Actual RGB565/depth values, row-major. No display/color-space conversion.
    std::vector<uint16_t> read_surface(Surface,uint32_t x,uint32_t y,uint32_t width,uint32_t height);
    const std::vector<uint8_t>& framebuffer_bytes();
    uint64_t draws() const;
    uint64_t swaps() const;
    void state(gdl::StateArchive& ar);
    std::vector<uint32_t> gpu_checkpoint();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
