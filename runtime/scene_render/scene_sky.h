#pragma once
// Sky and atmosphere option (`sky_quality`: off | enhanced | ultra; docs/NEXTGEN_OPTIONS_sky.md).
//
// The game has no sky model: every outdoor level paints its sky and distance into a few large, low-resolution meshes (a
// light-mapped dome in K1, pre-lit cloud seas under the Sky decks, a pre-lit dune card in the desert) and clears to black
// (fog and clear colour are 00000000 on 60 of 63 gameplay snapshots). So the atmosphere here takes its colours from that
// art: a compute pass samples the far pixels of the frame by elevation and keeps a 16-entry sky radiance table
// (temporally smoothed), shaped like single scattering (airmass, Rayleigh-like reddening towards the horizon, deeper zenith).
// The table then drives
//   * the background sky where nothing is drawn (open-air levels only; indoor levels keep their clear colour),
//   * aerial perspective with an exponential height profile, so distant geometry fades into the horizon it stands against,
//   * sun glare / disc in the direction of the game light (the ray-traced key light's direction),
//   * an edge-aware, de-banded smoothing of the far backdrop art,
//   * a ray-marched cloud slab over the void of the Sky realm (ultra),
//   * the sky colour that ray-traced / environment lighting uses for rays leaving the scene (read back, two frames late).
// The class owns its GPU objects and records into the renderer's command list with its own root signature; it reads the
// renderer's colour copy and depth through descriptors of the renderer's heap.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "shader_disk_cache.h"
#include "scene_pso.h"
#include "frame_contexts.h"
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include "scene_sky_shaders.h"
#include "scene_weather.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <future>
#include <initializer_list>
#include <initializer_list>
#include <stdexcept>
#include <string>

namespace gdl::scene_render {

// sky_quality: "off|enhanced|ultra|0|1|2"; unset / unknown = -1 (caller decides: off)
inline int sky_quality_parse(const char* text) {
    if (!text || !*text) return -1;
    const std::string s(text);
    if (s == "off" || s == "0") return 0;
    if (s == "enhanced" || s == "on" || s == "1") return 1;
    if (s == "ultra" || s == "high" || s == "2") return 2;
    return -1;
}

// Art direction per realm (realm id at 0x8021CE90): how open the level is (haze strength, background sky), the mood of its fog
// (authored colour, ground share and scale height, opacity cap), the sun or moon that hangs in its sky (elevation range, colour,
// size) and the high cloud layer. Measured colours always come from the level's art; the authored ones fill in where the level
// has no far art at all (courtyards, halls) and tint the fog where it has. The fog's opacity cap keeps hazards and enemies
// readable: the haze starts beyond the playfield (1.4 to 2 reference depths) and never exceeds `cap`.
struct SkyRealm {
    float openness, haze, sun;
    bool clouds;                  // the cloud sea under the Sky decks (ultra)
    float fog[3];                 // authored mood colour of the fog
    float fog_mix;                // its share where the level's own far art is measured (1 where it is not)
    float ground;                 // share of the haze that is the low ground-fog layer (the rest: tall aerial layer)
    float ground_h;               // ground layer scale height, in reference depths
    float cap;                    // maximum fog opacity
    float elev_lo, elev_hi;       // elevation range of the sun / moon (degrees); inside it the game light's own elevation is kept
    bool moon;                    // the realm's body is a moon
    float body[3];                // its colour
    float size_deg;               // angular radius of the disc
    float hcloud;                 // coverage of the high cloud layer (0 = none)
    float cloud_alt;              // its base above the floor, in reference depths
};
inline SkyRealm sky_realm(int realm) {
    //            open  haze  sun  deck     fog colour            mix   gnd  gh    cap   elev       moon  body colour           size  cloud alt
    const auto R = [](float o, float h, float s, bool c, float fr, float fg, float fb, float mix, float gnd, float gh, float cap,
                      float lo, float hi, bool moon, float br, float bg, float bb, float size, float hc, float alt) {
        SkyRealm r{};
        r.openness = o; r.haze = h; r.sun = s; r.clouds = c; r.fog[0] = fr; r.fog[1] = fg; r.fog[2] = fb; r.fog_mix = mix; r.ground = gnd;
        r.ground_h = gh; r.cap = cap; r.elev_lo = lo; r.elev_hi = hi; r.moon = moon; r.body[0] = br; r.body[1] = bg; r.body[2] = bb;
        r.size_deg = size; r.hcloud = hc; r.cloud_alt = alt;
        return r;
    };
    switch (realm) {
        case 1:  return R(0.15f, 0.55f, 0.35f, false, 0.34f, 0.27f, 0.22f, 0.80f, 0.70f, 0.50f, 0.20f, 25, 50, true,  0.72f, 0.80f, 0.95f, 2.0f, 0.00f, 3.0f);   // castle: courtyards and halls, torch dust, a cold moon
        case 2:  return R(1.00f, 1.00f, 1.00f, false, 0.58f, 0.65f, 0.78f, 0.30f, 0.35f, 0.60f, 0.30f, 30, 55, false, 1.00f, 0.94f, 0.84f, 1.3f, 0.50f, 2.8f);   // mountain: cold clear air
        case 3:  return R(1.00f, 1.10f, 1.00f, false, 0.88f, 0.74f, 0.54f, 0.35f, 0.50f, 0.70f, 0.30f, 50, 72, false, 1.00f, 0.88f, 0.68f, 1.7f, 0.22f, 3.0f);   // desert: sand haze, high white sun
        case 4:  return R(0.70f, 1.15f, 0.40f, false, 0.18f, 0.34f, 0.27f, 0.55f, 0.80f, 0.50f, 0.30f, 28, 46, false, 0.92f, 0.95f, 0.78f, 1.2f, 0.65f, 2.6f);   // forest: damp green mist, overcast
        case 5:  return R(0.30f, 0.70f, 0.00f, false, 0.46f, 0.34f, 0.18f, 0.80f, 0.60f, 0.50f, 0.22f, 30, 50, false, 1.00f, 0.90f, 0.70f, 1.3f, 0.00f, 3.0f);   // temple: golden dust
        case 6:  return R(0.20f, 0.80f, 0.00f, false, 0.50f, 0.14f, 0.05f, 0.90f, 0.85f, 0.45f, 0.22f, 20, 40, false, 1.00f, 0.55f, 0.30f, 1.3f, 0.00f, 3.0f);   // hell: ember glow in a cavern
        case 7:  return R(0.85f, 0.95f, 0.60f, false, 0.38f, 0.40f, 0.56f, 0.45f, 0.50f, 0.55f, 0.28f,  8, 22, true,  0.80f, 0.86f, 1.00f, 2.2f, 0.45f, 2.5f);   // town: dusk, a low cold moon
        case 8:  return R(0.60f, 0.80f, 0.50f, false, 0.36f, 0.31f, 0.27f, 0.55f, 0.70f, 0.50f, 0.26f, 12, 24, false, 1.00f, 0.72f, 0.50f, 1.6f, 0.60f, 2.4f);   // battlefield: smoke, a red low sun
        case 9:  return R(1.00f, 1.00f, 1.00f, false, 0.68f, 0.80f, 0.92f, 0.30f, 0.55f, 0.60f, 0.30f, 14, 26, false, 0.95f, 0.97f, 1.00f, 1.4f, 0.35f, 2.8f);   // ice: pale cyan air, low polar sun
        case 10: return R(0.30f, 0.60f, 0.45f, false, 0.46f, 0.34f, 0.64f, 0.80f, 0.60f, 0.60f, 0.22f, 30, 50, true,  0.86f, 0.80f, 1.00f, 3.0f, 0.40f, 3.0f);   // dream: violet, a big pale moon
        case 11: return R(1.00f, 1.00f, 1.00f, true,  0.62f, 0.70f, 0.88f, 0.25f, 0.15f, 0.80f, 0.30f, 38, 60, false, 1.00f, 0.95f, 0.86f, 1.4f, 0.50f, 3.0f);   // sky: open air above the cloud sea
        case 12: return R(0.00f, 0.00f, 0.00f, false, 0.02f, 0.02f, 0.05f, 1.00f, 0.00f, 0.50f, 0.00f, 30, 50, false, 1.00f, 1.00f, 1.00f, 1.0f, 0.00f, 3.0f);   // secret (space: stars stay crisp)
        default: return R(0.40f, 0.60f, 0.00f, false, 0.40f, 0.40f, 0.42f, 0.60f, 0.60f, 0.50f, 0.22f, 30, 50, false, 1.00f, 0.93f, 0.82f, 1.3f, 0.00f, 3.0f);
    }
}

struct SkyConstants {             // HLSL SkyCB, 496 bytes
    float v2w[3][4] = {};
    float viewp[4] = {}, screen[4] = {}, rtsize[4] = {}, frame[4] = {};
    float sun[4] = {}, sun_col[4] = {}, haze[4] = {}, haze_tint[4] = {}, backdrop[4] = {};
    float cloud[4] = {}, cloud_col[4] = {}, window[4] = {}, flags[4] = {};
    float fogm[4] = {}, fogp[4] = {}, hcl[4] = {}, hcl2[4] = {}, body[4] = {}, body2[4] = {}, dbg[4] = {}, edge[4] = {};
    float land[4] = {}, ridge[4] = {}, landp[4] = {}, edge2[4] = {};
    float focusw[4] = {};          // world x, z of the players' centroid, 1 when known, -
    float storm[4] = {};           // light through broken cloud (rgb), overcast strength
    float strike[4] = {};          // azimuth unit vector (xz), pulse, storm seed
};
static_assert(sizeof(SkyConstants) == 496);

// What the renderer passes for one frame.
struct SkyFrame {
    float view_to_world[12] = {};      // rows (x, y, z) of view -> world, translation in [3], [7], [11]
    float viewp[4] = {}, game_w = 512.0f, near_z = 1.0f;
    float jitter[2] = {};               // target pixels
    float time = 0.0f;
    float window[4] = {};               // target pixels
    float ref_depth = 40.0f;            // median view depth of the drawn objects (scene scale)
    float floor_y = 0.0f;
    bool has_floor = false;
    float light_view[3] = {0, 0, 0};    // game light vector (view space, C-path convention)
    int realm = -1;
    int level = -1;                     // level index inside the realm (0x8021CBE8 & 255)
    bool game_fog = false;              // the level's own table fog is active (forest, some town scenes)
    bool void_known = false;            // the measured table (two frames old) holds a void surface (cloud sea / ground far below)
    float void_y = 0.0f;                // its world height
    bool distance_max = false;          // draw_distance max: this pass is the distance fade (starts nearer, no step back for game fog)
    float volume_far = 0.0f;            // far plane of the froxel volumetric fog in view depth (0 = volumetric fog off): the ground fog hands over to it
    bool sky_seen = false;              // the measured view (two frames old) shows empty sky above the horizon: the high clouds march
    bool has_focus = false;             // the players' centroid (world x, z) is known (focus_xz)
    float focus_xz[2] = {};
    float panorama = 0.0f;              // test hook (GDL_SCENE_SKY_PANORAMA): every pixel shows the sky, rays lifted by this much
    float max_dist = 0.0f;              // conservative upper bound on drawn opaque geometry distance from eye (0 = unknown)
    weather::Kind weather_kind = weather::kDry;
    float weather_strength = 0.0f;
    float lightning = 0.0f;
};

class SkyPass {
public:
    static constexpr uint32_t kLutEntries = 19;   // 16 elevation bins, [16] stats (outdoor, far, frames, void), [17] lit band + void height, [18] sky share above the horizon
    static constexpr uint32_t kCbStride = 512;

