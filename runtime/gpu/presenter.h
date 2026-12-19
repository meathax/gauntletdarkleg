// SPDX-License-Identifier: BSD-3-Clause
// Presenter: owns the swap chain on the game window and shows the picture
// from its own thread, at the display's cadence, without a CPU read-back.
// This header has no Direct3D or Windows types: the UI side (platform.cpp)
// includes it; the Direct3D side of the interface is presenter_stages.h.
//
//   simulation thread --records--> Voodoo renderer thread --GPU copy--> SourceExchange
//   main thread: window events, settings, Dear ImGui draw lists --------> Presenter (commands)
//   presenter thread, per displayed frame:
//       for display time T ask the source for an image
//       -> upscaler stage -> post stage (scaling / CRT chain) -> overlay -> Present
//
// docs/gpu_live.md describes the design and the hooks for the other modules.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gdl::gpu {
enum class ScaleFilter : uint8_t { nearest,linear,sharp_bilinear };
enum class AspectMode : uint8_t { original_4_3,stretch };
enum class SyncMode : uint8_t {
    vsync,      // Present(1): one image per refresh, no tearing
    immediate,  // Present(0) with tearing allowed when the system supports it
    vrr         // Present(0) + tearing flag, paced by the source: the display follows (G-SYNC/FreeSync)
};
// Back-buffer encoding (docs/gpu_live.md "Round 5"). hdr10: R10G10B10A2, ST.2084 PQ, BT.2020;
// scrgb: R16G16B16A16_FLOAT, linear BT.709, 1.0 = 80 nits. An HDR request falls back to sdr8 when
// the display the window is on does not have Windows HDR switched on (DisplayInfo::output_note).
enum class OutputFormat : uint8_t { sdr8,hdr10,scrgb };

struct PresentOptions {
    SyncMode sync=SyncMode::vsync;
    unsigned frame_cap=0;             // presents per second, 0 = none
    AspectMode aspect=AspectMode::original_4_3;
    bool integer_scaling=false;
    // Ambient light (settings ambient_light): the black bars beside a 4:3 picture (or a 4:3 2D screen in widescreen) get a soft,
    // time-smoothed glow of the picture's edge colours. No picture art is ever drawn outside the 4:3 area (2026-11-26); a 2D
    // screen (the game's art covering the whole 4:3 frame) keeps everything beside it black (2026-11-30).
    bool ambient_light=false;
    ScaleFilter filter=ScaleFilter::linear;
    float gamma=1.0f,scanline_strength=0.0f,sharpness=0.0f;
    // Picture controls (settings saturation 0..2, brightness -1..1, contrast 0..2); neutral = unchanged. The
    // built-in scaling and the post stage (RenderTarget::adjust) apply them in the same order as the post chain.
    float saturation=1.0f,brightness=0.0f,contrast=1.0f;
    // Colour-blind assist (settings colour_assist, runtime/colour_assist.h): a 3x3 matrix in linear light on the final
    // picture and the 2D layer (and the post chain's output). hud_opacity: the 2D layer over a 3D scene in play, 0.4..1.
    bool colour_assist=false;
    std::array<float,9> colour_matrix{{1,0,0,0,1,0,0,0,1}};
    float hud_opacity=1.0f;
    OutputFormat format=OutputFormat::sdr8;
    // HDR: SDR white (1.0) is shown at hdr_paper_white nits, values are limited to hdr_peak nits;
    // the SDR picture is linearised with gamma 2.2 (or the sRGB curve). The same encode as the
    // post stage (docs/post_chain.md "HDR"); the PC menu is encoded the same way.
    float hdr_paper_white=200.0f,hdr_peak=1000.0f;
    bool hdr_srgb_decode=false;
};

// Dear ImGui frame, copied on the main thread (the context is not thread safe
// and 1.92 textures change between frames) and drawn by the presenter thread.
// Vertices are ImDrawVert: float x,y,u,v; uint32 rgba (20 bytes).
struct OverlayCommand {
    float clip[4];                    // x1,y1,x2,y2 in display coordinates
    uint64_t texture=0;
    uint32_t index_count=0,index_offset=0,vertex_offset=0;
};
struct OverlayTexture {
    uint64_t id=0;
    uint32_t width=0,height=0;        // 0 by 0: destroy
    std::vector<uint32_t> rgba;       // whole texture
};
struct OverlayFrame {
    float display_pos[2]={0,0},display_size[2]={0,0};
    std::vector<uint8_t> vertices;    // 20 bytes each
    std::vector<uint16_t> indices;
    std::vector<OverlayCommand> commands;
    std::vector<OverlayTexture> textures;   // creations/updates to apply before drawing
    bool hud_only=false;              // in-game HUD only (no menu): a frame generator keeps running, this as its UI layer
};

