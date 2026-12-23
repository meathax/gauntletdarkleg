#pragma once
// Ray-traced lighting for the native scene renderer (D3D12 DXR 1.1 inline ray queries). docs/raytracing.md.
//
// Used by runtime/scene_render/scene_renderer.cpp only (header-only on purpose: the game's build lists the scene
// renderer's translation units explicitly, so this module adds no new one). The renderer
//   1. draws the opaque objects with two extra targets (gbuffer: view normal + the game's direct / ambient shade
//      terms + surface class; albedo: base texel + fog visibility), and registers every opaque object as an
//      instance (mesh = bottom-level structure, built once per decoded mesh; model-view = instance transform),
//   2. before the first translucent draw calls execute(): acceleration structures, trace, denoise, composite.
// Nothing here reads or writes guest memory; it only consumes what the renderer already has.

#include <d3d12.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "rt_shaders_dxil.h"
#include "rt_restir.h"
#include "../../frame_contexts.h"

namespace gdl::rt {

template <class T> struct Ref {
    T* p = nullptr;
    Ref() = default;
    Ref(const Ref& o) : p(o.p) { if (p) p->AddRef(); }
    Ref(Ref&& o) noexcept : p(o.p) { o.p = nullptr; }
    Ref& operator=(Ref o) { std::swap(p, o.p); return *this; }
    ~Ref() { if (p) p->Release(); }
    T* get() const { return p; }
    T** put() { if (p) { p->Release(); p = nullptr; } return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

// Quality levels of the option "Ray-traced lighting" (setting ray_traced_lighting, GDL_SCENE_RT).
enum Level : int { kOff = 0, kLow = 1, kMedium = 2, kHigh = 3, kUltra = 4 };
inline const char* level_name(int l) { return l == kLow ? "low" : l == kMedium ? "medium" : l == kHigh ? "high" : l == kUltra ? "ultra" : "off"; }
// "off" | "low" | "medium" | "high" | "ultra" | "on" (= medium) | "0".."4"; anything else is off.
inline int parse_level(const char* s) {
    if (!s || !*s) return kOff;
    const std::string v(s);
    if (v == "1" || v == "low") return kLow;
    if (v == "2" || v == "medium" || v == "on") return kMedium;
    if (v == "3" || v == "high") return kHigh;
    if (v == "4" || v == "ultra") return kUltra;
    return kOff;
}
// Path tracing (setting path_tracing, GDL_SCENE_PT): off | low | medium | high | ultra (unleashed) | on (= medium) | 0..4.
enum PtLevel : int { kPtOff = 0, kPtLow = 1, kPtMedium = 2, kPtHigh = 3, kPtUltra = 4 };
inline int parse_pt_level(const char* s) {
    if (!s || !*s) return kPtOff;
    const std::string v(s);
    if (v == "unleashed" || v == "ultra" || v == "4") return kPtUltra;
    return std::min(parse_level(s), static_cast<int>(kPtUltra));
}
inline constexpr int kMaxLights = 128;      // lights of one frame (path tracing); the direct tiers use at most 24
inline constexpr int kDefaultShadowLights = 4, kMaxShadowLights = 16;   // Params::shadow_lights (rt_shaders.hlsl kMaxExact)

// Checks the device for DXR tier 1.1, shader model 6.6 and resource binding tier 3. why: reason when false.
inline bool device_supported(ID3D12Device* dev, std::string* why) {
    auto fail = [&](const char* r) { if (why) *why = r; return false; };
    if (!dev) return fail("no device");
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5{};
    if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5)) || o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
        return fail("the GPU or driver has no DXR 1.1 (inline ray tracing)");
    D3D12_FEATURE_DATA_SHADER_MODEL sm{D3D_SHADER_MODEL_6_6};
    if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof sm)) || sm.HighestShaderModel < D3D_SHADER_MODEL_6_6)
        return fail("shader model 6.6 is not supported");
    D3D12_FEATURE_DATA_D3D12_OPTIONS o{};
    if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &o, sizeof o)) || o.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_3)
        return fail("resource binding tier 3 is not supported");
    Ref<ID3D12Device5> d5;
    if (FAILED(dev->QueryInterface(__uuidof(ID3D12Device5), reinterpret_cast<void**>(d5.put())))) return fail("no ID3D12Device5");
    if (why) why->clear();
    return true;
}

// One drawn batch of an instance (record of the shader's GeoRecord, 80 bytes).
struct GeoRecord {
    uint32_t vbase = 0, ibase = 0, tex = 0, lm = 0;
    float uvs[2] = {1, 1}, lms[2] = {1, 1};
    float uvx[4] = {1, 1, 0, 0};
    float c0[4] = {0, 0, 0, 0};    // brightness, alpha threshold, shade mode, class
    float tint[4] = {0.5f, 0.5f, 0.5f, 0};
    float material[4] = {0, 1, 0, 0}; // class, roughness, metallic, emission seen by bounce rays (0 = none)
};
static_assert(sizeof(GeoRecord) == 96);

// One batch of a mesh: an index range of the static index buffer (indices relative to the mesh's first vertex).
struct MeshBatch { uint32_t first_index = 0, index_count = 0; bool cutout = false; };

struct DynamicLight {
    float position_range[4] = {};        // view position, effective range (directional: range <= 0)
    float direction_kind[4] = {};        // view direction, kind (0 point, 1 directional)
    float color_intensity[4] = {};       // linear RGB, intensity
};
static_assert(sizeof(DynamicLight) == 48);