    // Descriptors of the half-resolution cloud textures go to `heap` (the renderer's shader-visible CBV/SRV/UAV heap) from index
    // `heap_base` on, kSlots of them; without a heap, or with GDL_SCENE_SKY_CLOUD_FULL set, the clouds march at full resolution.
    static constexpr uint32_t kSlots = 24;
    SkyPass(ID3D12Device* device, unsigned msaa, int quality, uint32_t width, uint32_t height, std::string cache_dir = {},
            ID3D12DescriptorHeap* heap = nullptr, uint32_t heap_base = 0)
        : dev_(device), msaa_(msaa), quality_(quality), w_(width), h_(height), cache_(std::move(cache_dir)), heap_(heap), base_(heap_base) {
        dev_->AddRef();
        try {
            // The read-only DSV also partitions a mixed MSAA pixel into sky and surface samples.
            use_depth_ = !std::getenv("GDL_SCENE_SKY_PANORAMA");
            void_tw_ = std::max(1u, (w_ + 63u) / 64u);
            void_th_ = std::max(1u, (h_ + 63u) / 64u);
            mask_me_ = std::max(1u, (w_ + 127u) / 128u);
            half_ = quality_ > 1 && heap_ && !std::getenv("GDL_SCENE_SKY_CLOUD_FULL") && half_supported();
            if (const char* s = std::getenv("GDL_SCENE_SKY_CLOUD_STEPS")) steps_ = std::clamp(std::atoi(s), 2, 12);
            build_root();
            create_pipelines();
            // the table, the void tiles, then the open-void bit mask of the edge searches (sky_open_void in scene_sky_shaders.h):
            // h_ rows of surface bits and h_ rows of open bits, mask_me_ float4 (128 pixels) per row
            // The last 256 KiB hold the static cloud-cell points (wb_cell_base in the sky shader).
            D3D12_RESOURCE_DESC d = buffer((kLutEntries + void_tw_ * void_th_ + 2u * mask_me_ * h_ + 128u * 128u) * 16);
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            lut_ = create(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "sky table");
            for (Ctx& c : ctx_) {
                c.cb = create(buffer(kCbStride * 2), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "sky constants");
                void* p = nullptr;
                check(c.cb->Map(0, nullptr, &p), "Map");
                c.cb_p = static_cast<uint8_t*>(p);
                c.readback = create(buffer(kLutEntries * 16 + 64), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "sky readback");
            }
            D3D12_QUERY_HEAP_DESC qd{};
            qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qd.Count = 8;
            if (FAILED(dev_->CreateQueryHeap(&qd, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&query_)))) query_ = nullptr;
        } catch (...) {
            release_all();
            throw;
        }
    }
    ~SkyPass() { release_all(); }
    void release_all() {
        for (Ctx& c : ctx_) { rel(c.cb); rel(c.readback); c.cb_p = nullptr; }
        rel(lut_); rel(query_);
        rel(cur0_); rel(cur1_); rel(hist0_[0]); rel(hist0_[1]); rel(hist1_[0]); rel(hist1_[1]);
        rel(pso_cmarch_); rel(pso_cres_); rel(root_march_); rel(root_resolve_);
        rel(pso_bg_); rel(pso_air_); rel(pso_air_s_); rel(pso_measure_); rel(pso_void_scan_); rel(pso_void_dist_); rel(pso_void_bits_); rel(pso_void_open_); rel(root_);
        rel(dev_);
    }
    SkyPass(const SkyPass&) = delete;
    SkyPass& operator=(const SkyPass&) = delete;

    int quality() const { return quality_; }
    bool half_resolution_clouds() const { return half_; }
    bool uses_depth_test() const { return use_depth_; }

    // Frame start (the context's previous frame has finished): the sky table measured two frames ago and the GPU time.
    // Returns false when nothing was recorded in this context yet.
    bool read_back(unsigned c, float table[kLutEntries][4], double& ms) {
        Ctx& x = ctx_[c];
        ms = 0.0;
        if (!x.used || x.epoch != epoch_) return false;     // nothing recorded, or recorded before the last reset (a level change): stale table
        void* p = nullptr;
        D3D12_RANGE r{0, kLutEntries * 16 + 64};
        if (FAILED(x.readback->Map(0, &r, &p))) return false;
        std::memcpy(table, p, kLutEntries * 16);
        const uint64_t* t = reinterpret_cast<const uint64_t*>(static_cast<uint8_t*>(p) + kLutEntries * 16);
        UINT64 freq = 0;
        if (query_ && queue_freq_ && t[1] > t[0]) ms += double(t[1] - t[0]) * 1000.0 / double(queue_freq_);
        if (query_ && queue_freq_ && t[3] > t[2]) ms += double(t[3] - t[2]) * 1000.0 / double(queue_freq_);
        (void)freq;
        D3D12_RANGE none{0, 0};
        x.readback->Unmap(0, &none);
        return true;
    }
    void set_timestamp_frequency(uint64_t f) { queue_freq_ = f; }
    // A level change (or any cut that makes the measured table wrong): the next measurement replaces the table outright, tables
    // recorded before this call are never handed out again (frames in flight would bring the old level's sky back for a few frames),
    // and the cloud history starts afresh.
    void reset_history() { reset_ = true; ++epoch_; hist_valid_ = false; prev_valid_ = false; sky_hold_ = 0; frame_ = 0; }
    // split screen pane switch: only the cloud history belongs to the other camera. The epoch stays, or read_back would
    // reject every table for as long as two panes are drawn (no sky table, so no cloud deck and no void facts)
    void reset_pane_history() { reset_ = true; hist_valid_ = false; prev_valid_ = false; }

