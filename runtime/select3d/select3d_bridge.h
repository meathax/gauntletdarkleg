#pragma once
// Hand-over between the select-screen overlay (UI thread, select3d_overlay.cpp) and the hero renderer (presenter thread,
// select3d_renderer.cpp). No Direct3D, no ImGui. Thread-safe: one mutex, small copies.
#include "select_stage.h"

#include <cstdint>
#include <string>
#include <vector>

namespace gdl::select3d {

// The overlay texture id of the hero band (an id the presenter resolves through its OverlayTextureSource).
inline constexpr uint64_t kBandTextureId = 0x5E1EC7D000000001ull;

struct RenderSettings {             // the Enhancements the hero renderer follows (recreated when they change)
    int character_shading = 0;      // 0 off, 1 enhanced, 2 ultra
    int material_model = 0;         // 0 original, 1 pbr
    int pbr_texture_detail = 0;
    int environment_lighting = 0;
    int geometry_detail = 0;
    int anisotropy = 1;
    bool operator==(const RenderSettings& o) const {   // (the UI side builds as C++17)
        return character_shading == o.character_shading && material_model == o.material_model && pbr_texture_detail == o.pbr_texture_detail &&
               environment_lighting == o.environment_lighting && geometry_detail == o.geometry_detail && anisotropy == o.anisotropy;
    }
};

struct Request {
    uint64_t serial = 0;
    double time = 0;                 // host clock of the UI frame (seconds)
    std::string disk;                // the player's disk image
    uint32_t pic_w = 0, pic_h = 0;   // display pixels of the arcade picture (4:3, or stretched)
    struct Column { int cls = -1, colour = 0, level = 0; ColumnPose pose; };
    Column columns[4];
    RenderSettings settings;
};

struct Status {
    uint64_t serial = 0;             // request this texture shows
    double rendered_at = 0;          // host clock
    bool ready = false;              // the band texture exists and shows the columns below
    uint32_t width = 0, height = 0;  // band texture size (display pixels)
    int shown_class[4] = {-1, -1, -1, -1};   // per column: the class drawn (-1 none / failed)
    std::string error;
    double gpu_ms = 0;               // scene renderer GPU time of the newest finished frame
};

// The band of picture rows the heroes are drawn in (game rows, y down).
inline constexpr float kBandTop = 40.0f, kBandBottom = 310.0f;

void publish_request(const Request& request);      // UI thread
bool take_request(Request& out);                    // presenter thread: the newest request (false: none since last)
bool latest_request(Request& out);                  // presenter thread: the newest request, taken or not
void publish_status(const Status& status);          // presenter thread
Status status();                                    // UI thread
// The renderer is linked (the presenter registered it). False: the overlay leaves the arcade art alone.
bool renderer_available();
void set_renderer_available(bool available);
// The presenter thread drew a frame (OverlayTextureSource::frame) at this host time; 0 = never (no Direct3D 12 presenter).
void note_presenter_frame(double now);
double last_presenter_frame();
// Without the Direct3D 12 presenter (SDL presenter, headless runs) the UI thread draws the newest request itself and
// reads the band back (straight-alpha RGBA, ImGui byte order). Registered by the renderer; null when it is not linked.
using CpuRenderFn = bool (*)(std::vector<uint32_t>& rgba, uint32_t& w, uint32_t& h);
void set_cpu_renderer(CpuRenderFn fn);
CpuRenderFn cpu_renderer();

} // namespace gdl::select3d
