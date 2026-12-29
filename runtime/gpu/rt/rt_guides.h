#pragma once
// Hand-over between the ray-traced lighting of the scene renderer and DLSS Ray Reconstruction in the upscaler module
// (runtime/upscale). Header-only, so neither side links the other.
//
//   upscaler (DLSS active, Ray Reconstruction available):  request_ray_reconstruction(true)
//   scene renderer, next frames: skips its own denoiser, composites the noisy one-sample lighting and publishes its guide
//     buffers with publish();
//   upscaler, same frame: take() returns them when they are newer than the last ones taken -> DLSS-RR, else DLSS-SR.
// The resources stay owned by the renderer and are valid until its next render() (the presenter records both on one
// queue in this order). docs/raytracing.md section 3.

#include <atomic>
#include <cstdint>
#include <mutex>

struct ID3D12Resource;

namespace gdl::rt {

struct RrGuides {
    const void* owner = nullptr;              // publishing SceneRenderer (clear(owner) only clears its own guides)
    ID3D12Resource* normals = nullptr;        // R16G16B16A16_FLOAT: world-space shading normal xyz, roughness in w (1)
    ID3D12Resource* diffuse_albedo = nullptr; // R8G8B8A8_UNORM: base texel colour (before the light map)
    ID3D12Resource* specular_albedo = nullptr;// R8G8B8A8_UNORM: 0 (the game has no specular materials)
    uint32_t normals_state = 0, diffuse_state = 0, specular_state = 0;   // D3D12_RESOURCE_STATES after render()
    float world_to_view[16] = {};             // row-major, column vectors (view = M * world), the game's view matrix
    uint32_t width = 0, height = 0;
    uint64_t serial = 0;                      // increases with every publish
};

namespace detail {
inline std::atomic<bool> g_rr_requested{false};
inline std::mutex g_mutex;
inline RrGuides g_guides;
} // namespace detail

inline void request_ray_reconstruction(bool on) { detail::g_rr_requested.store(on, std::memory_order_relaxed); }
inline bool ray_reconstruction_requested() { return detail::g_rr_requested.load(std::memory_order_relaxed); }

inline void publish(const RrGuides& g) {
    std::lock_guard<std::mutex> lock(detail::g_mutex);
    const uint64_t s = detail::g_guides.serial + 1;
    detail::g_guides = g;
    detail::g_guides.serial = s;
}
inline void clear(const void* owner = nullptr) {
    std::lock_guard<std::mutex> lock(detail::g_mutex);
    if (owner && detail::g_guides.owner != owner) return;
    detail::g_guides.owner = nullptr;
    detail::g_guides.normals = nullptr;
    detail::g_guides.diffuse_albedo = nullptr;
    detail::g_guides.specular_albedo = nullptr;
    detail::g_guides.width = 0;
    detail::g_guides.height = 0;
}
// True when guides newer than last_serial exist; updates last_serial.
inline bool take(RrGuides& out, uint64_t& last_serial) {
    std::lock_guard<std::mutex> lock(detail::g_mutex);
    if (detail::g_guides.serial == 0 || detail::g_guides.serial == last_serial || !detail::g_guides.normals) return false;
    out = detail::g_guides;
    last_serial = out.serial;
    return true;
}

} // namespace gdl::rt