    // The constants of a frame for a quality level and target size, as the shaders read them (also the specification the fog tests check).
    static SkyConstants make_constants(const SkyFrame& f, int quality, uint32_t w, uint32_t h, SkyRealm* realm_out = nullptr, float* ref_out = nullptr) {
        SkyConstants k{};
        for (int r = 0; r < 3; ++r) for (int q = 0; q < 4; ++q) k.v2w[r][q] = f.view_to_world[r * 4 + q];
        std::memcpy(k.viewp, f.viewp, sizeof k.viewp);
        const float ref = std::clamp(f.ref_depth, 4.0f, 2000.0f);
        k.screen[0] = f.game_w; k.screen[1] = 384.0f; k.screen[2] = f.near_z; k.screen[3] = 1.0f / ref;
        k.rtsize[0] = static_cast<float>(w); k.rtsize[1] = static_cast<float>(h); k.rtsize[2] = 1.0f / w; k.rtsize[3] = 1.0f / h;
        k.frame[0] = f.jitter[0]; k.frame[1] = f.jitter[1]; k.frame[2] = f.time; k.frame[3] = static_cast<float>(quality);
        const SkyRealm art = sky_realm(f.realm);
        // sun / moon: azimuth of the game light turned to come from above (as the ray-traced key light, rt_lighting.h) in world space;
        // elevation: the game light's own, kept inside the realm's authored range (a dusk sun stays low, a desert sun high)
        float ld[3] = {f.light_view[0], f.light_view[1], -f.light_view[2]};
        float sw[3] = {};
        for (int r = 0; r < 3; ++r) sw[r] = f.view_to_world[r * 4] * ld[0] + f.view_to_world[r * 4 + 1] * ld[1] + f.view_to_world[r * 4 + 2] * ld[2];
        float n = std::sqrt(sw[0] * sw[0] + sw[1] * sw[1] + sw[2] * sw[2]);
        if (n < 0.5f) { sw[0] = 0.35f; sw[1] = 0.8f; sw[2] = 0.45f; n = std::sqrt(0.35f * 0.35f + 0.64f + 0.45f * 0.45f); }
        for (float& v : sw) v /= n;
        if (sw[1] < 0) for (float& v : sw) v = -v;
        {
            const float deg = 3.14159265f / 180.0f;
            const float hz = std::sqrt(sw[0] * sw[0] + sw[2] * sw[2]);
            const float ax = hz > 1e-4f ? sw[0] / hz : 0.6f, az = hz > 1e-4f ? sw[2] / hz : 0.8f;
            const float elev = std::clamp(std::asin(std::clamp(sw[1], 0.0f, 1.0f)), std::max(art.elev_lo, 8.0f) * deg, art.elev_hi * deg);
            sw[0] = ax * std::cos(elev); sw[1] = std::sin(elev); sw[2] = az * std::cos(elev);
        }
        k.sun[0] = sw[0]; k.sun[1] = sw[1]; k.sun[2] = sw[2]; k.sun[3] = art.sun * (quality > 1 ? 1.6f : 1.1f);
        k.sun_col[0] = art.body[0]; k.sun_col[1] = art.body[1]; k.sun_col[2] = art.body[2]; k.sun_col[3] = art.sun * (quality > 1 ? 0.65f : 0.45f);
        {
            const float rad = art.size_deg * 3.14159265f / 180.0f;
            k.body[0] = art.moon ? 1.0f : 0.0f; k.body[1] = std::cos(rad * 0.82f); k.body[2] = std::cos(rad * 1.08f);
            k.body[3] = art.moon ? 0.55f : 1.0f;
            k.body2[0] = art.body[0]; k.body2[1] = art.body[1]; k.body2[2] = art.body[2]; k.body2[3] = 0.78f;
        }
        // haze (reference depth = the camera's distance to the players): starts beyond the playfield (1.6 reference
        // depths), thicker below the floor (scale height = half a reference depth)
        // with the game's own fog active the distance is already authored: the haze steps back to a light touch
        // draw distance max (docs/NEXTGEN_OPTIONS_drawdistance.md): this pass is the distance fade, in place of the fog
        // table's exponential haze: it starts nearer (1.4 reference depths), is 30 percent denser and does not step back
        // for the level's table fog (the table then keeps its plain, pushed-out ramp)
        const bool dmax = f.distance_max;
        const float strength = art.haze * (quality > 1 ? 0.042f : 0.030f) * ((f.game_fog && !dmax) ? 0.4f : 1.0f) * (dmax ? 1.3f : 1.0f);
        k.haze[0] = strength / ref;
        k.haze[1] = 1.0f / (std::max(art.ground_h, 0.1f) * ref);
        k.haze[2] = f.has_floor ? f.floor_y : f.view_to_world[7] - ref * 0.6f;
        k.haze[3] = std::min(art.cap, quality > 1 ? 0.30f : 0.22f);   // the backdrop art already holds its own distance: keep its contrast; hazards stay readable
        k.haze_tint[0] = 0.82f; k.haze_tint[1] = 1.0f; k.haze_tint[2] = 1.22f; k.haze_tint[3] = (dmax ? 1.4f : 2.0f) * ref;
        k.fogm[0] = art.fog[0]; k.fogm[1] = art.fog[1]; k.fogm[2] = art.fog[2]; k.fogm[3] = art.fog_mix;
        k.fogp[0] = art.ground; k.fogp[1] = k.haze[1]; k.fogp[2] = quality > 1 ? 0.45f : 0.30f; k.fogp[3] = f.volume_far;
        k.backdrop[0] = 3.0f * ref; k.backdrop[1] = 5.0f * ref;
        k.backdrop[2] = std::max(1.0f, 1.25f * h / 384.0f);       // about one arcade pixel at any output size
        k.backdrop[3] = 1.0f;
        const float floor_y = k.haze[2];
        const bool deck_wanted = art.clouds && quality > 1;
        k.cloud[0] = deck_wanted ? 1.0f : 0.0f;
        k.cloud[1] = floor_y - 0.5f * ref; k.cloud[2] = 3.0f * ref; k.cloud[3] = 0.44f;   // top, minimum depth of the void below it, coverage
        k.cloud_col[0] = 1.0f; k.cloud_col[1] = 1.0f; k.cloud_col[2] = 1.0f; k.cloud_col[3] = 1.2f / ref;
        std::memcpy(k.window, f.window, sizeof k.window);
        k.flags[0] = art.openness;
        // empty pixels: above the horizon only on open realms (flags.y = 0.5; nothing is painted there, the camera rarely looks up
        // but intros and cut-scenes do); the background sky of GDL_SCENE_SKY_BACKGROUND=1 fills every empty pixel. In GDL the
        // black clear colour below the horizon is part of the art (K1's lake is blended over it, its treeline spikes are cut out of
        // the shore texture), so the full fill stays an experiment
        static const bool background = std::getenv("GDL_SCENE_SKY_BACKGROUND") != nullptr;
        k.flags[1] = art.openness > 0.5f ? (background ? 1.0f : 0.5f) : 0.0f;
        k.flags[2] = art.openness > 0.0f ? (quality > 1 ? 1.0f : 0.75f) : 0.35f;   // space keeps its stars sharp
        k.flags[3] = 0.010f;
        // high clouds (open realms): slab above the playfield; shadows on far art (all tiers), the march of the sky pixels (ultra)
        // The outdoor castle shares its sky preset with the halls. Only a live rain profile opens the courtyard sky.
        const bool courtyard = f.realm == 1 && f.weather_kind == weather::kRain && f.weather_strength > 0.0f;
        const bool high = ((art.hcloud > 0.0f && art.openness > 0.5f) || courtyard) && !std::getenv("GDL_SCENE_SKY_NO_HIGH_CLOUDS");
        k.hcl[0] = high ? 1.0f : 0.0f;
        k.hcl[1] = floor_y + art.cloud_alt * ref; k.hcl[2] = k.hcl[1] + 1.1f * ref; k.hcl[3] = art.hcloud;
        k.hcl2[0] = 1.6f / ref; k.hcl2[1] = 0.010f * ref; k.hcl2[2] = quality > 1 ? 0.22f : 0.16f; k.hcl2[3] = 0.55f / ref;
        if (high && f.weather_kind != weather::kDry && f.weather_strength > 0.0f) {
            // The weather profile has already suppressed sheltered maps. Keep the light of each realm in the gaps.
            const float w = std::clamp(f.weather_strength, 0.0f, 1.0f);
            const auto overcast = [&](float r, float g, float b) {
                k.storm[0] = r; k.storm[1] = g; k.storm[2] = b; k.storm[3] = w;
            };
            switch (f.weather_kind) {
                case weather::kRain:      overcast(0.36f, 0.46f, 0.66f); break;  // steel blue
                case weather::kBlizzard:  overcast(0.66f, 0.80f, 0.93f); break;
                case weather::kSandstorm: overcast(0.86f, 0.53f, 0.27f); break;
                case weather::kEmbers:    overcast(0.66f, 0.24f, 0.14f); break;
                default: break;
            }
            if (courtyard) k.flags[1] = background ? 1.0f : 0.5f;
            k.hcl[3] += (0.76f - k.hcl[3]) * w;
            k.hcl2[0] *= 1.0f + 0.55f * w;
            k.hcl2[1] = 0.046f;       // noise cells per second, independent of camera zoom and changing gusts
            k.hcl2[2] += 0.10f * w;
            k.haze[0] *= 1.0f + 0.45f * w;   // preserve playfield exclusion and the realm opacity cap
            for (int i = 0; i < 3; ++i) k.fogm[i] += (k.storm[i] * 0.64f - k.fogm[i]) * (0.58f * w);
            if (f.lightning > 0.0f && f.weather_kind == weather::kRain) {
                // One channel per storm, stable across return strokes and camera turns.
                const float seed = std::floor(f.time / weather::kLightningPeriod) + f.realm * 17.0f + f.level;
                const float az = std::atan2(sw[2], sw[0]) + 0.52f * std::sin(seed * 2.39f);
                k.strike[0] = std::cos(az); k.strike[1] = std::sin(az);
                k.strike[2] = std::clamp(f.lightning, 0.0f, 1.0f); k.strike[3] = seed;
            }
        }
        k.dbg[0] = f.panorama;
        // raised-camera card test of the sky decks (scene_sky_shaders.h); GDL_SCENE_SKY_BOWL=0 turns it and the bowl skip (scene_sky.inl) off
        static const bool bowl_off = std::getenv("GDL_SCENE_SKY_BOWL") && std::atoi(std::getenv("GDL_SCENE_SKY_BOWL")) == 0;
        k.focusw[0] = f.focus_xz[0]; k.focusw[1] = f.focus_xz[1]; k.focusw[2] = (f.has_focus && f.void_known && !bowl_off && f.realm == 11 && f.level >= 2 && f.level <= 3) ? 1.0f : 0.0f;   // K3 / K4; the deck scale needs the measured void
        // Horizon blend (docs/NEXTGEN_OPTIONS_horizon.md): the outdoor maps are finite cards (dune disc, cloud sea, ground plane, backdrop
        // walls) floating in a black clear colour. edge.x fades far surfaces that border empty pixels into the horizon colour, edge.y fills
        // the empty pixels with that same colour (so the fade has nothing to end against), edge.z is the fade reach in target pixels,
        // edge.w the deepening of the fill below the horizon. Lake levels (K1, K2) keep the authored black: the treeline spikes are
        // cut-outs of it and the translucent lake is blended over it. Space / dream voids are the art; hell, temple and castle are enclosed.
        {
            float ex = 0.0f, ey = 0.0f, eg = 0.0f;
            static const bool off = std::getenv("GDL_SCENE_EDGE") && std::atoi(std::getenv("GDL_SCENE_EDGE")) == 0;
            const bool lake = f.realm == 11 && f.level < 2;
            const bool arena = f.realm == 3 && f.level >= 4;   // the desert boss arena is enclosed: its dark upper area is a ceiling, not a horizon
            // the level's own fog table is active during the fade-in of a level: the empty pixels fade with the picture, not into a horizon
            if (!off && !lake && !arena && !f.game_fog && !f.panorama) switch (f.realm) {
                case 1: if (f.level == 0) { ex = 0.85f; ey = 1.0f; eg = 0.85f; } break;   // castle A1: the moonlit outer courtyard is open (the others are enclosed)
                case 2: ex = 0.90f; ey = 1.0f; eg = 0.85f; break;   // mountain
                case 3: ex = 1.00f; ey = 1.0f; eg = 0.85f; break;   // desert
                case 4: ex = 0.85f; ey = 1.0f; eg = 0.85f; break;   // forest
                case 7: ex = 0.90f; ey = 1.0f; eg = 0.85f; break;   // town
                case 8: ex = 0.90f; ey = 1.0f; eg = 0.85f; break;   // battlefield
                case 9: ex = 0.85f; ey = 1.0f; eg = 0.85f; break;   // ice
                case 11: ex = 0.95f; ey = 1.0f; eg = 0.85f; break;  // sky decks (eg: the cloud-sea card below the decks dissolves into the land's cloud sea)
                default: break;
            }
            // Surround mode: levels whose own table fog is the art (forest, town and battlefield scenes) keep their empty pixels,
            // but far surfaces at the map edge (backdrop cards, skyline rings, the painted panoramas of
            // tools/textures/hd_backdrops.py) still dissolve, into the colour those empty pixels show. Not the K1 / K2 lakes:
            // their sunset ring already darkens into the black at both edges, and the treeline fade card over it ends inside
            // the dissolve band (a visible block, measured 2026-12-01).
            if (!off && !arena && !f.panorama && ex == 0.0f && f.game_fog && (f.realm == 4 || f.realm == 7 || f.realm == 8)) {
                ex = 0.85f; k.edge2[0] = 1.0f;
            }
            k.edge[0] = ex; k.edge[1] = ey; k.edge[2] = 0.17f * static_cast<float>(h); k.edge[3] = 0.30f;
            k.dbg[2] = eg;
            // sky decks: the cloud-sea cards under the decks are replaced by the world below (sky_world_below); GDL_SCENE_WORLD_BELOW=0 keeps the cards
            static const bool wb_off = std::getenv("GDL_SCENE_WORLD_BELOW") && std::atoi(std::getenv("GDL_SCENE_WORLD_BELOW")) == 0;
            k.dbg[3] = (f.realm == 11 && ey > 0.0f && !wb_off) ? 1.0f : 0.0f;
            // Distant land and horizon ridges beyond the map (sky_void): tints are relative to the horizon colour of each ray.
            // land: tint rgb, plane depth below the floor (ref) | ridge: tint rgb, tallest layer (radians) | landp: kind, scale, visibility (ref), snow
            static const bool land_off = std::getenv("GDL_SCENE_LAND") && std::atoi(std::getenv("GDL_SCENE_LAND")) == 0;
            auto L = [&](float lr, float lg, float lb, float depth, float rr, float rg, float rb, float rh, float kind, float sc, float vis, float snow) {
                const float v[12] = {lr, lg, lb, depth, rr, rg, rb, rh, kind, sc, vis, snow};
                std::memcpy(k.land, v, 16); std::memcpy(k.ridge, v + 4, 16); std::memcpy(k.landp, v + 8, 16);
            };
            if (ey > 0.0f && !land_off) switch (f.realm) {
                case 1: L(0.62f, 0.66f, 0.60f, 0.6f, 0.38f, 0.40f, 0.52f, 0.090f, 4, 2.20f, 7.0f, 0.4f); break;    // castle A1: dark moorland, hills under the moon
                case 2: L(1.02f, 1.02f, 1.08f, 2.5f, 0.50f, 0.54f, 0.66f, 0.130f, 6, 1.20f, 9.0f, 0.9f); break;    // mountain: misty valley far below, snow peaks
                case 3: L(1.10f, 0.92f, 0.66f, 0.0f, 0.80f, 0.66f, 0.54f, 0.040f, 1, 1.40f, 14.0f, 0.0f); break;   // desert: dune sea, low mesas
                case 4: L(0.55f, 0.78f, 0.52f, 0.0f, 0.42f, 0.56f, 0.44f, 0.060f, 4, 2.20f, 8.0f, 0.0f); break;    // forest: wooded hills
                case 7: L(0.82f, 0.90f, 0.60f, 0.3f, 0.42f, 0.44f, 0.60f, 0.070f, 4, 2.20f, 7.0f, 0.0f); break;    // town: dusk fields, rolling hills
                case 8: L(0.70f, 0.60f, 0.56f, 0.3f, 0.40f, 0.34f, 0.38f, 0.070f, 5, 1.80f, 8.0f, 0.0f); break;    // battlefield: scorched plain, broken ridges
                case 9: L(0.40f, 0.82f, 0.98f, 0.4f, 0.60f, 0.70f, 0.92f, 0.090f, 2, 1.50f, 11.0f, 1.0f); break;   // ice: polar sea, ice mountains
                case 11: {                                                                                           // sky: the cloud sea goes on, distant cloud towers
                    const float depth = f.void_known ? std::max((floor_y - f.void_y) / ref, 0.5f) : 3.0f;
                    L(1.00f, 1.00f, 1.04f, depth, 1.10f, 1.06f, 1.02f, 0.050f, 3, 1.30f, 16.0f, 0.0f); break;
                }
                default: break;
            }
            // Sky decks: a soft cloud sheet a little below the decks (sky_deck_sheet), between them and the cloud sea, so the deck
            // edges fall away into cloud. It lies below the walking floor and only veils what is below it. GDL_SCENE_DECK_CLOUDS=0 turns it off.
            // (a value other than 0 or 1 scales its strength: a tuning aid)
            static const float sheet = std::getenv("GDL_SCENE_DECK_CLOUDS") ? static_cast<float>(std::atof(std::getenv("GDL_SCENE_DECK_CLOUDS"))) : 1.0f;
            if (f.realm == 11 && ey > 0.0f && sheet > 0.0f) {
                const float D = (f.void_known ? std::max(floor_y - f.void_y, 0.5f * ref) : 3.0f * ref);   // floor to the cloud sea
                k.edge2[1] = 1.0f * sheet;
                k.edge2[2] = std::min(0.22f * D, 0.50f * ref);   // top of the sheet below the floor
                k.edge2[3] = std::min(0.60f * D, 1.40f * ref);   // its base
            }
        }
        if (realm_out) *realm_out = art;
        if (ref_out) *ref_out = ref;
        return k;
    }