struct Params {
    int level = kMedium;
    int gi_level = kOff;           // independent RTGI; off, low, medium, high
    int debug_view = 0;            // 0 picture, 1 shadow, 2 ao, 3 gi, 4 composite factor
    uint32_t width = 0, height = 0;
    uint32_t window[4] = {0, 0, 0, 0};
    float viewp[4] = {}, screen[4] = {};
    float jitter[2] = {0, 0}, prev_jitter[2] = {0, 0};
    float light_vec[3] = {0, 0, 1}, light_intensity = 0;
    float shade[4] = {};
    float view_rot[9] = {};        // world -> view rotation, rows (view_matrix X/Y/Z basis as stored)
    float cam_y_world[3] = {0, 1, 0};
    float clear_rgb[3] = {0, 0, 0};
    float scene_scale = 10.0f;     // typical object radius in game units
    bool history_valid = false;
    // DLSS Ray Reconstruction (or another external denoiser) takes the noisy picture: the own temporal / spatial
    // denoiser is skipped and the composite uses the raw signals of this frame
    bool external_denoiser = false;
    DynamicLight lights[kMaxLights] = {};
    uint32_t light_count = 0;
    // Path tracing (docs/raytracing.md section 12): 0 off, 1 low, 2 medium, 3 high. When on, the trace pass samples the
    // lights from a view-space light grid (area lights), the bounce rays end in a world-space radiance cache, and
    // gi_level must carry the same tier (the renderer sets both). pt_adaptive scales the sample budget by the GPU time.
    int pt_level = 0;
    bool pt_adaptive = false;
    // Bounce lighting controls (docs/raytracing.md): bounce_quality 0..3 scales the bounce ray budget and cache update
    // rate (0 = no bounce at all, 3 = the tier's own budget); 4 = conservative: the cheapest bounce, traced every second
    // frame, one bounce deep, lifting the ambient only (fill_constants); bounce_depth 1..4 is the path-tracing indirect bounce count;
    // translucent_shadows 0..2 makes blended objects partial shadow occluders instead of letting all light through.
    int bounce_quality = 3;
    int bounce_depth = 2;
    int translucent_shadows = 0;
    // Shadowed lights: the brightest dynamic lights of each pixel (torches, spells, lava, effect lights) shaded exactly with their
    // own shadow ray every frame, so each of them casts its own shadow at once; the remaining lights share one sampled ray.
    // 1..16 (kMaxShadowLights); more costs one shadow ray per pixel each.
    int shadow_lights = kDefaultShadowLights;
    float cam_to_world[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};   // Mat34 of the game: columns x, y, z, then translation
    float world_to_view[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    // RT stays on the arcade's authored character and fog; these are no longer player options.
    float mood = 0.0f;
    float atmosphere = 0.0f;
    // Lighting mood and specular of the traced lights (scene_relight.h, docs/NEXTGEN_OPTIONS_relight.md). With on == false and
    // specular == 0 nothing below is read and the frame runs the unchanged shaders and constants (lighting_mood = arcade).
    struct Relight {
        bool on = false;                  // moody / dark on a gameplay frame
        bool props = false;               // pre-lit props stand in the light of their place (scene_render/scene_prop_light.h)
        float curve[3] = {1, 1, 0};       // baked-light curve s, p, floor (the bounce sees the compressed light maps and vertex shade)
        float unshaded = 1.0f;            // level of surfaces without baked light
        float pre_scale = 1.0f;           // vertex-shaded (pre-lit) surfaces: scale after the curve
        float actor_ambient = 1.0f;       // ambient share kept on game-lit actors
        float shadow_world = 0.70f;       // key-light shadow of nearby casters on world / pre-lit receivers (arcade 0.70)
        float shadow_far = 0.48f;         // ... of a distant occluder: the overhang rule (arcade 0.48)
        float ao_world = 0.38f;           // ambient occlusion on the light-mapped world (arcade 0.38)
        float ao_actor = 0.72f;           // ... on the ambient of lit / pre-lit objects (arcade 0.72)
        float self_floor = 0.45f;         // direct light an actor keeps inside its own shadow (arcade 0.45)
        float bounce_world = 0.5f;        // share of the bounce tint on the light-mapped world (arcade 0.5)
        float bounce_gain = 0.0f;         // added bounce strength
        float bounce_lo = 0.90f;          // lowest level the bounce may pull the ambient to (arcade 0.90)
        float specular = 0.0f;            // specular lobe of the traced lights: gain (0 = off)
        float specular_bound = 12.0f;     // its bound against the Lambert response (before Fresnel)
        float specular_size = 0.5f;       // how much the emitter's angular size widens the lobe
        float specular_roughness = 0.0f;  // test: roughness of every surface for the lobe (0 = the G-buffer's)
        float emit_scale = 1.0f;          // lightfix: exposure of the traced light per mood (x kLightExposure)
        float reach_scale = 1.0f;         // lightfix: reach of the dynamic lights per mood (x kLightReach): tighter pools in dark
        float knee_scale = 1.0f;          // lightfix: soft knee of the emitted light per mood (x kLightKnee / kPtKnee): brighter pool cores
        float world_floor = 0.0f;         // lightfix: least composite factor (shadow x occlusion x bounce) of the light-mapped world
        float emit_toe = 0.0f;            // dark world: irradiance below which the traced light's wide tail is taken down (0 = off)
    } relight;
    // Next-gen SDR RT extensions:
    //   rt_reflections: 0 off, 1 standard (checkerboard rough + full mirror), 2 high (full-res GGX VNDF on all glossy/wet/puddle/metal surfaces)
    //   enhanced_ao_shadows: restores elevation-biased floor RTAO + tight normal-offset character self-shadowing
    //   rgb_translucent_shadows: stained glass / crystal / acid translucent occluders cast jewel-toned RGB shadows
    int rt_reflections = 0;
    bool enhanced_ao_shadows = false;
    bool rgb_translucent_shadows = false;
    float viewp_prev[4] = {};
    float cur_to_prev[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    // heap indices of the main-pass targets (SRV)
    uint32_t srv_depth = 0, srv_gbuf = 0, srv_albedo = 0, srv_motion = 0, srv_colour = 0, srv_material = 0;
};

struct Timings { double as_ms = 0, trace_ms = 0, denoise_ms = 0, composite_ms = 0, pt_ms = 0; float pt_budget = 1.0f; };

class RtLighting {
public:
    static constexpr uint32_t kSlots = 80;           // descriptors used in the renderer's heap (31 UAV + 2 PT + 10 ReSTIR + 31 SRV, 6 spare)
    static constexpr uint32_t kMaxInstances = 8192, kMaxGeos = 65536;
    static constexpr uint64_t kScratch = 32ull << 20;

    // heap: the renderer's shader-visible CBV/SRV/UAV heap; first_slot..first_slot+kSlots-1 are ours.
    RtLighting(ID3D12Device* device, ID3D12DescriptorHeap* heap, uint32_t first_slot, uint32_t width, uint32_t height,
               ID3D12Resource* vb, ID3D12Resource* ib, bool path_tracing = false)
        : w_(width), h_(height), heap_(heap), first_(first_slot), vb_(vb), ib_(ib), pt_enabled_(path_tracing) {
        check(device->QueryInterface(__uuidof(ID3D12Device5), reinterpret_cast<void**>(dev_.put())), "ID3D12Device5");
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        // root signature from the compute shader (embedded RS), pipelines
        check(dev_->CreateRootSignature(0, kCSTrace, sizeof kCSTrace, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_.put())), "rt root signature");
        // every pipeline of the start (these, ReSTIR's, the composites) is one batch made side by side on the worker pool, each
        // through the on-disk pipeline library (scene_pso.h): they are compute / raster pipelines with inline ray queries
        gdl::pso::Batch batch;
        cs(batch, trace_, kCSTrace, sizeof kCSTrace);
        cs(batch, trace_split_, kCSTraceSplit, sizeof kCSTraceSplit);
        cs(batch, trace_refl_, kCSTraceRefl, sizeof kCSTraceRefl);
        cs(batch, trace_gi_, kCSTraceGi, sizeof kCSTraceGi);
        cs(batch, trace_gi_pt_, kCSTraceGiPt, sizeof kCSTraceGiPt);
        cs(batch, temporal_, kCSTemporal, sizeof kCSTemporal);
        cs(batch, atrous_, kCSAtrous, sizeof kCSAtrous);
        cs(batch, atrous1_, kCSAtrous1, sizeof kCSAtrous1);
        cs(batch, atrous2_, kCSAtrous2, sizeof kCSAtrous2);
        if (pt_enabled_) {
            cs(batch, grid_, kCSLightGrid, sizeof kCSLightGrid);
            cs(batch, cache_update_, kCSCacheUpdate, sizeof kCSCacheUpdate);
            cs(batch, cache_clear_, kCSCacheClear, sizeof kCSCacheClear);
            // world-space radiance cache (1 MB compact SoA key array + 16 MB payloads) and the view-space light grid: raw buffers, kept in UNORDERED_ACCESS
            cache_buf_ = committed(buffer_desc(kCacheKeyBytes + static_cast<uint64_t>(kCacheCells) * kCacheBytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
                                   D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "rt radiance cache");   // buffers start in COMMON and promote to UAV on first use
            grid_buf_ = committed(buffer_desc(static_cast<uint64_t>(kGridWords) * 4, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
                                  D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "rt light grid");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R32_TYPELESS; u.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            u.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
            u.Buffer.NumElements = static_cast<UINT>((kCacheKeyBytes + static_cast<uint64_t>(kCacheCells) * kCacheBytes) / 4);
            dev_->CreateUnorderedAccessView(cache_buf_.get(), nullptr, &u, cpu(first_ + kCacheSlot));
            u.Buffer.NumElements = kGridWords;
            dev_->CreateUnorderedAccessView(grid_buf_.get(), nullptr, &u, cpu(first_ + kGridSlot));
            if (restir_env_mode() != 0)
                restir_ = std::make_unique<RtRestir>(dev_.get(), heap_, first_ + kRestirSlot, width, height, rs_.get(), &batch);
        }
        ps(batch, composite_, kPSComposite, sizeof kPSComposite, "rt composite pipeline");
        ps(batch, composite_fast_, kPSCompositeFast, sizeof kPSCompositeFast, "rt composite fast pipeline");
        // character shading: the composite with the softened skin terminator and the smooth armour reflection weight
        ps(batch, composite_char_, kPSCompositeChar, sizeof kPSCompositeChar, "rt character composite pipeline");
        ps(batch, composite_char_fast_, kPSCompositeCharFast, sizeof kPSCompositeCharFast, "rt character composite fast pipeline");
        batch.run();
        // own targets: one UAV each, all kept in UNORDERED_ACCESS
        // the targets of the bounce, of the DLSS-RR guides and the light reservoirs of the (retired) per-pixel scatter are created on
        // the first frame that uses them (ensure_targets); until then a null view reads 0 and drops writes, which is what the
        // passes saw before from targets they never filled (a direct tier without RTGI saves 8 of 27 full-size targets, 0.3 GB at 1440p)
        for (int i = 0; i < kTexCount; ++i) {
            if (target_set(i) == 0) make_target(i);
            else null_target(i);
        }
        // per frame-context buffers: constants (UPLOAD), staging (UPLOAD) + GPU-local DEFAULT heap copies for instances, geo records, lights; TLAS and scratch
        for (Ctx& c : ctx_) {
            c.cb_p = map(c.cb, 4096);
            c.inst_p = map(c.inst_up, sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * kMaxInstances);
            c.geo_p = map(c.geo_up, sizeof(GeoRecord) * kMaxGeos);
            c.light_p = map(c.lights_up, sizeof(PtLight) * kMaxLights);       // always bound (root SRV t4), used by path tracing
            std::memset(c.light_p, 0, sizeof(PtLight) * kMaxLights);
            c.inst = committed(buffer_desc(sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * kMaxInstances), D3D12_HEAP_TYPE_DEFAULT,
                               D3D12_RESOURCE_STATE_COMMON, "rt instances");
            c.geo = committed(buffer_desc(sizeof(GeoRecord) * kMaxGeos), D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_STATE_COMMON, "rt geo records");
            c.lights = committed(buffer_desc(sizeof(PtLight) * kMaxLights), D3D12_HEAP_TYPE_DEFAULT,
                                 D3D12_RESOURCE_STATE_COMMON, "rt lights");
            c.scratch = committed(buffer_desc(kScratch, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), D3D12_HEAP_TYPE_DEFAULT,
                                  D3D12_RESOURCE_STATE_COMMON, "rt scratch");   // buffers start in COMMON and promote
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        in.Flags = tlas_flags_;
        in.NumDescs = kMaxInstances; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pi{};
        dev_->GetRaytracingAccelerationStructurePrebuildInfo(&in, &pi);
        tlas_scratch_size_ = align(pi.ScratchDataSizeInBytes, 256);
        for (Ctx& c : ctx_)
            c.tlas = committed(buffer_desc(align(pi.ResultDataMaxSizeInBytes, 256), D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), D3D12_HEAP_TYPE_DEFAULT,
                               D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, "tlas");
        D3D12_QUERY_HEAP_DESC qh{};
        qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = kQueries;
        check(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(qheap_.put())), "rt query heap");
        for (Ctx& c : ctx_) c.qbuf = committed(buffer_desc(8 * kQueries), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "rt query buffer");
        if (restir_) restir_->set_marker([this](ID3D12GraphicsCommandList* l, const char* label) { pmark(l, label); });
    }
    ~RtLighting() { print_profile(); }
    RtLighting(const RtLighting&) = delete;
    RtLighting& operator=(const RtLighting&) = delete;
    // Per-dispatch GPU profile (GDL_SCENE_RT_PROFILE=1): a timestamp after every pass; the destructor prints the median per
    // frame of each pass over the frames after the first 30 (tools: build/agent_perf_rt). Off: only the 6 coarse timestamps.
    static bool profiling() { static const bool on = [] { const char* v = std::getenv("GDL_SCENE_RT_PROFILE"); return v && *v && *v != '0'; }(); return on; }
    void pmark(ID3D12GraphicsCommandList* cmd, const char* label) {
        if (!prof_ || !c_ || c_->nq >= kQueries) return;
        cmd->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, c_->nq);
        c_->marks.push_back({label, c_->nq});
        ++c_->nq;
    }
    // host (render thread) time of the ray-tracing work of a frame, by label: profile only
    // At creation (the screen is still black): the pipelines the first ray-traced frame would otherwise create, about
    // 0.37 s of driver compile on the title screen's first frame (measured 2026-12-09, RTX 4090).
    void warm(bool relight, bool reflections) {     // one batch: the variants of both are made side by side
        gdl::pso::Batch batch;
        if (relight) use_relight(true, &batch);
        if (reflections) use_refl(relight, &batch);
        batch.run();
    }
    void host_ms(const char* label, double ms) { if (prof_) prof_.host_frame[label] += ms; }
    struct HostTimer {
        RtLighting* rt; const char* label; std::chrono::steady_clock::time_point t0;
        HostTimer(RtLighting* r, const char* l) : rt(r), label(l), t0(profiling() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
        ~HostTimer() { if (profiling()) rt->host_ms(label, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()); }
    };
    void print_profile() const {
        if (prof_ && prof_.host_frames > 0) {
            std::printf("rt host profile: %u frames (median per frame, ms):", prof_.host_frames);
            double total = 0;
            for (const auto& kv : prof_.host) {
                std::vector<float> v = kv.second;
                v.resize(prof_.host_frames, 0.0f);
                std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
                std::printf(" %s %.4f;", kv.first.c_str(), v[v.size() / 2]);
                total += v[v.size() / 2];
            }
            std::printf(" sum of medians %.4f\n", total);
        }
        if (!prof_ || prof_.frames == 0) return;
        std::printf("rt profile: %u frames (median per frame, ms):", prof_.frames);
        double total = 0;
        for (const auto& kv : prof_.ms) {
            std::vector<float> v = kv.second;
            v.resize(prof_.frames, 0.0f);       // frames without the pass count 0
            std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
            std::printf(" %s %.4f;", kv.first.c_str(), v[v.size() / 2]);
            total += v[v.size() / 2];
        }
        std::printf(" sum of medians %.4f\n", total);
    }

    // ---- frame recording (render thread)
    // Selects the frame context; its previous use must have finished (the renderer has waited for its fence).
    void set_character_composite(bool on) { character_composite_ = on; }     // character shading: skin shadow terminator, armour reflection weight
    void begin_frame(unsigned ctx, ID3D12CommandQueue* queue) {
        // The previous frame queued structure builds but never reached execute() (the renderer returns early with no
        // instance): they were never built, so forget them and let the renderer queue them again instead of tracing
        // against unbuilt memory.
        if (c_ && !c_->recorded && !c_->pending_blas.empty()) {
            const std::vector<const void*> unbuilt = c_->pending_blas;
            for (const void* key : unbuilt) forget_mesh(key);
        }
        if (restir_) restir_->first_pane();
        if (prof_ && !prof_.host_frame.empty()) {
            if (++prof_.host_seen > 30) {
                for (const auto& kv : prof_.host_frame) { auto& v = prof_.host[kv.first]; v.resize(prof_.host_frames, 0.0f); v.push_back(static_cast<float>(kv.second)); }
                ++prof_.host_frames;
            }
            prof_.host_frame.clear();
        }
        c_ = &ctx_[ctx & (kFrameContexts - 1u)];
        read_timings(*c_, queue);
        c_->dead.clear();
        for (const PoolRange& r : c_->dead_ranges) pool_free(r);
        c_->dead_ranges.clear();
        c_->n_inst = 0; c_->n_geo = 0; c_->n_lights = 0; c_->has_translucent = false; c_->scratch_used = 0; c_->pending_blas.clear();
        c_->recorded = false;
        // The context's last submission has finished: its DEFAULT-heap buffers decayed to COMMON when that ExecuteCommandLists
        // completed (D3D12 state decay of buffers), whatever state the recording left them in.
        c_->inst_state = c_->geo_state = c_->lights_state = D3D12_RESOURCE_STATE_COMMON;
        c_->marks.clear(); c_->nq = kCoarse;
    }
    // Is there a bottom-level structure for this mesh (or one queued this frame)? key: the mesh object.
    bool has_mesh(const void* key) const { return blas_.count(key) != 0; }
    // Queues the build of a mesh's bottom-level structure (static vertex/index buffers, 44-byte vertices).
    // False when this frame's scratch is used up (the mesh is retried next frame).
    bool add_mesh(const void* key, uint32_t vbase, uint32_t vertex_count, const std::vector<MeshBatch>& batches) {
        HostTimer ht(this, "host_blas");
        if (batches.empty()) return false;
        Blas b;
        b.geos.resize(batches.size());
        b.cut.resize(batches.size());
        for (size_t i = 0; i < batches.size(); ++i) {
            D3D12_RAYTRACING_GEOMETRY_DESC& g = b.geos[i];
            b.cut[i] = batches[i].cutout ? 1 : 0;
            g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            g.Flags = batches[i].cutout ? D3D12_RAYTRACING_GEOMETRY_FLAG_NONE : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
            g.Triangles.VertexBuffer.StartAddress = vb_->GetGPUVirtualAddress() + static_cast<uint64_t>(vbase) * 44;
            g.Triangles.VertexBuffer.StrideInBytes = 44;
            g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            g.Triangles.VertexCount = vertex_count;
            g.Triangles.IndexBuffer = ib_->GetGPUVirtualAddress() + static_cast<uint64_t>(batches[i].first_index) * 4;
            g.Triangles.IndexCount = batches[i].index_count;
            g.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        in.NumDescs = static_cast<UINT>(b.geos.size()); in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.pGeometryDescs = b.geos.data();
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pi{};
        dev_->GetRaytracingAccelerationStructurePrebuildInfo(&in, &pi);
        const uint64_t sc = align(pi.ScratchDataSizeInBytes, 256);
        if (c_->scratch_used + sc + tlas_scratch_size_ > kScratch) return false;
        b.scratch_offset = c_->scratch_used;
        c_->scratch_used += sc;
        // the structure lives in a shared pool buffer (a committed resource per mesh cost ~0.3 ms of render-thread time for every
        // new mesh: one per frame in the lava levels); very large ones still get their own resource
        if (!pool_alloc(align(pi.ResultDataMaxSizeInBytes, 256), b.range))
            b.res = committed(buffer_desc(align(pi.ResultDataMaxSizeInBytes, 256), D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, "blas");
        b.built = false;
        b.batch_count = static_cast<uint32_t>(batches.size());
        b.bytes = align(pi.ResultDataMaxSizeInBytes, 256);
        blas_bytes_ += b.bytes;
        blas_.emplace(key, std::move(b));
        c_->pending_blas.push_back(key);
        ++blas_built_;
        return true;
    }
    // The mesh object is gone (cache replaced or flushed); its structure is released once this frame has finished.
    void forget_mesh(const void* key) {
        auto it = blas_.find(key);
        if (it == blas_.end()) return;
        release(it->second, c_ != nullptr);
        blas_bytes_ -= it->second.bytes;
        blas_.erase(it);
    }
    void forget_all() {
        for (auto& kv : blas_) release(kv.second, false);
        blas_.clear(); blas_bytes_ = 0;
    }
    // GPU idle (after the renderer waited): drop released structures.
    void collect() {
        graveyard_.clear();
        for (const PoolRange& r : graveyard_ranges_) pool_free(r);
        graveyard_ranges_.clear();
        for (Ctx& c : ctx_) { c.dead.clear(); for (const PoolRange& r : c.dead_ranges) pool_free(r); c.dead_ranges.clear(); }
    }

    // One opaque object: transform = model-view rows (object -> view space), one record per batch of its mesh.
    // mask: 1 = light-mapped world, 2 = other objects.
    void add_instance(const void* mesh_key, const float rows[3][4], const GeoRecord* recs, uint32_t n, uint8_t mask, bool force_non_opaque) {
        HostTimer ht(this, "host_instances");
        auto it = blas_.find(mesh_key);
        if (it == blas_.end() || n != it->second.batch_count) return;
        if (c_->n_inst >= kMaxInstances || c_->n_geo + n > kMaxGeos) return;
        // Forcing the whole instance non-opaque sends every triangle of it through the alpha test of the ray queries. It is needed only
        // where a batch's texture is a cut-out now but its geometry was built opaque (the structure is shared by every instance of the
        // mesh and keeps the flags of its first textures); a batch without holes (every texel alpha >= 128/255) always passes the test,
        // so its opaque geometry gives the same hits without it.
        if (force_non_opaque) {
            bool mismatch = false;
            for (uint32_t i = 0; i < n && !mismatch; ++i) mismatch = recs[i].tint[3] > 0.0f && !it->second.cut[i];
            force_non_opaque = mismatch;
        }
        D3D12_RAYTRACING_INSTANCE_DESC d{};
        std::memcpy(d.Transform, rows, sizeof d.Transform);
        d.InstanceID = c_->n_geo;
        d.InstanceMask = mask;
        d.InstanceContributionToHitGroupIndex = 0;
        d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE | (force_non_opaque ? D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE : 0);
        d.AccelerationStructure = blas_va(it->second);
        std::memcpy(c_->inst_p + sizeof d * c_->n_inst, &d, sizeof d);
        std::memcpy(c_->geo_p + sizeof(GeoRecord) * c_->n_geo, recs, sizeof(GeoRecord) * n);
        if ((mask & 0x08u) != 0u) c_->has_translucent = true;
        c_->n_inst++; c_->n_geo += n;
    }
    uint32_t instances() const { return c_ ? c_->n_inst : 0; }
    // GPU addresses of this frame's top-level structure and geometry records (rt_volume.h shares the ray-traced scene)
    D3D12_GPU_VIRTUAL_ADDRESS tlas_address() const { return c_ && c_->tlas ? c_->tlas->GetGPUVirtualAddress() : 0; }
    D3D12_GPU_VIRTUAL_ADDRESS geo_address() const { return c_ && c_->geo ? c_->geo->GetGPUVirtualAddress() : 0; }
    uint32_t blas_count() const { return static_cast<uint32_t>(blas_.size()); }
    uint32_t blas_built_total() const { return blas_built_; }
    uint64_t blas_bytes() const { return blas_bytes_; }       // GPU memory of the bottom-level structures (prebuild result sizes)

    // Records the whole ray-traced lighting of the frame. On entry the main-pass targets (depth, gbuffer, albedo,
    // motion) must be in a shader-resource state and the colour target bound as the only render target with its
    // viewport / scissor; the descriptor heap must be set. Afterwards the graphics root signature is ours: the caller
    // restores its own bindings.
    void execute(ID3D12GraphicsCommandList* list, const Params& p) {
        HostTimer ht(this, "host_record");
        Ref<ID3D12GraphicsCommandList4> cmd;
        check(list->QueryInterface(__uuidof(ID3D12GraphicsCommandList4), reinterpret_cast<void**>(cmd.put())), "ID3D12GraphicsCommandList4");
        c_->recorded = true;
        cmark(cmd.get(), 0);
        // ---- stage active prefix of instance descriptors & geo records to DEFAULT heap (overlaps with BLAS builds)
        {
            D3D12_RESOURCE_BARRIER pre[2]{};
            UINT npre = 0;
            to_copy_dest(c_->n_inst > 0, c_->inst.get(), c_->inst_state, pre, npre);
            to_copy_dest(c_->n_geo > 0, c_->geo.get(), c_->geo_state, pre, npre);
            if (npre) cmd->ResourceBarrier(npre, pre);
            if (c_->n_inst > 0)
                cmd->CopyBufferRegion(c_->inst.get(), 0, c_->inst_up.get(), 0, sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * c_->n_inst);
            if (c_->n_geo > 0)
                cmd->CopyBufferRegion(c_->geo.get(), 0, c_->geo_up.get(), 0, sizeof(GeoRecord) * c_->n_geo);
        }
        // ---- bottom-level structures queued this frame, then the top level
        for (const void* key : c_->pending_blas) {
            auto it = blas_.find(key);
            if (it == blas_.end() || it->second.built) continue;    // (a key queued twice: forgotten and added again this frame)
            Blas& b = it->second;
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC d{};
            d.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            d.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
            d.Inputs.NumDescs = static_cast<UINT>(b.geos.size()); d.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            d.Inputs.pGeometryDescs = b.geos.data();
            d.DestAccelerationStructureData = blas_va(b);
            d.ScratchAccelerationStructureData = c_->scratch->GetGPUVirtualAddress() + b.scratch_offset;
            cmd->BuildRaytracingAccelerationStructure(&d, 0, nullptr);
            b.built = true;
            b.geos.clear(); b.geos.shrink_to_fit();
        }
        {
            D3D12_RESOURCE_BARRIER post[3]{};
            UINT npost = 0;
            if (!c_->pending_blas.empty()) {
                post[npost].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                post[npost].UAV.pResource = nullptr;                // the top level reads the new bottom levels
                ++npost;
            }
            if (c_->n_inst > 0 && c_->inst_state != D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) {
                post[npost].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                post[npost].Transition = {c_->inst.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, c_->inst_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
                c_->inst_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                ++npost;
            }
            if (c_->n_geo > 0 && c_->geo_state != kSrv) {
                post[npost].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                post[npost].Transition = {c_->geo.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, c_->geo_state, kSrv};
                c_->geo_state = kSrv;
                ++npost;
            }
            if (npost) cmd->ResourceBarrier(npost, post);
        }
        pmark(cmd.get(), "blas");
        {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC d{};
            d.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
            d.Inputs.Flags = tlas_flags_;
            d.Inputs.NumDescs = c_->n_inst; d.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            d.Inputs.InstanceDescs = c_->inst->GetGPUVirtualAddress();
            d.DestAccelerationStructureData = c_->tlas->GetGPUVirtualAddress();
            d.ScratchAccelerationStructureData = c_->scratch->GetGPUVirtualAddress() + (kScratch - tlas_scratch_size_);
            cmd->BuildRaytracingAccelerationStructure(&d, 0, nullptr);
        }
        uav_barrier(cmd.get(), c_->tlas.get());
        cmark(cmd.get(), 1, "tlas");

        ensure_targets(p);
        pic_history_ok_ = history_ok_;        // what same_picture() restores
        // ---- constants
        const int cur = static_cast<int>(frame_ & 1), prv = cur ^ 1;
        Cb cb{};
        const bool fresh = !(p.history_valid && history_ok_);
        adapt_ = p.pt_adaptive && p.pt_level > 0 && pt_enabled_;
        // extent of the window; 0 (not an unsigned wrap) when it is empty or inverted: gx/gy are then 0 and nothing is dispatched
        const uint32_t win_w = p.window[2] > p.window[0] ? p.window[2] - p.window[0] : 0u, win_h = p.window[3] > p.window[1] ? p.window[3] - p.window[1] : 0u;
        pt_pixels_ = static_cast<float>(std::max(1u, win_w)) * static_cast<float>(std::max(1u, win_h));
        pt_tier_ = p.pt_level;
        shadow_lights_ = std::clamp(p.shadow_lights, 1, kMaxShadowLights);
        fill_constants(cb, p, cur, prv);
        std::memcpy(c_->cb_p, &cb, sizeof cb);
        if (c_->n_lights > 0) {
            D3D12_RESOURCE_BARRIER b{};
            UINT nb = 0;
            to_copy_dest(true, c_->lights.get(), c_->lights_state, &b, nb);
            if (nb) cmd->ResourceBarrier(1, &b);
            cmd->CopyBufferRegion(c_->lights.get(), 0, c_->lights_up.get(), 0, sizeof(PtLight) * c_->n_lights);
        }
        use_relight(p.relight.on || p.relight.specular > 0.0f);
        const bool refl_on = p.rt_reflections > 0;
        if (refl_on) use_refl(relight_);
        const uint32_t gx = (win_w + 7) / 8, gy = (win_h + 7) / 8;
        const uint32_t tx = p.external_denoiser ? (w_ + 7) / 8 : gx, ty = p.external_denoiser ? (h_ + 7) / 8 : gy;

        cmd->SetComputeRootSignature(rs_.get());
        cmd->SetComputeRootConstantBufferView(0, c_->cb->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(2, c_->tlas->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(3, c_->geo->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(4, vb_->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(5, ib_->GetGPUVirtualAddress());
        const uint32_t zero4[12] = {};
        cmd->SetComputeRoot32BitConstants(1, 12, zero4, 0);
        const bool restir_on = restir_ && cb.pt0[0] > 0.5f;
        const RestirConfig rcfg = restir_on ? restir_config(pt_tier_, pt_budget_) : RestirConfig{};
        // Prepare read/write texture states ahead of CSLightGrid/CSCacheUpdate (which touch only buffers) so no extra
        // pipeline stall sits between cache_update and CSTrace.
        {
            BarrierBatch bb;
            bb.to(this, kRawSa, kUav);
            bb.to(this, cur == 0 ? kZn0 : kZn1, kUav);
            bb.to(this, kRawDl, kUav);
            if (tex_[kRawGi]) { bb.to(this, kRawGi, kUav); bb.to(this, kRawGe, kUav); }
            if (tex_[kReservoir0]) bb.to(this, cur == 0 ? kReservoir0 : kReservoir1, kUav);
            bb.to(this, prv == 0 ? kZn0 : kZn1, kSrv);
            bb.to(this, prv == 0 ? kHistSa0 : kHistSa1, kSrv);
            bb.to(this, prv == 0 ? kHistDl0 : kHistDl1, kSrv);
            if (tex_[kHistGi0]) { bb.to(this, prv == 0 ? kHistGi0 : kHistGi1, kSrv); bb.to(this, prv == 0 ? kHistGe0 : kHistGe1, kSrv); }
            if (tex_[kRawRefl]) { bb.to(this, kRawRefl, kUav); bb.to(this, prv == 0 ? kHistRefl0 : kHistRefl1, kSrv); }
            if (tex_[kRawShTint]) bb.to(this, kRawShTint, kUav);
            if (c_->lights_state == D3D12_RESOURCE_STATE_COPY_DEST) bb.to_res(c_->lights.get(), c_->lights_state, kSrv);
            bb.flush(cmd.get());
        }
        cmd->SetComputeRootShaderResourceView(6, c_->lights->GetGPUVirtualAddress());   // after its transition
        bool restir_lights_done = false;
        if (cb.pt0[0] > 0.5f) {
            // path tracing preparation: (a cut or a change of the cache layout empties the cache), then the view-space light grid
            // (scoped UAV barrier on grid_buf_ so CSCacheUpdate can read the grid for in-frustum bounce hits), then cache update + ReSTIR lights.
            if (fresh || pt_clear_) {
                cmd->SetPipelineState(cache_clear_.get());
                cmd->Dispatch((cb.pu0[2] + 1 + 63) / 64, 1, 1);
                uav_barrier(cmd.get(), cache_buf_.get());
                pt_clear_ = false;
                pmark(cmd.get(), "cache_clear");
            }
            cmd->SetPipelineState(grid_.get());
            cmd->Dispatch((kGridCells + 63) / 64, 1, 1);
            uav_barrier(cmd.get(), grid_buf_.get());
            if (prof_) pmark(cmd.get(), "light_grid");
            cmd->SetPipelineState(relight_ ? cache_update_rl_.get() : cache_update_.get());
            cmd->Dispatch((cb.pu1[3] + 63) / 64, 1, 1);
            if (restir_on && rcfg.di && gx && gy) {
                restir_->prepare_lights(cmd.get(), rcfg, cb.temporal[3] > 0.5f);
                restir_lights_done = true;
            }
            uav_barriers(cmd.get(), cache_buf_.get(), grid_buf_.get(), restir_lights_done ? restir_->aux_resource() : nullptr);
        }
        cmark(cmd.get(), 2, cb.pt0[0] > 0.5f ? "cache_update" : nullptr);
        // ReSTIR (path tracing): the trace pass leaves the dynamic light / the bounce to the reservoir passes (root constant flags);
        // their cost is part of the trace timing
        const bool interleaved = cb.emit[3] > 0.5f;
        uint32_t tf[12] = {};
        if (restir_on) tf[11] = RtRestir::trace_flags(rcfg, interleaved);
        const bool split_gi = interleaved && cb.counts[3] > 0.5f && cb.counts[1] > 0.5f && (tf[11] & 2u) == 0u;
        if (split_gi) tf[11] |= 4u;
        const bool lean_split = split_gi && (tf[11] & 1u) != 0u && !p.external_denoiser && cb.atmosphere[0] <= 0.0f;
        if (gx && gy) {
            if (tf[11] != 0u || restir_lights_done) cmd->SetComputeRoot32BitConstants(1, 12, tf, 0);
            cmd->SetPipelineState(lean_split ? (relight_ ? trace_split_rl_.get() : trace_split_.get())
                                             : (relight_ ? trace_rl_.get() : trace_.get()));      // with no instance every ray misses: unshadowed, unoccluded
            cmd->Dispatch(tx, ty, 1);
            if (prof_) { uav_barrier(cmd.get()); pmark(cmd.get(), "trace_main"); }      // profile only: trace / bounce / glossy apart
            if (lean_split && !refl_on && cb.quality[2] >= 3.0f && cb.counts[1] > 0.5f) {
                cmd->SetPipelineState(relight_ ? trace_refl_rl_.get() : trace_refl_.get());
                cmd->Dispatch(gx, gy, 1);
            }
            if (split_gi && !gi_rest_) {     // conservative bounce rest frame: CSTrace skips its bounce too (tf[11] bit 2)
                const uint32_t hw = (p.window[2] - (p.window[0] & ~1u) + 1u) / 2u;
                const uint32_t hh = (p.window[3] - (p.window[1] & ~1u) + 1u) / 2u;
                const bool gi_pt = cb.pt0[0] > 0.5f;
                cmd->SetPipelineState(gi_pt ? (relight_ ? trace_gi_pt_rl_.get() : trace_gi_pt_.get())
                                            : (relight_ ? trace_gi_rl_.get() : trace_gi_.get()));
                cmd->Dispatch((hw + 7u) / 8u, (hh + 7u) / 8u, 1);
                if (prof_) { uav_barrier(cmd.get()); pmark(cmd.get(), "trace_gi"); }
            }
            if (refl_on) {
                cmd->SetPipelineState(relight_ ? trace_glossy_rl_.get() : trace_glossy_.get());
                cmd->Dispatch(gx, gy, 1);
            }
        }
        // When ReSTIR DI is active and lights were prepared before CSTrace, CSTraceSplit, CSTraceRefl, CSTraceGiPt, and
        // CSRestirDi touch disjoint UAVs/pixels so they overlap with no barrier between them.
        const bool overlap_restir = restir_ && rcfg.di && restir_lights_done && gx && gy && !prof_;
        // Ordinary RT writes only the raw textures and current depth/normal.
        // The UAV -> SRV transitions below already order all those writes.
        // Keep the global fence for cache, reservoir and guide UAVs, and for
        // profiling where the timestamp must include completion of the trace.
        const bool trace_textures_only = cb.pt0[0] <= 0.5f && cb.atmosphere[0] <= 0.0f && !p.external_denoiser;
        if (!overlap_restir && (prof_ || !trace_textures_only)) {
            uav_barrier(cmd.get());
            pmark(cmd.get(), "trace");
        }
        const bool skip_restir_uav = !prof_ && !p.external_denoiser;
        if (restir_ && gx && gy) restir_->record(cmd.get(), rcfg, p.window, cb.temporal[3] > 0.5f, interleaved, restir_lights_done,
                                                 static_cast<uint32_t>(shadow_lights_), skip_restir_uav, tex_[kRawDl].get());
        cmark(cmd.get(), 3);
        const int zn_cur = cur == 0 ? kZn0 : kZn1;
        const int hist_sa_cur = cur == 0 ? kHistSa0 : kHistSa1;
        const int hist_gi_cur = cur == 0 ? kHistGi0 : kHistGi1;
        const int hist_dl_cur = cur == 0 ? kHistDl0 : kHistDl1;
        const int hist_ge_cur = cur == 0 ? kHistGe0 : kHistGe1;
        {
            // Transition raw trace outputs + zn_cur to SRV for CSTemporal / CSAtrous / PSComposite, and current history targets to UAV
            BarrierBatch bb;
            bb.to(this, kRawSa, kSrv);
            bb.to(this, zn_cur, kSrv);
            bb.to(this, kRawDl, kSrv);
            if (tex_[kRawGi]) { bb.to(this, kRawGi, kSrv); bb.to(this, kRawGe, kSrv); }
            if (tex_[kRawRefl]) bb.to(this, kRawRefl, kSrv);
            if (tex_[kRawShTint]) bb.to(this, kRawShTint, kSrv);
            if (gx && gy && !p.external_denoiser) {
                bb.to(this, hist_sa_cur, kUav);
                bb.to(this, hist_dl_cur, kUav);
                bb.to(this, kEmitIn, kUav);
                if (tex_[kHistGi0]) { bb.to(this, hist_gi_cur, kUav); bb.to(this, hist_ge_cur, kUav); }
                if (refl_on && tex_[kHistRefl0]) bb.to(this, cur == 0 ? kHistRefl0 : kHistRefl1, kUav);
            }
            bb.flush(cmd.get());
        }
        if (gx && gy && !p.external_denoiser) {
            const uint32_t ax = (win_w + 15) / 16, ay = (win_h + 15) / 16;   // 16 x 16 groups of the a-trous tiles
            const int hist_refl_cur = cur == 0 ? kHistRefl0 : kHistRefl1;
            const uint32_t tm_rc[12] = {srv_slot(kRawSa), srv_slot(kRawGi), srv_slot(kRawDl), srv_slot(kRawGe), srv_slot(zn_cur),
                                        0, 0, 0, 0, 0, 0, 0};
            cmd->SetComputeRoot32BitConstants(1, 12, tm_rc, 0);
            cmd->SetPipelineState(temporal_.get());
            cmd->Dispatch(gx, gy, 1);
            pmark(cmd.get(), "temporal");
            if (refl_on) {
                const uint32_t tr_rc[12] = {0u, srv_slot(kRawRefl), 0u, 0u, 0u, 0u, 0u, 0u, srv_slot(zn_cur), 0u, 0u, 0u};
                cmd->SetComputeRoot32BitConstants(1, 12, tr_rc, 0);
                cmd->SetPipelineState(temporal_refl_.get());
                cmd->Dispatch(gx, gy, 1);
                pmark(cmd.get(), "refl_temporal");
            }
            // a-trous: history -> A (1) -> B (2) -> A (4); emitted light always runs 2 passes: kEmitIn -> kFiltDlA -> kFiltDlB
            // Reflection a-trous (steps 1 and 2) touches disjoint resources and shares the same two barrier batches.
            // two passes end in the A targets as well (history -> B (1) -> A (2)); the bounce channel has its own count
            const bool two = atrous_two(p);
            const bool gi_two = two || gi_atrous_two_;
            const int sa_src[3] = {hist_sa_cur, two ? kFiltSaB : kFiltSaA, kFiltSaB};
            const int sa_dst[3] = {two ? kFiltSaB : kFiltSaA, two ? kFiltSaA : kFiltSaB, kFiltSaA};
            const int gi_src[3] = {hist_gi_cur, gi_two ? kFiltGiB : kFiltGiA, kFiltGiB};
            const int gi_dst[3] = {gi_two ? kFiltGiB : kFiltGiA, gi_two ? kFiltGiA : kFiltGiB, kFiltGiA};
            const int dl_src[3] = {kEmitIn, kFiltDlA, kFiltDlB};
            const int dl_dst[3] = {kFiltDlA, kFiltDlB, kFiltDlA};
            const int rf_src[2] = {hist_refl_cur, kFiltReflA};
            const int rf_dst[2] = {kFiltReflA, kFiltReflB};
            const uint32_t steps[3] = {1u, 2u, 4u};
            // bit 0: shadow / AO (direct RT on), bit 1: emitted light (steps 1 and 2 only: torch shadows stay crisp;
            // only when there is any: lights or RTGI), bit 2: bounce (RTGI on). Idle channels cost no taps.
            // (bounce off: counts[3] = 0, no bounce channel to filter)
            const uint32_t direct_bit = p.level > 0 ? 1u : 0u, gi_bit = (p.gi_level > 0 && cb.counts[3] > 0.5f) ? 4u : 0u;
            const uint32_t emit_bit = (p.light_count > 0 || p.gi_level > 0) ? 2u : 0u;
            const int n_passes = (two && gi_two) ? 2 : 3;
            for (int k = 0; k < n_passes; ++k) {
                const uint32_t kgi = (k < (gi_two ? 2 : 3)) ? gi_bit : 0u;
                const uint32_t kdirect = (k < (two ? 2 : 3)) ? direct_bit : 0u;
                const uint32_t flags = kdirect | kgi | (k < 2 ? emit_bit : 0u);
                {
                    BarrierBatch bb;
                    if (kdirect) { bb.to(this, sa_src[k], kSrv); bb.to(this, sa_dst[k], kUav); }
                    if (kgi && tex_[kFiltGiA]) { bb.to(this, gi_src[k], kSrv); bb.to(this, gi_dst[k], kUav); }
                    if (k < 2 && emit_bit) { bb.to(this, dl_src[k], kSrv); bb.to(this, dl_dst[k], kUav); }
                    if (k < 2 && refl_on) { bb.to(this, rf_src[k], kSrv); bb.to(this, rf_dst[k], kUav); }
                    bb.flush(cmd.get());
                }
                const uint32_t a[12] = {steps[k], srv_slot(sa_src[k]), slot(sa_dst[k]), flags,
                                        srv_slot(gi_src[k]), slot(gi_dst[k]), srv_slot(dl_src[k]), slot(dl_dst[k]),
                                        srv_slot(zn_cur), 0, 0, 0};
                cmd->SetComputeRoot32BitConstants(1, 12, a, 0);
                cmd->SetPipelineState(steps[k] == 1 ? atrous1_.get() : steps[k] == 2 ? atrous2_.get() : atrous_.get());   // one variant per step
                cmd->Dispatch(ax, ay, 1);
                if (k < 2) pmark(cmd.get(), k == 0 ? "atrous1" : "atrous2");
                if (k < 2 && refl_on) {
                    const uint32_t rr[12] = {steps[k], srv_slot(rf_src[k]), slot(rf_dst[k]), 0, 0, 0, 0, 0, srv_slot(zn_cur), 0, 0, 0};
                    cmd->SetComputeRoot32BitConstants(1, 12, rr, 0);
                    cmd->SetPipelineState(steps[k] == 1 ? atrous_refl1_.get() : atrous_refl_.get());
                    cmd->Dispatch(ax, ay, 1);
                    if (k == 1) pmark(cmd.get(), "refl_atrous");
                }
            }
            {
                // Transition final filtered targets to SRV for PSComposite
                BarrierBatch bb;
                bb.to(this, p.level > 0 ? kFiltSaA : hist_sa_cur, kSrv);
                if (tex_[kFiltGiA]) bb.to(this, kFiltGiA, kSrv);
                bb.to(this, kFiltDlB, kSrv);
                if (refl_on && tex_[kFiltReflB]) bb.to(this, kFiltReflB, kSrv);
                bb.flush(cmd.get());
            }
        }
        cmark(cmd.get(), 4, (gx && gy && !p.external_denoiser) ? (atrous_two(p) ? nullptr : "atrous4") : nullptr);   // the third pass runs unless both channels take two
        // ---- composite into the bound colour target
        cmd->SetGraphicsRootSignature(rs_.get());
        cmd->SetGraphicsRootConstantBufferView(0, c_->cb->GetGPUVirtualAddress());
        cmd->SetGraphicsRoot32BitConstants(1, 12, zero4, 0);
        cmd->SetGraphicsRootShaderResourceView(2, c_->tlas->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(3, c_->geo->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(4, vb_->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(5, ib_->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(6, c_->lights->GetGPUVirtualAddress());
        const bool comp_fast = p.debug_view == 0 && cb.atmosphere[0] <= 0.0f;
        cmd->SetPipelineState(comp_fast
            ? (relight_ ? (character_composite_ ? composite_char_rl_fast_.get() : composite_rl_fast_.get())
                        : (character_composite_ ? composite_char_fast_.get() : composite_fast_.get()))
            : (relight_ ? (character_composite_ ? composite_char_rl_.get() : composite_rl_.get())
                        : (character_composite_ ? composite_char_.get() : composite_.get())));
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(3, 1, 0, 0);
        cmark(cmd.get(), 5, character_composite_ ? "composite_char" : "composite");
        cmd->ResolveQueryData(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, c_->nq, c_->qbuf.get(), 0);
        ++frame_;
    }
    // Next frame has no usable history (cut, level change, first frame after a size change).
    void reset_history() { history_ok_ = pic_history_ok_ = false; }
    // Split screen: the next frame is another pane of the picture just traced (its own window of the same targets): it
    // reads and writes the same history buffers as the pane before it, so every pane keeps its own history. A reset before the
    // picture holds for all of its panes (the first pane's trace has set history_ok_ again).
    // pane: 1..3, the first pane is 0 (begin_frame).
    void same_picture(uint32_t pane) { if (frame_) --frame_; history_ok_ = pic_history_ok_; if (restir_) restir_->same_picture(pane); }
    bool history_ok() const { return history_ok_; }
    void mark_history() { history_ok_ = true; }
    const Timings& timings() const { return timings_; }
    // Guide buffers written by the trace pass when Params::external_denoiser (UNORDERED_ACCESS state).
    ID3D12Resource* rr_normals() const { return tex_[kRrNormals].get(); }
    ID3D12Resource* rr_specular() const { return tex_[kRrSpecular].get(); }

private:
    enum { kRawSa, kRawGi, kHistSa0, kHistSa1, kHistGi0, kHistGi1, kZn0, kZn1, kFiltSaA, kFiltSaB, kFiltGiA, kFiltGiB,
           kRrNormals, kRrSpecular, kReservoir0, kReservoir1,
           // emitted light (dynamic lights + emissive surfaces): raw dynamic, raw emissive surfaces, history, filtered
           kRawDl, kRawGe, kHistDl0, kHistDl1, kFiltDlA, kFiltDlB,
           // emissive-surface light (found by the bounce rays): history; total emitted light entering the filter
           kHistGe0, kHistGe1, kEmitIn,
           // full-scene glossy reflections + RGB translucent shadow tint (allocated lazily only when enabled)
           kRawRefl, kHistRefl0, kHistRefl1, kFiltReflA, kFiltReflB, kRawShTint, kTexCount,
           // path tracing: radiance cache and light grid (raw buffer UAVs)
           kCacheSlot = kTexCount, kGridSlot,
           // ReSTIR reservoirs and light map (rt_restir.h), path tracing only
           kRestirSlot, kSrvBase = kRestirSlot + RtRestir::kSlots, kSlotsUsed = kSrvBase + kTexCount };
    static_assert(kSlotsUsed <= kSlots);
    static constexpr D3D12_RESOURCE_STATES kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    static constexpr D3D12_RESOURCE_STATES kSrv = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    struct BarrierBatch {
        D3D12_RESOURCE_BARRIER b[32]{};
        UINT n = 0;
        void to(RtLighting* self, int i, D3D12_RESOURCE_STATES st) {
            if (!self->tex_[i] || self->tex_state_[i] == st) return;
            D3D12_RESOURCE_BARRIER& x = b[n++];
            x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            x.Transition.pResource = self->tex_[i].get();
            x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            x.Transition.StateBefore = self->tex_state_[i];
            x.Transition.StateAfter = st;
            self->tex_state_[i] = st;
        }
        void to_res(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur_st, D3D12_RESOURCE_STATES st) {
            if (!r || cur_st == st) return;
            D3D12_RESOURCE_BARRIER& x = b[n++];
            x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            x.Transition.pResource = r;
            x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            x.Transition.StateBefore = cur_st;
            x.Transition.StateAfter = st;
            cur_st = st;
        }
        void flush(ID3D12GraphicsCommandList* cmd) { if (n) { cmd->ResourceBarrier(n, b); n = 0; } }
    };
    // A staged DEFAULT-heap buffer about to receive this frame's copy: from COMMON (decayed, begin_frame) the copy promotes it
    // to COPY_DEST implicitly, so a barrier is needed only from another tracked state. The explicit COPY_DEST -> read
    // transition after the copy stays (a promoted write state is not promoted further).
    static void to_copy_dest(bool used, ID3D12Resource* r, D3D12_RESOURCE_STATES& st, D3D12_RESOURCE_BARRIER* out, UINT& n) {
        if (!used || st == D3D12_RESOURCE_STATE_COPY_DEST) return;
        if (st != D3D12_RESOURCE_STATE_COMMON) {
            out[n].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            out[n].Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            out[n].Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, st, D3D12_RESOURCE_STATE_COPY_DEST};
            ++n;
        }
        st = D3D12_RESOURCE_STATE_COPY_DEST;
    }
public:
    static constexpr uint32_t kCacheCells = 1u << 18, kCacheBytes = 64;
    static constexpr uint64_t kCacheKeyBytes = static_cast<uint64_t>(kCacheCells) * 4;
    static constexpr uint32_t kGridX = 24, kGridY = 14, kGridZ = 16, kGridCells = kGridX * kGridY * kGridZ, kGridStride = 17;
    static constexpr uint32_t kNewMax = 16384, kGridWords = kGridCells * kGridStride + 4 + 2 * kNewMax;     // cells, 2 counters, 2 lists of new cache cells
private:
    static constexpr uint32_t kCoarse = 6, kQueries = 48;
    struct Cb {
        float viewp[4], screen[4], rtsize[4], light_dir[4], up_dir[4], radii[4], counts[4], strength[4], shadeg[4], light[4], sky[4],
            window[4], jit[4], temporal[4], gi_ref[4], atmosphere[4], quality[4];
        uint32_t srv0[4], u0[4], u1[4], u2[4], u3[4], u4[4];
        float v2w[3][4];
        float emit[4];
        uint32_t u5[4], u6[4], u7[4];
        float light_data[72][4];
        // path tracing
        float pt0[4];       // tier, budget (0.35..1), cache cell size (world units), frame
        float pt1[4];       // light candidates per pixel, cache rays per cell, bounce damping, light count
        float pt2[4];       // grid near z, grid z slices per octave, cache emitter gain, cache light history
        uint32_t pu0[4];    // heap index of the cache, of the light grid, cache slot mask, cache cells touched per frame
        uint32_t pu1[4];    // grid x, y, z, cache cells updated per frame
        float c2w[3][4];    // camera (view) -> world rows
        float w2v[3][4];    // world -> camera (view) rows
        float pt3[4];       // composite knee of the emitted light, bounce damping of the lights in the cache, crowd easing
        float pt4[4];       // bounce quality 0..3, bounce depth 1..4, translucent shadows level 0..2, reserved
        float rl0[4], rl1[4], rl2[4], rl3[4];   // lighting mood / specular (rt_shaders.hlsl, GDL_RELIGHT variants only)
        uint32_t u8[4], u9[4];
        float viewp_prev[4], c2p[3][4];
    };
    struct PtLight { float pos_range[4], color_intensity[4], radius[4]; };      // t4: position + range, colour + intensity, emitter radius
    static_assert(sizeof(PtLight) == 48);
    // bottom-level structure pool: chunks of kPoolChunk bytes in the acceleration-structure state, first-fit free lists (256-byte aligned)
    static constexpr uint64_t kPoolChunk = 8ull << 20;
    struct PoolRange { int32_t chunk = -1; uint64_t offset = 0, size = 0; };
    struct Blas { Ref<ID3D12Resource> res; PoolRange range; std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geos; uint64_t scratch_offset = 0; uint32_t batch_count = 0; bool built = false; uint64_t bytes = 0;
                  std::vector<uint8_t> cut; };     // per batch: built as a cut-out (non-opaque geometry, alpha-tested)
    struct Ctx {
        Ref<ID3D12Resource> cb, inst_up, geo_up, lights_up, inst, geo, lights, scratch, tlas, qbuf;
        uint8_t *cb_p = nullptr, *inst_p = nullptr, *geo_p = nullptr, *light_p = nullptr;
        D3D12_RESOURCE_STATES inst_state = D3D12_RESOURCE_STATE_COMMON;
        D3D12_RESOURCE_STATES geo_state = D3D12_RESOURCE_STATE_COMMON;
        D3D12_RESOURCE_STATES lights_state = D3D12_RESOURCE_STATE_COMMON;
        uint32_t n_inst = 0, n_geo = 0, n_lights = 0;
        bool has_translucent = false;
        uint64_t scratch_used = 0;
        std::vector<const void*> pending_blas;
        std::vector<Ref<ID3D12Resource>> dead;
        std::vector<PoolRange> dead_ranges;     // pool ranges released while this context recorded: freed when it is reused
        bool recorded = false;
        struct Mark { const char* label; uint32_t q; };
        std::vector<Mark> marks;            // timestamps in recording order (label: the work since the previous one; null = not reported)
        uint32_t nq = kCoarse;
    };
    struct Profile {
        bool on = false;
        uint32_t frames = 0, seen = 0, host_frames = 0, host_seen = 0;
        std::map<std::string, std::vector<float>> ms, host;
        std::map<std::string, double> host_frame;
        explicit operator bool() const { return on; }
    };
    // a coarse timestamp (fixed index 0..5); label: also reported by the profile as the work since the previous timestamp
    void cmark(ID3D12GraphicsCommandList* cmd, uint32_t index, const char* label = nullptr) {
        cmd->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, index);
        c_->marks.push_back({label, index});
    }

    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) { char b[96]; std::snprintf(b, sizeof b, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr)); throw std::runtime_error(b); }
    }
    // full-size targets: 0 = always, 1 = bounce (RTGI or path tracing), 2 = DLSS-RR guides, 3 = light reservoirs,
    // 4 = glossy reflections, 5 = RGB translucent shadow tint
    static int target_set(int i) {
        switch (i) {
        case kRawGi: case kHistGi0: case kHistGi1: case kFiltGiA: case kFiltGiB: case kRawGe: case kHistGe0: case kHistGe1: return 1;
        case kRrNormals: case kRrSpecular: return 2;
        case kReservoir0: case kReservoir1: return 3;
        case kRawRefl: case kHistRefl0: case kHistRefl1: case kFiltReflA: case kFiltReflB: return 4;
        case kRawShTint: return 5;
        default: return 0;
        }
    }
    // Compact target formats where alpha / extra channels fit in 32 bits: halves VRAM & cache bandwidth across temporal/atrous/composite
    // The filtered reflection is shown as it is (a mirror image on water, ice, metal), not multiplied by an albedo like the
    // other signals: R11G11B10 (6/6/5 mantissa bits) bands and shifts the hue of dark blues and greens, so the High / Ultra
    // tiers, high reflections and path tracing keep RGBA16F there (refl_full_, ensure_targets); lower tiers keep the compact
    // format (about 0.05 ms at 4K). The shaders write alpha 1 and mark validity in rgb > 0, which both formats hold.
    DXGI_FORMAT target_format(int i) const {
        if (i == kRrSpecular || i == kRawShTint) return DXGI_FORMAT_R8G8B8A8_UNORM;
        if (i == kRawSa) return DXGI_FORMAT_R16G16_FLOAT;
        if (i == kHistSa0 || i == kHistSa1 || i == kFiltSaA || i == kFiltSaB || i == kZn0 || i == kZn1) return DXGI_FORMAT_R32_UINT;
        if (i == kFiltReflA || i == kFiltReflB) return refl_full_ ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R11G11B10_FLOAT;
        if (i == kRawGe || i == kHistGe0 || i == kHistGe1 || i == kFiltDlB || i == kFiltGiA || i == kFiltGiB) return DXGI_FORMAT_R11G11B10_FLOAT;
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    }
    void make_target(int i) {
        const DXGI_FORMAT f = target_format(i);
        tex_[i] = committed(tex_desc(w_, h_, f, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), D3D12_HEAP_TYPE_DEFAULT,
                            kUav, "rt target");
        tex_state_[i] = kUav;
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = f; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        dev_->CreateUnorderedAccessView(tex_[i].get(), nullptr, &u, cpu(first_ + i));
        D3D12_SHADER_RESOURCE_VIEW_DESC s{};
        s.Format = f; s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1;
        s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        dev_->CreateShaderResourceView(tex_[i].get(), &s, cpu(first_ + kSrvBase + i));
    }
    void null_target(int i) {
        const DXGI_FORMAT f = target_format(i);
        tex_state_[i] = kUav;
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = f; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        dev_->CreateUnorderedAccessView(nullptr, nullptr, &u, cpu(first_ + i));
        D3D12_SHADER_RESOURCE_VIEW_DESC s{};
        s.Format = f; s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1;
        s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        dev_->CreateShaderResourceView(nullptr, &s, cpu(first_ + kSrvBase + i));
    }
    // creates the targets this frame needs; new history targets start without history
    void ensure_targets(const Params& p) {
        const bool need[6] = {true, (pt_enabled_ && p.pt_level > 0) || p.gi_level > 0, p.external_denoiser, p.atmosphere > 0.0f,
                              p.rt_reflections > 0, p.translucent_shadows > 0 && p.rgb_translucent_shadows};   // (with the option, not with the first translucent caster: no allocation in play)
        // reflection filter precision follows the tier (target_format): a change remakes both targets; the old ones may still be
        // read by the frame in flight on the other context, so they are released with this context's next reuse
        const bool refl_full = p.level >= kHigh || p.rt_reflections >= 2 || (pt_enabled_ && p.pt_level > 0);
        if (refl_full != refl_full_) {
            refl_full_ = refl_full;
            for (int i : {kFiltReflA, kFiltReflB})
                if (tex_[i]) { c_->dead.push_back(std::move(tex_[i])); tex_[i] = {}; null_target(i); }
        }
        for (int i = 0; i < kTexCount; ++i) {
            const int set = target_set(i);
            if (tex_[i] || !need[set]) continue;
            // the shadow tint and the guides are written and read within a frame: they carry no history to restart
            if (set != 2 && set != 5) history_ok_ = false;   // reset first: a throw part way keeps the rest from reading unmade history
            make_target(i);
        }
    }
    static uint64_t align(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }
    D3D12_GPU_VIRTUAL_ADDRESS blas_va(const Blas& b) const {
        return b.range.chunk >= 0 ? pool_chunks_[static_cast<size_t>(b.range.chunk)]->GetGPUVirtualAddress() + b.range.offset : b.res->GetGPUVirtualAddress();
    }
    void release(Blas& b, bool this_frame) {
        if (b.range.chunk >= 0) { if (this_frame) c_->dead_ranges.push_back(b.range); else graveyard_ranges_.push_back(b.range); }
        else if (this_frame) c_->dead.push_back(b.res);
        else graveyard_.push_back(b.res);
    }
    bool pool_alloc(uint64_t size, PoolRange& out) {
        if (size > kPoolChunk / 2) return false;
        for (size_t c = 0; c <= pool_chunks_.size(); ++c) {
            if (c == pool_chunks_.size()) {
                pool_chunks_.push_back(committed(buffer_desc(kPoolChunk, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), D3D12_HEAP_TYPE_DEFAULT,
                                                 D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, "blas pool"));
                pool_free_.push_back({{0, kPoolChunk}});
            }
            auto& fl = pool_free_[c];
            for (size_t i = 0; i < fl.size(); ++i) {
                if (fl[i].second < size) continue;
                out.chunk = static_cast<int32_t>(c); out.offset = fl[i].first; out.size = size;
                fl[i].first += size; fl[i].second -= size;
                if (fl[i].second == 0) fl.erase(fl.begin() + static_cast<std::ptrdiff_t>(i));
                return true;
            }
        }
        return false;
    }
    void pool_free(const PoolRange& r) {
        if (r.chunk < 0) return;
        auto& fl = pool_free_[static_cast<size_t>(r.chunk)];
        auto it = std::lower_bound(fl.begin(), fl.end(), std::make_pair(r.offset, uint64_t{0}));
        it = fl.insert(it, {r.offset, r.size});
        if (it + 1 != fl.end() && it->first + it->second == (it + 1)->first) { it->second += (it + 1)->second; fl.erase(it + 1); }
        if (it != fl.begin() && (it - 1)->first + (it - 1)->second == it->first) { (it - 1)->second += it->second; fl.erase(it); }
    }
    static D3D12_RESOURCE_DESC buffer_desc(uint64_t size, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = flags;
        return d;
    }
    static D3D12_RESOURCE_DESC tex_desc(uint32_t w, uint32_t h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = f; d.SampleDesc.Count = 1; d.Flags = flags;
        return d;
    }
    Ref<ID3D12Resource> committed(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        Ref<ID3D12Resource> r;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(r.put())), what);
        return r;
    }
    uint8_t* map(Ref<ID3D12Resource>& r, uint64_t size) {
        r = committed(buffer_desc(size), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "rt upload");
        void* q = nullptr;
        check(r->Map(0, nullptr, &q), "Map");
        return static_cast<uint8_t*>(q);
    }
    // Lighting mood / specular of the traced lights: the Rl variants of the shaders that read them (rt_shaders.hlsl GDL_RELIGHT),
    // created on the first frame that needs them. Off: the pipelines of the unchanged shaders, as before.
    // outer: the caller's batch (warm), which runs them; without one the missing pipelines are made here, side by side.
    void use_relight(bool on, gdl::pso::Batch* outer = nullptr) {
        relight_ = on;
        gdl::pso::Batch own;
        gdl::pso::Batch& b = outer ? *outer : own;
        if (restir_) restir_->use_relight(on, &b);
        if (on && !composite_char_rl_fast_) {      // the marker: a creation that threw part way is repeated, never half used
            cs(b, trace_rl_, kCSTraceRl, sizeof kCSTraceRl);
            cs(b, trace_split_rl_, kCSTraceSplitRl, sizeof kCSTraceSplitRl);
            cs(b, trace_refl_rl_, kCSTraceReflRl, sizeof kCSTraceReflRl);
            cs(b, trace_gi_rl_, kCSTraceGiRl, sizeof kCSTraceGiRl);
            cs(b, trace_gi_pt_rl_, kCSTraceGiPtRl, sizeof kCSTraceGiPtRl);
            if (pt_enabled_) cs(b, cache_update_rl_, kCSCacheUpdateRl, sizeof kCSCacheUpdateRl);
            ps(b, composite_rl_, kPSCompositeRl, sizeof kPSCompositeRl, "rt composite pipeline (relight)");
            ps(b, composite_rl_fast_, kPSCompositeRlFast, sizeof kPSCompositeRlFast, "rt composite fast pipeline (relight)");
            ps(b, composite_char_rl_, kPSCompositeCharRl, sizeof kPSCompositeCharRl, "rt character composite pipeline (relight)");
            ps(b, composite_char_rl_fast_, kPSCompositeCharRlFast, sizeof kPSCompositeCharRlFast, "rt character composite fast pipeline (relight)");
            b.on_fail([this] { composite_char_rl_fast_ = {}; });
        }
        own.run();
    }
    void use_refl(bool relight, gdl::pso::Batch* outer = nullptr) {
        gdl::pso::Batch own;
        gdl::pso::Batch& b = outer ? *outer : own;
        if (!atrous_refl_) {
            cs(b, trace_glossy_, kCSTraceGlossy, sizeof kCSTraceGlossy);
            cs(b, temporal_refl_, kCSTemporalRefl, sizeof kCSTemporalRefl);
            cs(b, atrous_refl1_, kCSAtrousRefl1, sizeof kCSAtrousRefl1);
            cs(b, atrous_refl_, kCSAtrousRefl, sizeof kCSAtrousRefl);
            b.on_fail([this] { atrous_refl_ = {}; });
        }
        if (relight && !trace_glossy_rl_) cs(b, trace_glossy_rl_, kCSTraceGlossyRl, sizeof kCSTraceGlossyRl);
        own.run();
    }
    // batch entries: one pipeline into its own slot (the slots of a batch are distinct, so the jobs share nothing)
    void cs(gdl::pso::Batch& b, Ref<ID3D12PipelineState>& dst, const uint8_t* code, size_t n) {
        b.add([this, &dst, code, n] { dst = compute(code, n); });
    }
    void ps(gdl::pso::Batch& b, Ref<ID3D12PipelineState>& dst, const uint8_t* code, size_t n, const char* what) {
        b.add([this, &dst, code, n, what] { dst = composite(code, n, what); });
    }
    // the composite: full-screen triangle, dual-source blend into the RGBA8 picture
    Ref<ID3D12PipelineState> composite(const uint8_t* code, size_t n, const char* what) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs_.get();
        d.VS = {kVSComposite, sizeof kVSComposite};
        d.PS = {code, n};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_SRC1_COLOR;     // dst * mul + add
        b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        Ref<ID3D12PipelineState> p;
        check(gdl::pso::create_graphics(dev_.get(), &d, GDL_PSO_SITE, reinterpret_cast<void**>(p.put())), what);
        return p;
    }
    // any thread; through the on-disk pipeline library (scene_pso.h)
    Ref<ID3D12PipelineState> compute(const uint8_t* code, size_t n) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs_.get(); d.CS = {code, n};
        Ref<ID3D12PipelineState> p;
        check(gdl::pso::create_compute(dev_.get(), &d, GDL_PSO_SITE, reinterpret_cast<void**>(p.put())), "rt compute pipeline");
        return p;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t i) const { auto h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * inc_; return h; }
    uint32_t slot(int t) const { return first_ + static_cast<uint32_t>(t); }
    uint32_t srv_slot(int t) const { return first_ + kSrvBase + static_cast<uint32_t>(t); }
    static void uav_barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r = nullptr) {
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = r;
        cmd->ResourceBarrier(1, &b);
    }
    static void uav_barriers(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r0, ID3D12Resource* r1 = nullptr, ID3D12Resource* r2 = nullptr) {
        D3D12_RESOURCE_BARRIER b[3]{};
        UINT n = 0;
        if (r0) { b[n].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[n].UAV.pResource = r0; ++n; }
        if (r1) { b[n].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[n].UAV.pResource = r1; ++n; }
        if (r2) { b[n].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[n].UAV.pResource = r2; ++n; }
        if (n) cmd->ResourceBarrier(n, b);
    }
    void read_timings(Ctx& c, ID3D12CommandQueue* queue) {
        if (!c.recorded || !queue) return;
        UINT64 freq = 0;
        uint64_t* t = nullptr;
        D3D12_RANGE rr{0, 8 * static_cast<SIZE_T>(c.nq)};
        if (FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(c.qbuf->Map(0, &rr, reinterpret_cast<void**>(&t)))) return;
        const double k = 1000.0 / static_cast<double>(freq);
        timings_.as_ms = (t[1] - t[0]) * k; timings_.pt_ms = (t[2] - t[1]) * k; timings_.trace_ms = (t[3] - t[2]) * k;
        timings_.denoise_ms = (t[4] - t[3]) * k; timings_.composite_ms = (t[5] - t[4]) * k;
        if (prof_ && ++prof_.seen > 30) {
            std::map<std::string, float> frame;
            for (size_t i = 1; i < c.marks.size(); ++i)
                if (c.marks[i].label) frame[c.marks[i].label] += static_cast<float>((t[c.marks[i].q] - t[c.marks[i - 1].q]) * k);
            for (const auto& kv : frame) { auto& v = prof_.ms[kv.first]; v.resize(prof_.frames, 0.0f); v.push_back(kv.second); }
            ++prof_.frames;
        }
        if (adapt_ && pt_tier_ > 0) {
            // adaptive sample budget: the lighting that scales (cache update, light grid, trace, denoise) against the target
            // of the tier, which scales with the pixels traced (6 ms at 2560x1440 on High, 4 on Medium, 2.5 on Low)
            static const float target[4] = {0.0f, 2.5f, 4.0f, 6.0f};
            static const float tscale = pt_env("GDL_SCENE_PT_TARGET_SCALE", 1.0f);      // test hook: tighten the target to see the budget adapt
            const double tgt = target[std::clamp(pt_tier_, 0, 3)] * std::clamp(pt_pixels_ / (2560.0f * 1440.0f), 0.35f, 2.5f) * tscale;
            const double cost = timings_.pt_ms + timings_.trace_ms + timings_.denoise_ms;
            if (cost > tgt * 1.08) pt_budget_ = std::max(0.35f, pt_budget_ - 0.06f);
            else if (cost < tgt * 0.75) pt_budget_ = std::min(1.0f, pt_budget_ + 0.02f);
        } else pt_budget_ = 1.0f;
        timings_.pt_budget = pt_budget_;
        D3D12_RANGE wr{0, 0};
        c.qbuf->Unmap(0, &wr);
    }

    static constexpr float kLightReach = 2.5f;
    // Art constants of the emitted light (the estimators themselves are unbiased: debug view 12 reproduces the plain sum of the
    // lights, tools/gpu/rt/rt_estimator_check.py). One exposure and one knee serve every tier and path tracing alike; the tier
    // table below only adds the small step per tier.
    static constexpr float kLightExposure = 2.6f;   // GDL_SCENE_LIGHT_EXPOSURE: gain on albedo x irradiance of the dynamic lights
    static constexpr float kLightKnee = 1.1f;       // GDL_SCENE_LIGHT_KNEE: soft knee of the emitted light in the composite
    static constexpr float kPtKnee = 1.6f;         // GDL_SCENE_PT_KNEE: knee of path tracing
    static constexpr float kLightCrowd = 0.12f;     // GDL_SCENE_PT_CROWD: easing of the sum of overlapping effect lights (0 = plain sum)
    static constexpr float kPtLightGain = 1.0f;     // GDL_SCENE_PT_GAIN: extra gain of path tracing (1: none, the estimator needs no compensation)
    static float pt_env(const char* name, float fallback) {      // tuning overrides (documented in docs/raytracing.md section 12)
        const char* v = std::getenv(name);
        return v && *v ? static_cast<float>(std::atof(v)) : fallback;
    }
    // ReSTIR of the path-tracing mode (rt_restir.h, docs/NEXTGEN_OPTIONS_restir.md). GDL_SCENE_PT_RESTIR: unset / auto = ReSTIR DI on
    // the High tier only (default: the measured trade-off, see the doc), di = DI on every tier, gi = GI only, 1 / on / all = DI + GI,
    // 0 / off = the per-pixel estimators of section 12 everywhere. Expert tuning: GDL_SCENE_RESTIR_<DI_INIT|DI_SPATIAL|DI_MCAP|DISCARD|
    // DI_TEMPORAL|DI_GLOBAL|DI_VIS|DI_SPLIT|GI_RAYS|GI_SPATIAL|GI_MCAP|GI_TEMPORAL|RADIUS>.
    enum { kRestirOff = 0, kRestirDi = 1, kRestirGi = 2, kRestirAll = 3, kRestirAuto = 4 };
    static int restir_env_mode() {
        static const int m = [] {
            const char* v = std::getenv("GDL_SCENE_PT_RESTIR");
            if (!v || !*v) return static_cast<int>(kRestirAuto);
            const std::string s(v);
            if (s == "0" || s == "off") return static_cast<int>(kRestirOff);
            if (s == "di") return static_cast<int>(kRestirDi);
            if (s == "gi") return static_cast<int>(kRestirGi);
            if (s == "auto") return static_cast<int>(kRestirAuto);
            return static_cast<int>(kRestirAll);
        }();
        return m;
    }
    static int restir_env_int(const char* name) {
        const char* v = std::getenv(name);
        return v && *v ? std::atoi(v) : -1;
    }
    RestirConfig restir_config(int tier, float budget) const {
        RestirConfig c;
        const int t = std::clamp(tier, 1, 3);
        const int mode = restir_env_mode();
        c.di = mode == kRestirAuto ? t >= 3 : (mode & kRestirDi) != 0;
        c.gi = mode != kRestirAuto && (mode & kRestirGi) != 0;
        // DI: every candidate of the cell (exact RIS over it) plus uniform picks among all lights, visibility-aware temporal reuse (the
        // spatial counts below apply only to the unshadowed mode, GDL_SCENE_RESTIR_DI_VIS=0); High also shades its brightest light exactly.
        // GI: 1 / 2 / 3 initial bounce rays per traced pixel (the per-pixel bounce used 2 / 5 / 8), 0 / 2 / 3 neighbours.
        static const uint32_t di_init[4] = {0, 0, 0, 0}, di_sp[4] = {0, 0, 2, 4}, di_m[4] = {0, 12, 16, 20};
        static const uint32_t gi_rays[4] = {0, 1, 2, 3}, gi_sp[4] = {0, 0, 2, 3}, gi_m[4] = {0, 8, 12, 16};
        c.di_initial = di_init[t]; c.di_spatial = di_sp[t]; c.di_mcap = di_m[t];
        c.gi_rays = gi_rays[t]; c.gi_spatial = gi_sp[t]; c.gi_mcap = gi_m[t];
        if (budget < 0.6f) { c.di_spatial = std::min(c.di_spatial, 2u); c.gi_rays = std::max(1u, c.gi_rays - 1u); }
        if (budget < 0.45f) c.gi_spatial = std::min(c.gi_spatial, 1u);
        c.radius = std::max(8.0f, 16.0f * static_cast<float>(h_) / 1080.0f);
        static const int e_init = restir_env_int("GDL_SCENE_RESTIR_DI_INIT"), e_sp = restir_env_int("GDL_SCENE_RESTIR_DI_SPATIAL"),
                         e_m = restir_env_int("GDL_SCENE_RESTIR_DI_MCAP"), e_disc = restir_env_int("GDL_SCENE_RESTIR_DISCARD"),
                         e_gr = restir_env_int("GDL_SCENE_RESTIR_GI_RAYS"), e_gs = restir_env_int("GDL_SCENE_RESTIR_GI_SPATIAL"),
                         e_gm = restir_env_int("GDL_SCENE_RESTIR_GI_MCAP"), e_rad = restir_env_int("GDL_SCENE_RESTIR_RADIUS"),
                         e_dt = restir_env_int("GDL_SCENE_RESTIR_DI_TEMPORAL"), e_gt = restir_env_int("GDL_SCENE_RESTIR_GI_TEMPORAL");
        if (e_init >= 0) c.di_initial = static_cast<uint32_t>(e_init);
        static const int e_glob = restir_env_int("GDL_SCENE_RESTIR_DI_GLOBAL");
        if (e_glob >= 0) c.di_global = static_cast<uint32_t>(e_glob);
        static const int e_vis = restir_env_int("GDL_SCENE_RESTIR_DI_VIS");
        if (e_vis >= 0) c.di_visibility = e_vis != 0;
        c.di_split = shadow_lights_ > 0;           // the shadowed lights are shaded exactly, the reservoir covers the rest
        static const int e_split = restir_env_int("GDL_SCENE_RESTIR_DI_SPLIT");
        if (e_split >= 0) c.di_split = e_split != 0;
        if (e_sp >= 0) c.di_spatial = static_cast<uint32_t>(e_sp);
        if (e_m > 0) c.di_mcap = static_cast<uint32_t>(e_m);
        if (e_disc >= 0) c.di_discard = e_disc != 0;
        if (e_gr > 0) c.gi_rays = static_cast<uint32_t>(e_gr);
        if (e_gs >= 0) c.gi_spatial = static_cast<uint32_t>(e_gs);
        if (e_gm > 0) c.gi_mcap = static_cast<uint32_t>(e_gm);
        if (e_rad > 0) c.radius = static_cast<float>(e_rad);
        if (e_dt >= 0) c.di_temporal = e_dt != 0;
        if (e_gt >= 0) c.gi_temporal = e_gt != 0;
        // Checkerboard DI above 1.1 x 1440p (2026-12-17): one pixel of each horizontal pair traces its lights per frame, the other
        // is reconstructed from its 4 traced neighbours (rt_restir.hlsl CSRestirDiFill). Keeps the 1440p ray density per screen area
        // (4K: 1.125 x), like the occlusion / bounce density rule of fill_constants. GDL_SCENE_RESTIR_DI_CHECKER=0/1 forces it.
        static const int e_chk = restir_env_int("GDL_SCENE_RESTIR_DI_CHECKER");
        c.di_checker = e_chk >= 0 ? e_chk != 0 : pt_pixels_ > 2560.0f * 1440.0f * 1.1f;
        return c;
    }
    static float pt_gain() {          // GDL_SCENE_PT_GAIN overrides the art gain of the path-traced light (tuning)
        static const float g = [] { const char* v = std::getenv("GDL_SCENE_PT_GAIN"); const float x = v ? static_cast<float>(std::atof(v)) : 0.0f; return x > 0.0f ? x : kPtLightGain; }();
        return g;
    }
    // Shadow rays of the brightest (exact) lights, direct tiers: Ultra (the top direct tier, the settings' Maximum column)
    // traces one deterministic ray per light, as before 8027baa21; Low to High let lights closer than 0.35 of their range
    // share one stochastic ray and skip dim ones (the ReSTIR fast-DI estimator, rt_shaders.hlsl trace_dynamic_lighting).
    // High stays clustered for its cost: exact rays at High took the trace pass of hell-f1 from 2.30 to 3.43 ms (player
    // settings, 2227x1253, RTX 4090 shared, 2026-12-17). Path tracing keeps the clustered estimator measured on 2026-12-08.
    // GDL_SCENE_RT_EXACT_LIGHTS=1 / 0 forces it on / off on every tier (A/B hook).
    // A-trous passes of the shadow / AO (and, unless conservative, the bounce) channels: two (steps 1, 2) up to Medium,
    // three (1, 2, 4) on High / Ultra. GDL_SCENE_RT_ATROUS_TWO=0 / 1 forces three / two passes (A/B hook).
    static bool atrous_two(const Params& p) {
        static const int forced = [] { const char* e = std::getenv("GDL_SCENE_RT_ATROUS_TWO"); return e && *e ? (*e == '0' ? 0 : 1) : -1; }();
        return forced >= 0 ? forced == 1 : p.level <= kMedium;
    }
    static bool exact_lights(int lvl, int pt) {
        static const int forced = [] { const char* e = std::getenv("GDL_SCENE_RT_EXACT_LIGHTS"); return e && *e ? (*e == '0' ? 0 : 1) : -1; }();
        return forced >= 0 ? forced == 1 : (pt == 0 && lvl >= kUltra);
    }
    static void norm3(float v[3]) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-9f) { v[0] /= l; v[1] /= l; v[2] /= l; } }
    void fill_constants(Cb& cb, const Params& p, int cur, int prv) {
        std::memcpy(cb.viewp, p.viewp, 16);
        std::memcpy(cb.screen, p.screen, 16);
        cb.screen[3] = static_cast<float>(frame_ & 0xFFFF);
        cb.rtsize[0] = static_cast<float>(w_); cb.rtsize[1] = static_cast<float>(h_); cb.rtsize[2] = 1.0f / w_; cb.rtsize[3] = 1.0f / h_;
        // world up in view space: the world axis closest to the camera's up vector, rotated into the view
        int ax = 0;
        for (int k = 1; k < 3; ++k) if (std::fabs(p.cam_y_world[k]) > std::fabs(p.cam_y_world[ax])) ax = k;
        const float sgn = p.cam_y_world[ax] >= 0 ? 1.0f : -1.0f;
        float up[3] = {p.view_rot[0 * 3 + ax] * sgn, p.view_rot[1 * 3 + ax] * sgn, p.view_rot[2 * 3 + ax] * sgn};
        norm3(up);
        // direction towards the light: the game light (a world direction, see below), turned to come from above,
        // and kept at least 35 degrees above the horizon so that shadows fall on the ground near their casters
        // the game's directional light is never taken through the view (MBLightsToView skips directional lights), so its
        // vector is a world direction: rotate it into the view so that shadows stay fixed in the world as the camera moves
        float ld[3];
        for (int r = 0; r < 3; ++r) ld[r] = p.view_rot[r * 3 + 0] * p.light_vec[0] + p.view_rot[r * 3 + 1] * p.light_vec[1] + p.view_rot[r * 3 + 2] * p.light_vec[2];
        norm3(ld);
        if (!(std::fabs(ld[0]) + std::fabs(ld[1]) + std::fabs(ld[2]) > 0.5f)) { ld[0] = up[0]; ld[1] = up[1]; ld[2] = up[2]; }
        float e = ld[0] * up[0] + ld[1] * up[1] + ld[2] * up[2];
        if (e < 0) { for (float& x : ld) x = -x; e = -e; }
        const float min_e = 0.574f;   // sin 35 degrees
        if (e < min_e) {
            float hz[3] = {ld[0] - up[0] * e, ld[1] - up[1] * e, ld[2] - up[2] * e};
            norm3(hz);
            const float ce = std::sqrt(1.0f - min_e * min_e);
            for (int k = 0; k < 3; ++k) ld[k] = hz[k] * ce + up[k] * min_e;
        }
        const float s = std::max(p.scene_scale, 0.5f);
        cb.light_dir[0] = ld[0]; cb.light_dir[1] = ld[1]; cb.light_dir[2] = ld[2]; cb.light_dir[3] = 0.035f;   // ~2 degrees: soft edges
        cb.up_dir[0] = up[0]; cb.up_dir[1] = up[1]; cb.up_dir[2] = up[2]; cb.up_dir[3] = s;
        const int lvl = std::clamp(p.level, 0, static_cast<int>(kUltra));
        const int pt_raw = pt_enabled_ ? std::clamp(p.pt_level, 0, static_cast<int>(kPtUltra)) : 0;
        const int pt = std::min(pt_raw, static_cast<int>(kPtHigh));
        const bool unleashed = pt_raw >= kPtUltra;
        // path tracing supersedes the RTGI tier: its bounce rays use the same interleaved trace, ending in the cache
        const int gi_level = pt > 0 ? pt : std::clamp(p.gi_level, 0, static_cast<int>(kHigh));
        // ao radius, gi radius, shadow distance, normal offset (share of depth)
        // shadow rays of the key light reach 14 object radii: casters near the receiver (characters, props, walls) shadow it,
        // a distant ceiling or overhang of an indoor level does not switch the game's key light off
        cb.radii[0] = s * 1.2f; cb.radii[1] = s * 8.0f; cb.radii[2] = s * 14.0f; cb.radii[3] = 0.004f;
        // RTGI: with the own denoiser the bounce is traced on one pixel of each 2x2 block per frame (rotating) with
        // 2 / 3 / 4 rays there, i.e. 0.5 / 0.75 / 1 ray per pixel and frame; an external denoiser (DLSS-RR) needs every
        // pixel every frame: 1 / 2 / 2 rays
        const bool interleave = !p.external_denoiser && gi_level > 0;
        static const float ao_rays[5] = {0, 1, 2, 4, 4}, gi_rays[4] = {0, 1, 2, 2}, gi_rays_interleaved[4] = {0, 2, 3, 4};
        cb.counts[0] = ao_rays[lvl];
        cb.counts[1] = interleave ? gi_rays_interleaved[gi_level] : gi_rays[gi_level];
        // The ray counts were tuned at 2560x1440. Above that the same count per pixel multiplies the rays per screen area
        // (x2.25 at 4K) for signals the temporal + a-trous denoiser blurs over the same screen area: keep the 1440p ray
        // density per screen area instead (bounce: at most halved, 4K High: 4 rays/traced px).
        // Occlusion (2026-12-08): 0.6 of that density, 4K Ultra 1 ray/px (was 2), 3440x1440 Ultra 2. Measured on the MAX
        // benchmark scene and two other realms at 4K: trace pass -0.7..-0.85 ms, picture 53..65 dB against the 2-ray one
        // (two runs of the same build differ by 58..70 dB). GDL_SCENE_PT_GI_DENSITY=0 keeps the full counts.
        // Below 4K the rule used to stop at 1.1 x 1440p: a 4K frame upscaled from 2227x1253 (DLSS balanced) traced 4 rays/px,
        // more occlusion rays per frame than native 4K (1). Below 1440p, Low..High now take the same density rule, by at most
        // one ray (no step down to 2 just under 1440p): High traces 3 rays at 2227x1253 (from 2.53 MP), 4 at 1080p; 1440p and
        // the sizes up to 1.1 x 1440p keep their count. Ultra keeps the full count up to 1.1 x 1440p (the denser occlusion is
        // what sets it apart from High there). Player settings, 2227x1253, 2026-12-17: picture 57.8..69 dB against 4 rays.
        static const bool density = [] { const char* e = std::getenv("GDL_SCENE_PT_GI_DENSITY"); return !(e && *e == '0'); }();
        const float ao_density = std::floor(cb.counts[0] * 0.6f * 2560.0f * 1440.0f / pt_pixels_ + 0.5f);
        if (density && cb.counts[0] > 1.0f && pt_pixels_ > 2560.0f * 1440.0f * 1.1f)
            cb.counts[0] = std::clamp(ao_density, 1.0f, cb.counts[0]);
        else if (density && cb.counts[0] > 1.0f && lvl < kUltra && pt_pixels_ < 2560.0f * 1440.0f)
            cb.counts[0] = std::clamp(ao_density, cb.counts[0] - 1.0f, cb.counts[0]);
        if (pt > 0) {
            // path tracing: more bounce rays than the RTGI tiers (2 / 5 / 8 per traced pixel, interleaved; full rate for DLSS-RR 1 / 2 / 3)
            static const float pt_gi[4] = {0, 2, 5, 8}, pt_gi_full[4] = {0, 1, 2, 3};
            cb.counts[1] = interleave ? pt_gi[pt] : pt_gi_full[pt];
            if (density && interleave && pt_pixels_ > 2560.0f * 1440.0f * 1.1f)
                cb.counts[1] = std::max(2.0f, std::round(cb.counts[1] * std::max(0.5f, 2560.0f * 1440.0f / pt_pixels_)));
            if (pt_budget_ < 0.6f) cb.counts[1] = std::max(1.0f, cb.counts[1] - 1.0f);
            if (pt_budget_ < 0.45f) cb.counts[1] = std::max(1.0f, cb.counts[1] - 1.0f);
        }
        // test hooks (tools/perf/rt_ab.py): ray counts of the occlusion and of the bounce
        static const float e_ao = pt_env("GDL_SCENE_RT_AO_RAYS", -1.0f), e_gi = pt_env("GDL_SCENE_RT_GI_RAYS", -1.0f);
        if (e_ao >= 0.0f && cb.counts[0] > 0.0f) cb.counts[0] = e_ao;
        if (e_gi >= 0.0f && cb.counts[1] > 0.0f) cb.counts[1] = e_gi;
        cb.counts[2] = lvl > 0 ? 1.0f : 0.0f;
        cb.counts[3] = gi_level > 0 ? 1.0f : 0.0f;
        // ao on lit / pre-lit ambient, ao on light-mapped world, bounce strength, shadow strength on baked surfaces
        const float mood = std::clamp(p.mood, 0.0f, 2.0f) * 0.5f;
        cb.strength[0] = 0.72f + mood * 0.18f; cb.strength[1] = 0.38f + mood * 0.20f;
        static const float gi_strength[4] = {0.28f, 0.54f, 0.54f, 0.54f};
        cb.strength[2] = (gi_level > 0 ? gi_strength[gi_level] : (lvl > 0 ? 0.28f : 0.0f)) + mood * 0.18f;
        // shadow strength on world / pre-lit receivers for casters near them (0.70: they replace the blob shadows; 0.90 read too dark, 2026-11-27); distant
        // casters keep 0.48 (rt_shaders.hlsl, CSTrace). GDL_SCENE_RT_SHADOW_STRENGTH overrides (tuning).
        static const float floor_shadow = pt_env("GDL_SCENE_RT_SHADOW_STRENGTH", 0.70f);
        cb.strength[3] = std::clamp(floor_shadow + mood * 0.22f, 0.0f, 1.0f);
        if (p.relight.on) {
            // lighting mood: the caps that keep traced shadows / occlusion from darkening the arcade picture are lifted
            cb.strength[0] = p.relight.ao_actor; cb.strength[1] = p.relight.ao_world;
            cb.strength[2] = std::min(cb.strength[2] + p.relight.bounce_gain, 0.95f);
            cb.strength[3] = std::clamp(p.relight.shadow_world, 0.0f, 1.0f);
        }
        std::memcpy(cb.shadeg, p.shade, 16);
        cb.light[0] = p.light_vec[0]; cb.light[1] = p.light_vec[1]; cb.light[2] = p.light_vec[2]; cb.light[3] = p.light_intensity;
        cb.sky[0] = p.clear_rgb[0] * 0.6f; cb.sky[1] = p.clear_rgb[1] * 0.6f; cb.sky[2] = p.clear_rgb[2] * 0.6f; cb.sky[3] = 0.2f;   // bounce hue: at most 20% per channel off grey
        for (int k = 0; k < 4; ++k) cb.window[k] = static_cast<float>(p.window[k]);
        cb.jit[0] = p.jitter[0]; cb.jit[1] = p.jitter[1]; cb.jit[2] = p.prev_jitter[0]; cb.jit[3] = p.prev_jitter[1];
        cb.temporal[0] = 24.0f; cb.temporal[1] = 32.0f;   // emitted light (moving lights) has its own, shorter history
        cb.temporal[2] = 0.06f; cb.temporal[3] = (p.history_valid && history_ok_) ? 1.0f : 0.0f;
        cb.gi_ref[0] = 0.30f;
        // the bounce may lift or lower the ambient within these bounds: dark corners stay readable (Sin lesson: bounded
        // response on dark receivers); colour from emitters arrives through the emitted-light term instead
        cb.gi_ref[1] = p.relight.on ? p.relight.bounce_lo : 0.90f;
        cb.gi_ref[2] = 1.15f;   // 2026-11-26: 1.45 brightened the ambient of every object and room by up to half (washed out)
        cb.gi_ref[3] = static_cast<float>(p.debug_view);
        cb.atmosphere[0] = std::clamp(p.atmosphere * 0.5f, 0.0f, 1.0f);
        cb.atmosphere[1] = 0.018f + mood * 0.018f;
        cb.atmosphere[2] = 1.0f;
        cb.atmosphere[3] = p.atmosphere;
        const uint32_t legacy_lights = std::min<uint32_t>(p.light_count, 24);
        const uint32_t n_lights = pt > 0 ? std::min<uint32_t>(p.light_count, kMaxLights) : legacy_lights;
        cb.quality[0] = static_cast<float>(n_lights);
        cb.quality[1] = (gi_level >= kHigh && pt == 0) ? 2.0f : 1.0f;
        cb.quality[2] = static_cast<float>(pt > 0 ? std::max(lvl, static_cast<int>(kHigh)) : lvl);   // reflections of water / metal need >= 3
        cb.quality[3] = static_cast<float>(gi_level);
        std::memset(cb.light_data, 0, sizeof cb.light_data);
        for (uint32_t i = 0; i < legacy_lights; ++i) {
            std::memcpy(cb.light_data[i * 3 + 0], p.lights[i].position_range, 16);
            std::memcpy(cb.light_data[i * 3 + 1], p.lights[i].direction_kind, 16);
            std::memcpy(cb.light_data[i * 3 + 2], p.lights[i].color_intensity, 16);
            // the gathered range is the size of the effect itself; its light reaches about twice as far
            if (cb.light_data[i * 3 + 0][3] > 0.0f) cb.light_data[i * 3 + 0][3] *= kLightReach * p.relight.reach_scale;   // [lightfix] reach per mood (1 = arcade)
            // effect colours come from the average texel of the flame / spell texture (dark fringes included): keep
            // the hue, normalise the brightest channel to 1, so the intensity alone sets the light's strength
            float* rgb = cb.light_data[i * 3 + 2];
            const float peak = std::max({rgb[0], rgb[1], rgb[2]});
            if (peak > 1e-4f) for (int k = 0; k < 3; ++k) rgb[k] /= peak;
        }
        cb.srv0[0] = p.srv_depth; cb.srv0[1] = p.srv_gbuf; cb.srv0[2] = p.srv_albedo; cb.srv0[3] = p.srv_motion;
        cb.u0[0] = slot(kRawSa); cb.u0[1] = slot(kRawGi); cb.u0[2] = srv_slot(prv == 0 ? kHistSa0 : kHistSa1); cb.u0[3] = srv_slot(prv == 0 ? kHistGi0 : kHistGi1);
        cb.u1[0] = slot(cur == 0 ? kHistSa0 : kHistSa1); cb.u1[1] = slot(cur == 0 ? kHistGi0 : kHistGi1);
        cb.u1[2] = slot(cur == 0 ? kZn0 : kZn1); cb.u1[3] = srv_slot(prv == 0 ? kZn0 : kZn1);
        // shadow / AO: the filtered target exists only with a direct tier (see direct_bit in execute); GI or path tracing alone
        // reads this frame's accumulated one (vis = ao = 1). The filter's target is never written then: all zero = black shadow
        cb.u2[0] = srv_slot(p.external_denoiser ? kRawSa : p.level > 0 ? kFiltSaA : cur == 0 ? kHistSa0 : kHistSa1); cb.u2[1] = srv_slot(p.external_denoiser ? kRawGi : kFiltGiA);
        cb.u3[0] = slot(kRrNormals); cb.u3[1] = slot(kRrSpecular); cb.u3[2] = p.external_denoiser ? 1u : 0u;
        cb.u4[0] = slot(cur == 0 ? kReservoir0 : kReservoir1);
        cb.u4[1] = slot(prv == 0 ? kReservoir0 : kReservoir1);
        cb.u4[2] = p.srv_colour;
        cb.u4[3] = p.srv_material;
        // emitted light: gain on albedo x irradiance, history length (short: lights move), emissive-surface gain
        static const float emit_gain[5] = {0.0f, 1.00f, 1.10f, 1.20f, 1.20f};
        // Every tier and path tracing estimate the same plain sum of the lights (unbiased, no temporal mass), so the same exposure
        // applies; the old direct-tier reservoir carried an unbounded temporal mass (2-5x the sum on a static view) and path
        // tracing needed a 2.4 gain against it.
        static const float exposure = pt_env("GDL_SCENE_LIGHT_EXPOSURE", kLightExposure);
        cb.emit[0] = exposure * (pt > 0 ? emit_gain[std::max(pt + 1, lvl)] * pt_gain() : emit_gain[std::max(lvl, gi_level > 0 ? 1 : 0)]);
        // [lightfix] the game's fade: its shade globals (0x80244EA0, pre-lit scale 255 = full) fall to zero and below when it
        // fades the world to black or dims it; the traced light (lights, emissive surfaces, highlights) follows the same factor
        // instead of lighting a black screen. 1 (every ordinary frame) leaves the constant untouched.
        if (const float fade = std::clamp(p.shade[2] / 255.0f, 0.0f, 1.0f); fade < 1.0f) cb.emit[0] *= fade;
        if (p.relight.emit_scale != 1.0f) cb.emit[0] *= p.relight.emit_scale;
        cb.emit[1] = 12.0f;
        cb.emit[2] = 2.0f;
        cb.emit[3] = interleave ? 1.0f : 0.0f;
        cb.u5[0] = slot(kRawDl); cb.u5[1] = slot(kRawGe);
        cb.u5[2] = srv_slot(prv == 0 ? kHistDl0 : kHistDl1); cb.u5[3] = slot(cur == 0 ? kHistDl0 : kHistDl1);
        // The a-trous chain filters the emitted light in its first two passes (kEmitIn -> kFiltDlA -> kFiltDlB) on every tier.
        cb.u6[0] = srv_slot(p.external_denoiser ? kRawDl : kFiltDlB);
        cb.u6[1] = static_cast<uint32_t>(shadow_lights_);               // brightest lights shaded exactly, one shadow ray each
        cb.u6[2] = srv_slot(kRawGe); cb.u6[3] = p.external_denoiser ? 1u : 0u;
        cb.u7[0] = srv_slot(prv == 0 ? kHistGe0 : kHistGe1); cb.u7[1] = slot(cur == 0 ? kHistGe0 : kHistGe1);
        cb.u7[2] = slot(kEmitIn);
        // view -> world rotation = transpose of world -> view
        for (int r = 0; r < 3; ++r) { for (int c = 0; c < 3; ++c) cb.v2w[r][c] = p.view_rot[c * 3 + r]; cb.v2w[r][3] = 0.0f; }
        fill_path_tracing(cb, p, pt);
        cb.pt3[0] = pt > 0 ? pt_env("GDL_SCENE_PT_KNEE", kPtKnee) : pt_env("GDL_SCENE_LIGHT_KNEE", kLightKnee);   // composite knee
        // [lightfix] per mood, from the direct tiers' knee on every tier (path tracing's own 1.6 left its pools a fifth dimmer)
        if (p.relight.knee_scale != 1.0f) cb.pt3[0] = pt_env("GDL_SCENE_LIGHT_KNEE", kLightKnee) * p.relight.knee_scale;
        cb.pt3[2] = pt_env("GDL_SCENE_PT_CROWD", kLightCrowd);                                                      // all tiers
        // Bounce lighting quality: scale the bounce ray budget of RTGI and path tracing (low = 1 ray, medium = 2,
        // off = none: direct light and shadows only). Depth and translucent shadows travel in pt4.
        const int bq = std::clamp(p.bounce_quality, 0, 4);
        if (bq == 0) {
            cb.counts[1] = 0.0f;
            // no bounce term at all on the ray-traced GI tiers: a bounce channel without samples read as "no bounced light"
            // and pulled the ambient down to the lower bound (gi_ref[1]): off looked darker than RTGI off
            if (pt == 0) cb.counts[3] = 0.0f;
        }
        else if (bq == 1 || bq == 4) cb.counts[1] = std::min(cb.counts[1], 1.0f);
        else if (bq == 2) cb.counts[1] = std::min(cb.counts[1], 2.0f);
        // Conservative (4), RTGI with the own denoiser: the cheapest bounce that still looks settled. One ray like low, traced
        // on every second frame only (half the traced pixels and rays of low; the 2x2 phase advances per traced frame, so
        // every pixel still gets its own sample), one bounce deep (no second-bounce rays on GI high) and denoised by two
        // a-trous passes (execute). On rest frames CSTemporal keeps the reprojected history (a frame right after a cut always
        // traces). The composite keeps the bounce's shading and colour but darkens the ambient by 10 % at most
        // (rt_gi_soft_floor): the other tiers under the enhanced moods took whole rooms 7 to 14 levels below bounce off
        // (castle-a2, forest-d2, 2026-12-17). Path tracing keeps its cache settings (fill_path_tracing) and the same floor.
        const bool gi_half_rate = bq == 4 && pt == 0 && interleave && cb.counts[1] > 0.0f && cb.counts[3] > 0.5f;
        gi_rest_ = gi_half_rate && (frame_ & 1u) != 0u && cb.temporal[3] > 0.5f;
        gi_atrous_two_ = gi_half_rate;
        if (gi_half_rate) cb.quality[1] = 1.0f;
        cb.pt4[0] = static_cast<float>(bq);
        cb.pt4[1] = static_cast<float>(std::clamp(p.bounce_depth, 1, 4));
        cb.pt4[2] = c_->has_translucent ? static_cast<float>(std::clamp(p.translucent_shadows, 0, 2)) : 0.0f;
        // pt4[3] holds grid_zfar written by fill_path_tracing (0 when PT off)
        // lighting mood / specular of the traced lights (read by the Rl shader variants only)
        const Params::Relight& rl = p.relight;
        cb.rl0[0] = rl.curve[0]; cb.rl0[1] = rl.curve[1]; cb.rl0[2] = rl.curve[2]; cb.rl0[3] = rl.on ? rl.props ? 2.0f : 1.0f : 0.0f;
        cb.rl1[0] = rl.unshaded; cb.rl1[1] = rl.actor_ambient; cb.rl1[2] = rl.shadow_far; cb.rl1[3] = rl.self_floor;
        cb.rl3[0] = rl.pre_scale; cb.rl3[1] = rl.specular_roughness; cb.rl3[2] = rl.on ? rl.emit_toe : 0.0f; cb.rl3[3] = rl.world_floor;
        cb.rl2[0] = rl.bounce_world; cb.rl2[1] = rl.specular; cb.rl2[2] = rl.specular_bound; cb.rl2[3] = rl.specular_size;
        // Next-gen SDR RT extensions: glossy reflections, unleashed PT, floor RTAO + character self-shadowing, RGB translucent shadows
        const uint32_t rlvl = static_cast<uint32_t>(std::clamp(p.rt_reflections, 0, 2));
        const bool rgb_trans = c_->has_translucent && p.translucent_shadows > 0 && p.rgb_translucent_shadows;
        const uint32_t ext_flags = rlvl | (unleashed ? 4u : 0u) | (p.enhanced_ao_shadows ? 8u : 0u) | (rgb_trans ? 16u : 0u);
        cb.u8[0] = slot(kRawRefl);
        cb.u8[1] = srv_slot(prv == 0 ? kHistRefl0 : kHistRefl1);
        cb.u8[2] = slot(cur == 0 ? kHistRefl0 : kHistRefl1);
        cb.u8[3] = srv_slot(p.external_denoiser ? kRawRefl : kFiltReflB);
        cb.u9[0] = rgb_trans ? slot(kRawShTint) : 0u;
        cb.u9[1] = ext_flags;
        cb.u9[2] = rgb_trans ? srv_slot(kRawShTint) : 0u;
        // tier flags (rt_shaders.hlsl rt_exact_lights / phase_offset / rt_gi_rest / rt_gi_soft_floor)
        cb.u9[3] = (exact_lights(lvl, pt) ? 1u : 0u) | (gi_half_rate ? 2u : 0u) | (gi_rest_ ? 4u : 0u) | (bq == 4 ? 8u : 0u);
        std::memcpy(cb.viewp_prev, p.viewp_prev, 16);
        std::memcpy(cb.c2p, p.cur_to_prev, 48);
        if (unleashed) {
            cb.pt1[2] = pt_env("GDL_SCENE_PT_GIDAMP", 0.55f);    // richer multi-bounce radiance cache transfer on Unleashed PT
            cb.pt3[1] = 0.76f;
        }
        history_ok_ = true;
    }

    // Path tracing constants and the light buffer (t4): tier, cell size of the world cache, light grid layout, budget.
    void fill_path_tracing(Cb& cb, const Params& p, int pt) {
        std::memset(cb.pt0, 0, sizeof cb.pt0);
        if (pt <= 0) return;
        const float scale = std::max(p.scene_scale, 0.5f);
        // cache cell size: about half an object radius, held until the scene scale really changes (a new size empties the cache)
        const float want = std::clamp(scale * 0.45f * (pt == kPtLow ? 1.2f : pt == kPtMedium ? 0.9f : 0.7f), 2.0f, 24.0f);
        if (pt_cell_ <= 0.0f || want > pt_cell_ * 1.7f || want < pt_cell_ * 0.6f || pt != pt_tier_applied_) {
            pt_cell_ = std::round(want * 4.0f) * 0.25f;
            pt_tier_applied_ = pt;
            pt_clear_ = true;
        }
        static const float cand[4] = {0, 8, 12, 16}, rays[4] = {0, 2, 4, 8};
        static const uint32_t updates[4] = {0, 8192, 24576, 65536}, masks[4] = {0, (1u << 16) - 1, (1u << 17) - 1, (1u << 18) - 1};
        const float budget = pt_budget_;
        const int bq = std::clamp(p.bounce_quality, 0, 4);   // 4 = conservative
        const float bq_ray = bq == 0 ? 0.0f : bq == 1 || bq == 4 ? 0.25f : bq == 2 ? 0.5f : 1.0f;   // bounce quality: cache rays
        const float bq_upd = bq == 0 ? 0.35f : bq == 4 ? 0.4f : bq == 1 ? 0.5f : bq == 2 ? 0.75f : 1.0f;  // and cache update rate
        cb.pt0[0] = static_cast<float>(pt); cb.pt0[1] = budget; cb.pt0[2] = pt_cell_; cb.pt0[3] = static_cast<float>(frame_ & 0xFFFFFF);
        cb.pt1[0] = std::max(4.0f, std::round(cand[pt] * budget)); cb.pt1[1] = std::max(1.0f, std::round(rays[pt] * bq_ray));
        cb.pt1[2] = pt_env("GDL_SCENE_PT_GIDAMP", 0.35f);          // game-lit radiance bounce through the cache: small, the light maps already hold the baked bounce
        cb.pt3[1] = 0.62f;                                          // bounce damping of the transported light (albedo per bounce < 1)
        const uint32_t n = std::min<uint32_t>(p.light_count, kMaxLights);
        c_->n_lights = n;
        cb.pt1[3] = static_cast<float>(n);
        const float zn = std::max(scale * 0.5f, 1.0f), zf = scale * 150.0f;
        cb.pt2[0] = zn; cb.pt2[1] = static_cast<float>(kGridZ) / std::log2(zf / zn);
        cb.pt2[2] = pt >= kPtMedium ? 1.0f : 0.9f; cb.pt2[3] = 8.0f;
        cb.pt4[3] = zf;
        cb.pu0[0] = first_ + kCacheSlot; cb.pu0[1] = first_ + kGridSlot; cb.pu0[2] = masks[pt]; cb.pu0[3] = 0;
        cb.pu1[0] = kGridX; cb.pu1[1] = kGridY; cb.pu1[2] = kGridZ;
        cb.pu1[3] = std::max(1024u, static_cast<uint32_t>(updates[pt] * budget * bq_upd) & ~63u);
        for (int r = 0; r < 3; ++r) {
            cb.c2w[r][0] = p.cam_to_world[r]; cb.c2w[r][1] = p.cam_to_world[3 + r]; cb.c2w[r][2] = p.cam_to_world[6 + r]; cb.c2w[r][3] = p.cam_to_world[9 + r];
            cb.w2v[r][0] = p.world_to_view[r]; cb.w2v[r][1] = p.world_to_view[3 + r]; cb.w2v[r][2] = p.world_to_view[6 + r]; cb.w2v[r][3] = p.world_to_view[9 + r];
        }
        PtLight* out = reinterpret_cast<PtLight*>(c_->light_p);
        for (uint32_t i = 0; i < n; ++i) {
            const DynamicLight& l = p.lights[i];
            PtLight o{};
            for (int k = 0; k < 3; ++k) o.pos_range[k] = l.position_range[k];
            const float range = l.position_range[3];
            o.pos_range[3] = range > 0.0f ? range * kLightReach * p.relight.reach_scale : 0.0f;   // [lightfix] reach per mood (1 = arcade)
            const float peak = std::max({l.color_intensity[0], l.color_intensity[1], l.color_intensity[2]});
            for (int k = 0; k < 3; ++k) o.color_intensity[k] = peak > 1e-4f ? l.color_intensity[k] / peak : l.color_intensity[k];
            o.color_intensity[3] = l.color_intensity[3];
            // the emitter is the flame / rune / lava sheet itself: an area light of about a fifth of its size
            o.radius[0] = range > 0.0f ? std::min(range * 0.2f, scale * 0.8f) : 0.0f;
            out[i] = o;
        }
    }

    uint32_t w_, h_;
    Ref<ID3D12Device5> dev_;
    ID3D12DescriptorHeap* heap_;
    uint32_t first_, inc_ = 0;
    ID3D12Resource* vb_;
    ID3D12Resource* ib_;
    Ref<ID3D12RootSignature> rs_;
    Ref<ID3D12PipelineState> trace_, trace_split_, trace_refl_, trace_gi_, trace_gi_pt_, temporal_, atrous_, atrous1_, atrous2_, composite_, composite_fast_, grid_, cache_update_, cache_clear_, composite_char_, composite_char_fast_;
    bool character_composite_ = false;     // character shading is on: composite with PSCompositeChar (the plain PSComposite otherwise)
    Ref<ID3D12PipelineState> trace_rl_, trace_split_rl_, trace_refl_rl_, trace_gi_rl_, trace_gi_pt_rl_, cache_update_rl_, composite_rl_, composite_rl_fast_, composite_char_rl_, composite_char_rl_fast_;   // lighting mood / specular variants (use_relight)
    Ref<ID3D12PipelineState> trace_glossy_, trace_glossy_rl_, temporal_refl_, atrous_refl1_, atrous_refl_;     // full-scene glossy reflections (use_refl)
    bool relight_ = false;
    Ref<ID3D12Resource> cache_buf_, grid_buf_;
    std::unique_ptr<RtRestir> restir_;      // ReSTIR DI / GI (path tracing only)
    bool pt_enabled_ = false, pt_clear_ = false, adapt_ = false;
    float pt_cell_ = 0.0f, pt_budget_ = 1.0f, pt_pixels_ = 1.0f;
    int pt_tier_applied_ = 0, pt_tier_ = 0;
    int shadow_lights_ = kDefaultShadowLights;   // Params::shadow_lights of this frame (clamped)
    Ref<ID3D12Resource> tex_[kTexCount];
    D3D12_RESOURCE_STATES tex_state_[kTexCount] = {};
    bool refl_full_ = false;     // reflection filter targets in RGBA16F (target_format); set per tier by ensure_targets
    bool gi_rest_ = false;       // conservative bounce: this frame traces no diffuse bounce (fill_constants)
    bool gi_atrous_two_ = false; // conservative bounce: the bounce channel gets two a-trous passes
    Ref<ID3D12QueryHeap> qheap_;
    Ctx ctx_[kFrameContexts];
    Ctx* c_ = nullptr;
    std::unordered_map<const void*, Blas> blas_;
    std::vector<Ref<ID3D12Resource>> graveyard_;
    std::vector<PoolRange> graveyard_ranges_;
    std::vector<Ref<ID3D12Resource>> pool_chunks_;
    std::vector<std::vector<std::pair<uint64_t, uint64_t>>> pool_free_;     // per chunk: free (offset, size), sorted by offset
    uint64_t tlas_scratch_size_ = 0;
    // The top level is rebuilt every frame (a few hundred instances): PREFER_FAST_TRACE costs ~0.01 ms more to build than PREFER_FAST_BUILD
    // and makes every ray query 7-10 % faster (RTX 4090, 1440p: trace 0.57 -> 0.51 ms on RT High, ReSTIR DI 0.97 -> 0.89 ms on PT High)
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS tlas_flags_ = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    uint64_t frame_ = 0;
    uint32_t blas_built_ = 0;
    uint64_t blas_bytes_ = 0;
    bool history_ok_ = false, pic_history_ok_ = false;     // the second: at the start of the picture's first pane
    Timings timings_;
    Profile prof_ = [] { Profile p; p.on = profiling(); return p; }();
};

} // namespace gdl::rt