struct DisplayInfo {
    std::string adapter,output;
    uint32_t width=0,height=0;        // of the display the window is on
    double refresh_hz=0;
    bool hdr_supported=false,hdr_active=false,tearing_supported=false;
    float max_luminance=0,min_luminance=0,max_full_frame_luminance=0;
    unsigned bits_per_color=0;
    // What the presenter does with the request: "sdr8", "hdr10", "scrgb"; note = why an HDR request
    // was not honoured (empty when it was, or when SDR was asked for).
    std::string output_mode="sdr8",output_note;
    std::string fullscreen="borderless";      // "borderless", "exclusive" or "exclusive (failed: ...)"
};
struct PresentStatistics {
    uint64_t presents=0;              // Present calls that succeeded
    uint64_t new_images=0;            // presents that showed an image not shown before
    uint64_t repeats=0;               // presents of an image already shown (menu, idle)
    uint64_t source_images=0;         // images the source produced
    uint64_t dropped_images=0;        // produced but replaced before they were shown
    uint64_t late_presents=0;         // interval above 1.5 times the expected one
    uint64_t resizes=0,device_errors=0,cpu_uploads=0;
    // From DXGI frame statistics (what the display did, not when Present was
    // called): display refreshes between two consecutive new images.
    // Index 0 unused, 1..6 refreshes, 7 = seven or more. Vsync only.
    uint64_t refresh_histogram[8]={};
    uint64_t burst_images=0;          // source images that arrived less than 8 ms after the previous one
    uint64_t deepest_queue=0;         // most images that waited at once
    double mean_interval_ms=0,max_interval_ms=0;
    // Present-to-present interval histogram: <2, <4, <6, <8.5, <12.5, <17.5, <25, <35, <50, >=50 ms.
    static constexpr unsigned buckets=10;
    uint64_t histogram[buckets]={};
    uint32_t back_buffer_width=0,back_buffer_height=0,image_width=0,image_height=0;
    std::string swap_chain;           // "plain flip-discard", ...
};

class Presenter {
public:
    virtual ~Presenter()=default;
    // ---- any thread (normally the main thread). None of these waits for the GPU.
    virtual void resize(uint32_t width,uint32_t height)=0;     // new client size in pixels
    virtual void display_changed()=0;                          // moved to another display / mode switch
    virtual void set_minimised(bool minimised)=0;              // nothing is visible: sources are drained, not drawn at full rate
    virtual void set_options(const PresentOptions&)=0;
    // Source A in software mode: the frame's pixels (R,G,B,A bytes). Copied.
    virtual void submit_cpu_image(const uint32_t* rgba,uint32_t width,uint32_t height,uint64_t sequence)=0;
    // Newest ImGui frame, replacing one not yet shown; null removes the overlay.
    virtual void set_overlay(std::unique_ptr<OverlayFrame> frame)=0;
    // True once the Voodoo renderer has handed over an image on the GPU: CPU
    // images are then ignored (they are the same picture, a scanout later).
    virtual bool gpu_source_active() const=0;
    // False after an unrecoverable error (device removed, swap chain lost): the
    // caller falls back to its own presentation. error() says why.
    virtual bool healthy() const=0;
    virtual std::string error() const=0;
    virtual DisplayInfo display() const=0;
    virtual PresentStatistics statistics() const=0;
    // Diagnostic: write the next presented back buffer to a PPM file (one GPU
    // read-back, on request only). Returns false if no frame was presented within the timeout.
    // A path ending in ".raw" gets the unconverted back-buffer rows instead (any format):
    // a text line "GDLBB width height dxgi_format bytes_per_row" and a line feed, then the rows.
    virtual bool capture_back_buffer(const std::string& ppm_path,unsigned timeout_ms=2000)=0;
};

struct PresenterCreate {
    void* hwnd=nullptr;               // HWND of the game window (no other renderer may present to it)
    uint32_t width=0,height=0;        // client size in pixels
    PresentOptions options;
    // Tests only: no window and no swap chain; the back buffers are ordinary textures, Present is
    // skipped, everything else (stages, overlay, HDR encode, capture) runs as with a window.
    // offscreen_display_hdr says whether the simulated display has Windows HDR switched on.
    bool offscreen=false;
    bool offscreen_display_hdr=false;
};
// Registered by the Direct3D 12 module when it is linked (Windows, with
// runtime/gpu/presenter.cpp). Null otherwise: the caller keeps its own path.
struct PresenterApi {
    std::unique_ptr<Presenter> (*create)(const PresenterCreate&,std::string* error);
};
inline std::atomic<const PresenterApi*> presenter_api{nullptr};
}