    // Constants of the frame (shared by both passes). Call once per frame before background() / aerial().
    void prepare(unsigned c, const SkyFrame& f) {
        Ctx& x = ctx_[c];
        x.used = true;
        x.epoch = epoch_;
        x.ran_bg = x.ran_air = false;
        float ref = 0.0f;
        SkyRealm art{};
        SkyConstants k = make_constants(f, quality_, w_, h_, &art, &ref);
        realm_ = art;
        deck_world_below_ = k.dbg[3] > 0.0f && k.landp[0] > 2.5f && k.landp[0] < 3.5f;
        const bool deck_wanted = art.clouds && quality_ > 1;
        const bool high = k.hcl[0] > 0.5f;
        const float floor_y = k.haze[2];
        (void)floor_y;
        std::memcpy(x.cb_p, &k, sizeof k);
        bg_wanted_ = false;      // the sky of empty pixels is drawn by the aerial pass (scene_sky.inl)
        // half-resolution path: march only when the measured table (two frames old) shows a void below the slab, or the sky above
        // the horizon is on screen (the high clouds); the shader's own slab test (current table) stays authoritative, so a stale
        // CPU answer costs at most an unused or a missing frame of clouds
        const bool deck_run = half_ && deck_wanted && f.void_known && (k.cloud[1] - f.void_y > k.cloud[2]);
        if (f.sky_seen) sky_hold_ = 45;
        const bool high_run = half_ && quality_ > 1 && high && k.flags[1] > 0.25f && (sky_hold_ > 0 || f.panorama != 0.0f);
        if (sky_hold_ > 0 && !f.sky_seen) --sky_hold_;
        cloud_run_ = deck_run || high_run;
        if (half_) { k.cloud[0] = deck_run ? 1.0f : 0.0f; k.dbg[1] = high_run ? 1.0f : 0.0f; std::memcpy(x.cb_p, &k, sizeof k); }   // dbg.y: the sky pixels read the half-resolution clouds
        cur_k_ = k;
        max_dist_ = f.max_dist;
        if (cloud_run_) prepare_clouds(x, k, ref);
    }
    bool wants_background() const { return bg_wanted_; }
    // the sky decks' world below replaces the cloud-sea cards this frame (SceneRenderer: sky_skips_object)
    bool deck_world_below() const { return deck_world_below_; }
    bool wants_aerial_empty() const { return cur_k_.dbg[0] != 0.0f || cur_k_.flags[1] >= 0.25f || cur_k_.edge[1] > 0.0f; }
    bool wants_aerial_surface() const {
        if (cur_k_.dbg[0] != 0.0f) return false;
        static const bool debug_view = std::getenv("GDL_SCENE_SKY_VIEW") != nullptr;
        if (debug_view) return true;
        if (cur_k_.edge[0] > 0.0f || (cur_k_.frame[3] > 1.5f && cur_k_.cloud[0] > 0.5f) || deck_world_below_) return true;
        const bool has_haze = cur_k_.haze[0] > 0.0f && cur_k_.haze[3] > 0.0f;
        const bool has_hcloud = cur_k_.hcl[0] > 0.5f && cur_k_.hcl2[2] > 0.0f;
        if (!has_haze && !has_hcloud && cur_k_.flags[0] <= 0.0f) return false;
        if (max_dist_ > 0.0f) {
            float d_min = 1e30f;
            if (has_haze) d_min = std::min(d_min, cur_k_.haze_tint[3]);
            if (cur_k_.flags[2] > 0.0f || has_hcloud) d_min = std::min(d_min, cur_k_.backdrop[0]);
            if (max_dist_ <= d_min) return false;
        }
        return has_haze || has_hcloud || cur_k_.flags[2] > 0.0f;
    }
    bool needs_colour_copy() const {
        if (cur_k_.edge[0] > 0.0f || cur_k_.edge[1] > 0.0f || wants_aerial_surface()) return true;
        if (max_dist_ > 0.0f && max_dist_ < cur_k_.backdrop[0]) return false;
        return cur_k_.flags[0] > 0.0f;
    }
    bool wants_aerial() const {
        return wants_aerial_empty() || wants_aerial_surface() || needs_colour_copy() || cur_k_.flags[0] > 0.0f || (half_ && cloud_run_);
    }

    // After the clear, before any object: the sky where the level paints nothing. colour_rtv bound by the caller.
    void background(ID3D12GraphicsCommandList* cmd, unsigned c, ID3D12DescriptorHeap* heap, D3D12_GPU_DESCRIPTOR_HANDLE colour_copy,
                    D3D12_GPU_DESCRIPTOR_HANDLE depth) {
        Ctx& x = ctx_[c];
        if (!bg_wanted_) return;
        stamp(cmd, 0);
        transition(cmd, lut_, lut_state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        bind(cmd, x, heap, colour_copy, depth);
        cmd->SetPipelineState(pso_bg_);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(3, 1, 0, 0);
        stamp(cmd, 1);
        x.ran_bg = true;
    }

    // After the opaque scene (colour copied to `colour_copy`, depth readable): measures the sky table, then the aerial
    // perspective / backdrop / cloud pass into the bound colour target.
    void aerial(ID3D12GraphicsCommandList* cmd, unsigned c, ID3D12DescriptorHeap* heap, D3D12_GPU_DESCRIPTOR_HANDLE colour_copy,
                D3D12_GPU_DESCRIPTOR_HANDLE depth) {
        Ctx& x = ctx_[c];
        stamp(cmd, 2);
        // measure (compute)
        cmd->SetComputeRootSignature(root_);
        cmd->SetComputeRootConstantBufferView(0, x.cb->GetGPUVirtualAddress());
        cmd->SetComputeRootDescriptorTable(1, colour_copy);
        cmd->SetComputeRootDescriptorTable(2, depth);
        transition(cmd, lut_, lut_state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmd->SetComputeRootUnorderedAccessView(4, lut_->GetGPUVirtualAddress());
        cmd->SetComputeRoot32BitConstant(5, reset_ ? 1u : 0u, 0);
        reset_ = false;
        cmd->SetPipelineState(pso_measure_);
        // Group zero measures the scene. The remaining groups populate an
        // immutable table once, before the first aerial pass on a sky deck.
        const bool init_cells = !cells_ready_ && cur_k_.landp[0] >= 2.5f && cur_k_.landp[0] < 3.5f;
        cmd->Dispatch(init_cells ? 65u : 1u, 1, 1);
        cells_ready_ |= init_cells;
        if (cur_k_.edge[0] > 0.0f) {
            D3D12_RESOURCE_BARRIER ub{};
            ub.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; ub.UAV.pResource = lut_;
            cmd->SetPipelineState(pso_void_scan_);
            cmd->Dispatch(void_tw_, void_th_, 1);
            cmd->ResourceBarrier(1, &ub);
            cmd->SetPipelineState(pso_void_dist_);
            cmd->SetComputeRoot32BitConstant(5, 0u, 0);
            cmd->Dispatch((void_tw_ + 7u) / 8u, (void_th_ + 7u) / 8u, 1);
            cmd->ResourceBarrier(1, &ub);
            cmd->SetComputeRoot32BitConstant(5, 1u, 0);
            cmd->Dispatch((void_tw_ + 7u) / 8u, (void_th_ + 7u) / 8u, 1);
            // the open-void bits the edge searches of the surface pass read (one bit per pixel in place of nine depth reads per tap)
            cmd->ResourceBarrier(1, &ub);
            cmd->SetPipelineState(pso_void_bits_);
            cmd->Dispatch(mask_me_, (h_ + 7u) / 8u, 1);   // one group packs 128 x 8 pixels
            cmd->ResourceBarrier(1, &ub);
            cmd->SetPipelineState(pso_void_open_);
            cmd->Dispatch((mask_me_ + 7u) / 8u, (h_ + 7u) / 8u, 1);
        }
        transition(cmd, lut_, lut_state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // half-resolution clouds: march (compute), temporal resolve (compute); the aerial pass upsamples the result
        if (half_) clouds(cmd, x, colour_copy, depth);
        // apply
        bind(cmd, x, heap, colour_copy, depth);
        if (half_) cmd->SetGraphicsRootDescriptorTable(6, gpu_handle(final_ ? kDescFinal1 : kDescFinal0));
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (wants_aerial_empty()) {
            cmd->SetPipelineState(pso_air_);
            cmd->DrawInstanced(3, 1, 0, 0);
        }
        // the second half of the pass (scene_sky_shaders.h): pso_air_ drew the empty pixels, pso_air_s_ draws the surfaces
        if (wants_aerial_surface()) {
            cmd->SetPipelineState(pso_air_s_);
            cmd->DrawInstanced(3, 1, 0, 0);
        }
        stamp(cmd, 3);
        x.ran_air = true;
    }

    // End of the frame's recording: timestamps and the table go to the context's readback buffer.
    void end_frame(ID3D12GraphicsCommandList* cmd, unsigned c) {
        Ctx& x = ctx_[c];
        if (!x.used) return;
        if (!x.ran_bg) { stamp(cmd, 0); stamp(cmd, 1); }
        if (!x.ran_air) { stamp(cmd, 2); stamp(cmd, 3); }
        if (query_) cmd->ResolveQueryData(query_, D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, x.readback, kLutEntries * 16);
        transition(cmd, lut_, lut_state_, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmd->CopyBufferRegion(x.readback, 0, lut_, 0, kLutEntries * 16);
        transition(cmd, lut_, lut_state_, D3D12_RESOURCE_STATE_COMMON);
    }

private:
    struct Ctx {
        ID3D12Resource *cb = nullptr, *readback = nullptr;
        uint8_t* cb_p = nullptr;
        bool used = false, ran_bg = false, ran_air = false;
        uint32_t epoch = 0;
    };
    template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) {
            char text[160];
            std::snprintf(text, sizeof text, "sky: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
            throw std::runtime_error(text);
        }
    }
    static D3D12_RESOURCE_DESC buffer(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return d;
    }
    ID3D12Resource* create(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        ID3D12Resource* r = nullptr;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), what);
        return r;
    }
    static void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES& state, D3D12_RESOURCE_STATES to) {
        if (state == to) {
            if (to == D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
                D3D12_RESOURCE_BARRIER u{};
                u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = r;
                cmd->ResourceBarrier(1, &u);
            }
            return;
        }
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = state; b.Transition.StateAfter = to;
        cmd->ResourceBarrier(1, &b);
        state = to;
    }
    void stamp(ID3D12GraphicsCommandList* cmd, unsigned slot) { if (query_) cmd->EndQuery(query_, D3D12_QUERY_TYPE_TIMESTAMP, slot); }
    void bind(ID3D12GraphicsCommandList* cmd, Ctx& x, ID3D12DescriptorHeap* heap, D3D12_GPU_DESCRIPTOR_HANDLE colour_copy, D3D12_GPU_DESCRIPTOR_HANDLE depth) {
        (void)heap;
        cmd->SetGraphicsRootSignature(root_);
        cmd->SetGraphicsRootConstantBufferView(0, x.cb->GetGPUVirtualAddress());
        cmd->SetGraphicsRootDescriptorTable(1, colour_copy);
        cmd->SetGraphicsRootDescriptorTable(2, depth);
        cmd->SetGraphicsRootShaderResourceView(3, lut_->GetGPUVirtualAddress());
    }

    // ---- half-resolution cloud march: textures, descriptors, constants, passes
    enum : uint32_t {          // descriptor offsets from base_
        kDescMarchUav = 0,                      // cur0, cur1 (UAV)
        kDescResSrv0 = 2, kDescResUav0 = 6,     // history 0 read (cur0, cur1, hist0[0], hist1[0]), history 1 written
        kDescResSrv1 = 8, kDescResUav1 = 12,    // history 1 read, history 0 written
        kDescFinal0 = 14, kDescFinal1 = 16      // aerial pass: (hist0[f], hist1[f])
    };
    struct CloudConstants {                     // HLSL SkyCloudCB
        float pw2v[3][4] = {};
        float pviewp[4] = {}, pmisc[4] = {}, hsize[4] = {}, cmisc[4] = {};
    };
    static_assert(sizeof(CloudConstants) <= kCbStride);

    bool half_supported() {
        for (DXGI_FORMAT f : {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16_FLOAT}) {
            D3D12_FEATURE_DATA_FORMAT_SUPPORT s{};
            s.Format = f;
            if (FAILED(dev_->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &s, sizeof s)) || !(s.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) ||
                !(s.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D))
                return false;
        }
        return true;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu_handle(uint32_t i) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(base_ + i) * inc_;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle(uint32_t i) const {
        D3D12_GPU_DESCRIPTOR_HANDLE h = heap_->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(base_ + i) * inc_;
        return h;
    }
    ID3D12Resource* texture(DXGI_FORMAT format, const char* what) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = hw_; d.Height = hh_; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = format; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return create(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, what);
    }
    void srv(ID3D12Resource* r, uint32_t i) { dev_->CreateShaderResourceView(r, nullptr, cpu_handle(i)); }
    void uav(ID3D12Resource* r, uint32_t i) { dev_->CreateUnorderedAccessView(r, nullptr, nullptr, cpu_handle(i)); }
    void create_cloud_resources() {
        hw_ = (w_ + 1) / 2; hh_ = (h_ + 1) / 2;
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        cur0_ = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "sky cloud march");
        cur1_ = texture(DXGI_FORMAT_R16G16_FLOAT, "sky cloud distance");
        for (int k = 0; k < 2; ++k) {
            hist0_[k] = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "sky cloud history");
            hist1_[k] = texture(DXGI_FORMAT_R16G16_FLOAT, "sky cloud history shade");
        }
        uav(cur0_, kDescMarchUav); uav(cur1_, kDescMarchUav + 1);
        for (int p = 0; p < 2; ++p) {      // p = the history read; the other one is written
            const uint32_t s = p ? kDescResSrv1 : kDescResSrv0, u = p ? kDescResUav1 : kDescResUav0;
            srv(cur0_, s); srv(cur1_, s + 1); srv(hist0_[p], s + 2); srv(hist1_[p], s + 3);
            uav(hist0_[1 - p], u); uav(hist1_[1 - p], u + 1);
        }
        srv(hist0_[0], kDescFinal0); srv(hist1_[0], kDescFinal0 + 1);
        srv(hist0_[1], kDescFinal1); srv(hist1_[1], kDescFinal1 + 1);
    }
    static void invert3(const float m[3][4], float out[3][3]) {      // inverse of the 3 x 3 part of a view -> world matrix
        const float a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2], g = m[2][0], h = m[2][1], i = m[2][2];
        const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
        const float r = std::fabs(det) > 1e-12f ? 1.0f / det : 0.0f;
        out[0][0] = (e * i - f * h) * r; out[0][1] = (c * h - b * i) * r; out[0][2] = (b * f - c * e) * r;
        out[1][0] = (f * g - d * i) * r; out[1][1] = (a * i - c * g) * r; out[1][2] = (c * d - a * f) * r;
        out[2][0] = (d * h - e * g) * r; out[2][1] = (b * g - a * h) * r; out[2][2] = (a * e - b * d) * r;
    }
    void prepare_clouds(Ctx& x, const SkyConstants& k, float ref) {
        CloudConstants cc{};
        bool reuse = prev_valid_ && hist_valid_;
        if (reuse) {                                   // a camera cut (level change, respawn) starts the history afresh
            float d2 = 0.0f;
            for (int r = 0; r < 3; ++r) d2 += (k.v2w[r][3] - prev_k_.v2w[r][3]) * (k.v2w[r][3] - prev_k_.v2w[r][3]);
            if (d2 > 9.0f * ref * ref || k.window[0] != prev_k_.window[0] || k.window[2] != prev_k_.window[2]) reuse = false;
        }
        float inv[3][3] = {};
        invert3(prev_k_.v2w, inv);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) cc.pw2v[r][c] = inv[r][c];
            cc.pw2v[r][3] = -(inv[r][0] * prev_k_.v2w[0][3] + inv[r][1] * prev_k_.v2w[1][3] + inv[r][2] * prev_k_.v2w[2][3]);
        }
        std::memcpy(cc.pviewp, prev_k_.viewp, sizeof cc.pviewp);
        cc.pmisc[0] = prev_k_.frame[0]; cc.pmisc[1] = prev_k_.frame[1];
        cc.pmisc[2] = reuse ? 0.35f : 1.0f;
        cc.hsize[0] = static_cast<float>(hw_); cc.hsize[1] = static_cast<float>(hh_);
        static const float ox[4] = {0, 1, 1, 0}, oy[4] = {0, 1, 0, 1};
        const unsigned idx = frame_++ & 3u;
        cc.cmisc[0] = ox[idx]; cc.cmisc[1] = oy[idx]; cc.cmisc[2] = static_cast<float>(steps_); cc.cmisc[3] = static_cast<float>(idx & 1u);   // texels marched this frame: (x + y) & 1 == parity
        std::memcpy(x.cb_p + kCbStride, &cc, sizeof cc);
    }
    // several transitions in one ResourceBarrier call (one pipeline drain instead of one per resource)
    struct Move { ID3D12Resource* r; D3D12_RESOURCE_STATES* state; D3D12_RESOURCE_STATES to; };
    static void transitions(ID3D12GraphicsCommandList* cmd, std::initializer_list<Move> moves) {
        D3D12_RESOURCE_BARRIER b[8];
        UINT n = 0;
        for (const Move& m : moves) {
            if (*m.state == m.to) continue;
            b[n] = {};
            b[n].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[n].Transition.pResource = m.r;
            b[n].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b[n].Transition.StateBefore = *m.state; b[n].Transition.StateAfter = m.to;
            *m.state = m.to;
            ++n;
        }
        if (n) cmd->ResourceBarrier(n, b);
    }
    void clouds(ID3D12GraphicsCommandList* cmd, Ctx& x, D3D12_GPU_DESCRIPTOR_HANDLE colour_copy, D3D12_GPU_DESCRIPTOR_HANDLE depth) {
        (void)colour_copy;
        const D3D12_RESOURCE_STATES srv_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (cloud_run_) {
            const uint32_t p = pp_;
            // march into cur0 / cur1
            transitions(cmd, {{cur0_, &st_cur0_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS}, {cur1_, &st_cur1_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS}});
            cmd->SetComputeRootSignature(root_march_);
            cmd->SetComputeRootConstantBufferView(0, x.cb->GetGPUVirtualAddress());
            cmd->SetComputeRootConstantBufferView(1, x.cb->GetGPUVirtualAddress() + kCbStride);
            cmd->SetComputeRootDescriptorTable(2, depth);
            cmd->SetComputeRootShaderResourceView(3, lut_->GetGPUVirtualAddress());
            cmd->SetComputeRootDescriptorTable(4, gpu_handle(kDescMarchUav));
            cmd->SetPipelineState(pso_cmarch_);
            cmd->Dispatch((hw_ + 7) / 8, (hh_ + 7) / 8, 1);
            // resolve: reads cur0 / cur1 and history p, writes history 1 - p
            transitions(cmd, {{cur0_, &st_cur0_, srv_state}, {cur1_, &st_cur1_, srv_state}, {hist0_[p], &st_h0_[p], srv_state}, {hist1_[p], &st_h1_[p], srv_state},
                              {hist0_[1 - p], &st_h0_[1 - p], D3D12_RESOURCE_STATE_UNORDERED_ACCESS}, {hist1_[1 - p], &st_h1_[1 - p], D3D12_RESOURCE_STATE_UNORDERED_ACCESS}});
            cmd->SetComputeRootSignature(root_resolve_);
            cmd->SetComputeRootConstantBufferView(0, x.cb->GetGPUVirtualAddress());
            cmd->SetComputeRootConstantBufferView(1, x.cb->GetGPUVirtualAddress() + kCbStride);
            cmd->SetComputeRootDescriptorTable(2, gpu_handle(p ? kDescResSrv1 : kDescResSrv0));
            cmd->SetComputeRootDescriptorTable(3, gpu_handle(p ? kDescResUav1 : kDescResUav0));
            cmd->SetPipelineState(pso_cres_);
            cmd->Dispatch((hw_ + 7) / 8, (hh_ + 7) / 8, 1);
            final_ = 1 - p;
            pp_ = 1 - p;
            prev_k_ = cur_k_; prev_valid_ = true; hist_valid_ = true;
        } else {
            hist_valid_ = false;
        }
        transitions(cmd, {{hist0_[final_], &st_h0_[final_], srv_state}, {hist1_[final_], &st_h1_[final_], srv_state}});   // the aerial pass reads (hist0, hist1)[final_]
    }

    void build_root() {
        // b0 constants, t0 colour copy (table), t1 depth (table), t2 sky table (root SRV), u0 sky table (root UAV), b1 reset flag
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        for (int k = 0; k < 2; ++k) { ranges[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[k].NumDescriptors = 1; ranges[k].BaseShaderRegister = k; }
        D3D12_DESCRIPTOR_RANGE cloud_range{};      // t3, t4: the resolved half-resolution clouds (aerial pass only)
        cloud_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; cloud_range.NumDescriptors = 2; cloud_range.BaseShaderRegister = 3;
        D3D12_ROOT_PARAMETER p[7]{};
        p[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[6].DescriptorTable.NumDescriptorRanges = 1; p[6].DescriptorTable.pDescriptorRanges = &cloud_range;
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        for (int k = 0; k < 2; ++k) {
            p[1 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[1 + k].DescriptorTable.NumDescriptorRanges = 1; p[1 + k].DescriptorTable.pDescriptorRanges = &ranges[k];
        }
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[3].Descriptor.ShaderRegister = 2;
        p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; p[4].Descriptor.ShaderRegister = 0;
        p[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[5].Constants.ShaderRegister = 1; p[5].Constants.Num32BitValues = 1;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = half_ ? 7 : 6; rd.pParameters = p;
        ID3DBlob *blob = nullptr, *error = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
            std::string m = std::string("sky root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        const HRESULT hr = dev_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        blob->Release();
        check(hr, "sky root signature");
        if (half_) {
            create_cloud_resources();
            // march: b0, b2, depth t1, sky table t2 (root SRV), UAV table u1..u2
            // resolve: b0, b2, SRV table t3..t6, UAV table u1..u2
            D3D12_DESCRIPTOR_RANGE depth_r{}, srv4{}, uav2{};
            depth_r.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; depth_r.NumDescriptors = 1; depth_r.BaseShaderRegister = 1;
            srv4.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; srv4.NumDescriptors = 4; srv4.BaseShaderRegister = 3;
            uav2.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; uav2.NumDescriptors = 2; uav2.BaseShaderRegister = 1;
            const auto table = [](D3D12_ROOT_PARAMETER& q, const D3D12_DESCRIPTOR_RANGE& r) {
                q.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; q.DescriptorTable.NumDescriptorRanges = 1; q.DescriptorTable.pDescriptorRanges = &r;
            };
            const auto cbv = [](D3D12_ROOT_PARAMETER& q, UINT reg) { q.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; q.Descriptor.ShaderRegister = reg; };
            D3D12_ROOT_PARAMETER m[5]{}, r[4]{};
            cbv(m[0], 0); cbv(m[1], 2); table(m[2], depth_r);
            m[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; m[3].Descriptor.ShaderRegister = 2;
            table(m[4], uav2);
            cbv(r[0], 0); cbv(r[1], 2); table(r[2], srv4); table(r[3], uav2);
            const auto make = [&](D3D12_ROOT_PARAMETER* params, UINT n, ID3D12RootSignature*& out, const char* what) {
                D3D12_ROOT_SIGNATURE_DESC d{};
                d.NumParameters = n; d.pParameters = params;
                ID3DBlob *b = nullptr, *e = nullptr;
                if (FAILED(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e))) {
                    std::string msg = std::string(what) + ": " + (e ? static_cast<const char*>(e->GetBufferPointer()) : "?");
                    if (e) e->Release();
                    throw std::runtime_error(msg);
                }
                const HRESULT h2 = dev_->CreateRootSignature(0, b->GetBufferPointer(), b->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&out));
                b->Release();
                check(h2, what);
            };
            make(m, 5, root_march_, "sky cloud march root signature");
            make(r, 4, root_resolve_, "sky cloud resolve root signature");
        }
    }

    ID3DBlob* compile(const char* entry, const char* target) {
        const std::string source = std::string(kSkyAtmosphereHlsl) + kSkyPassHlsl;
        std::string cache;
        if (!cache_.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (char ch : source) { h ^= static_cast<uint8_t>(ch); h *= 1099511628211ull; }
            char name[128];
            std::snprintf(name, sizeof name, "/sky_%s_%u_%016llx.cso", entry, (msaa_ > 1 ? 1u : 0u) | (std::getenv("GDL_SCENE_SKY_VIEW") ? 2u : 0u) | (half_ ? 4u : 0u) | (std::getenv("GDL_SCENE_SKY_PANORAMA") ? 8u : 0u), static_cast<unsigned long long>(h));
            cache = cache_ + name;
            if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;      // a damaged file (power loss, full disk) is compiled again and replaced: it used to switch the sky off at every start
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) &&
                    std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n) &&
                    gdl::shader_cache_valid_dxbc(blob->GetBufferPointer(), static_cast<size_t>(n))) {
                    std::fclose(f);
                    return blob;
                }
                if (blob) blob->Release();
                std::fclose(f);
            }
        }
        // GDL_SCENE_SKY_VIEW=1 (diagnostic): the aerial pass shows its masks (red haze, green backdrop filter, blue clouds)
        static const bool view = std::getenv("GDL_SCENE_SKY_VIEW") != nullptr;
        D3D_SHADER_MACRO macros[5] = {};
        unsigned m = 0;
        if (msaa_ > 1) macros[m++] = {"SKY_MS", "1"};
        if (view) macros[m++] = {"SKY_DEBUG_VIEW", "1"};
        if (half_) macros[m++] = {"SKY_CLOUD_HALF", "1"};
        if (std::getenv("GDL_SCENE_SKY_PANORAMA")) macros[m++] = {"SKY_PANORAMA", "1"};   // diagnostic: every pixel shows the authored sky
        ID3DBlob *code = nullptr, *error = nullptr;
        const HRESULT hr = D3DCompile(source.data(), source.size(), "scene_sky", m ? macros : nullptr, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
        if (FAILED(hr)) {
            std::string message = std::string("sky shader ") + entry + ": " +
                (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
            if (error) error->Release();
            throw std::runtime_error(message);
        }
        if (error) error->Release();
        if (!cache.empty())
            gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }

    void create_pipelines() {
        // The entry points compile side by side (FXC is single-threaded; the two halves of the aerial pass take the longest, a few
        // seconds each on a cold cache). A failure is reported once every compile has finished.
        static constexpr const char* kEntry[11][2] = {{"VSSky", "vs_5_0"}, {"PSSkyBackground", "ps_5_0"}, {"PSSkyAerialEmpty", "ps_5_0"},
            {"PSSkyAerialSurface", "ps_5_0"}, {"CSSkyMeasure", "cs_5_0"}, {"CSSkyVoidScan", "cs_5_0"}, {"CSSkyVoidDist", "cs_5_0"},
            {"CSSkyVoidBits", "cs_5_0"}, {"CSSkyVoidOpen", "cs_5_0"}, {"CSCloudMarch", "cs_5_0"}, {"CSCloudResolve", "cs_5_0"}};
        const int n = half_ ? 11 : 9;
        std::future<ID3DBlob*> jobs[11];
        for (int k = 0; k < n; ++k) jobs[k] = std::async(std::launch::async, [this, k] { return compile(kEntry[k][0], kEntry[k][1]); });
        ID3DBlob* blob[11] = {};
        std::exception_ptr failed;
        for (int k = 0; k < n; ++k) {
            try { blob[k] = jobs[k].get(); } catch (...) { if (!failed) failed = std::current_exception(); }
        }
        if (failed) {
            for (ID3DBlob* b : blob) if (b) b->Release();
            std::rethrow_exception(failed);
        }
        ID3DBlob *vs = blob[0], *bg = blob[1], *air = blob[2], *air_s = blob[3], *cs = blob[4], *vscan = blob[5], *vdist = blob[6];
        pso_bg_ = graphics(vs, bg, false, 0);
        pso_air_ = graphics(vs, air, true, use_depth_ ? 1 : 0);
        pso_air_s_ = graphics(vs, air_s, true, use_depth_ ? 2 : 0);
        air_s->Release();
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
        cd.pRootSignature = root_;
        cd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
        check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_measure_)), "sky measure pipeline");
        cd.CS = {vscan->GetBufferPointer(), vscan->GetBufferSize()};
        check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_void_scan_)), "sky void scan pipeline");
        cd.CS = {vdist->GetBufferPointer(), vdist->GetBufferSize()};
        check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_void_dist_)), "sky void dist pipeline");
        vscan->Release(); vdist->Release();
        cd.CS = {blob[7]->GetBufferPointer(), blob[7]->GetBufferSize()};
        check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_void_bits_)), "sky void bits pipeline");
        cd.CS = {blob[8]->GetBufferPointer(), blob[8]->GetBufferSize()};
        check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_void_open_)), "sky void open pipeline");
        blob[7]->Release(); blob[8]->Release();
        if (half_) {
            ID3DBlob *cm = blob[9], *cr = blob[10];
            cd.pRootSignature = root_march_;
            cd.CS = {cm->GetBufferPointer(), cm->GetBufferSize()};
            check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_cmarch_)), "sky cloud march pipeline");
            cd.pRootSignature = root_resolve_;
            cd.CS = {cr->GetBufferPointer(), cr->GetBufferSize()};
            check(gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_cres_)), "sky cloud resolve pipeline");
            cm->Release(); cr->Release();
        }
        vs->Release(); bg->Release(); air->Release(); cs->Release();
    }
    ID3D12PipelineState* graphics(ID3DBlob* vs, ID3DBlob* ps, bool blend, int depth_mode) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_;
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        if (blend) {
            b.BlendEnable = TRUE;
            b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        }
        if (depth_mode > 0) {
            d.DepthStencilState.DepthEnable = TRUE;
            d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = depth_mode == 1 ? D3D12_COMPARISON_FUNC_EQUAL : D3D12_COMPARISON_FUNC_LESS;
            d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        }
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = msaa_;
        ID3D12PipelineState* pso = nullptr;
        check(gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), blend ? "sky aerial pipeline" : "sky background pipeline");
        return pso;
    }

    ID3D12Device* dev_ = nullptr;
    unsigned msaa_ = 1;
    int quality_ = 1;
    uint32_t w_ = 0, h_ = 0;
    std::string cache_;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState *pso_bg_ = nullptr, *pso_air_ = nullptr, *pso_air_s_ = nullptr, *pso_measure_ = nullptr;   // pso_air_: empty pixels, pso_air_s_: surfaces
    ID3D12PipelineState *pso_void_scan_ = nullptr, *pso_void_dist_ = nullptr;
    ID3D12PipelineState *pso_void_bits_ = nullptr, *pso_void_open_ = nullptr;   // open-void bit mask (sky_open_void)
    uint32_t mask_me_ = 1;                                                      // its float4 elements per row
    bool cells_ready_ = false;
    bool use_depth_ = false;
    uint32_t void_tw_ = 1, void_th_ = 1;
    // half-resolution clouds
    ID3D12DescriptorHeap* heap_ = nullptr;
    uint32_t base_ = 0, inc_ = 0, hw_ = 0, hh_ = 0;
    bool half_ = false, cloud_run_ = false, prev_valid_ = false, hist_valid_ = false;
    int steps_ = 4;   // half-resolution march: steps per ray per frame (the temporal accumulation supplies the rest)
    uint32_t pp_ = 0, final_ = 0, frame_ = 0;
    ID3D12RootSignature *root_march_ = nullptr, *root_resolve_ = nullptr;
    ID3D12PipelineState *pso_cmarch_ = nullptr, *pso_cres_ = nullptr;
    ID3D12Resource *cur0_ = nullptr, *cur1_ = nullptr, *hist0_[2] = {}, *hist1_[2] = {};
    D3D12_RESOURCE_STATES st_cur0_ = D3D12_RESOURCE_STATE_COMMON, st_cur1_ = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_STATES st_h0_[2] = {D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON}, st_h1_[2] = {D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON};
    SkyConstants cur_k_{}, prev_k_{};
    ID3D12Resource* lut_ = nullptr;
    D3D12_RESOURCE_STATES lut_state_ = D3D12_RESOURCE_STATE_COMMON;
    ID3D12QueryHeap* query_ = nullptr;
    uint64_t queue_freq_ = 0;
    bool reset_ = true, bg_wanted_ = false;
    SkyRealm realm_{};
    bool deck_world_below_ = false;
    float max_dist_ = 0.0f;
    int sky_hold_ = 0;
    uint32_t epoch_ = 0;
    Ctx ctx_[kFrameContexts];
};

} // namespace gdl::scene_render
