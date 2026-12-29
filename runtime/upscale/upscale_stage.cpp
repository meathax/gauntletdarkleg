// gdl::upscale::PresenterStage and PresenterDeviceProvider (upscale_stage.h, docs/upscalers.md 16).
#include "upscale_stage.h"

#include "fsr_framegen.h"
#include "internal.h"
#include "sl_device.h"
#include "../gpu/rt/rt_guides.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cmath>
#include <cstring>

namespace gdl::upscale {

using gdl::gpu::FrameTime;
using gdl::gpu::GpuImage;
using gdl::gpu::RenderRequest;

namespace {

constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
// A step in source time larger than this (in scanouts) is a gap: the history is dropped.
constexpr double kMaxSourceStep = 8.0;

void barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    if (!r || from == to) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    cmd->ResourceBarrier(1, &b);
}

// 4x4 row-major (column vectors) helpers in double.
void mul4(const double* a, const double* b, double* r) {
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { double s = 0; for (int k = 0; k < 4; ++k) s += a[i * 4 + k] * b[k * 4 + j]; r[i * 4 + j] = s; }
}
bool inv4(const double* a, double* out) {
    double m[4][8];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { m[i][j] = a[i * 4 + j]; m[i][j + 4] = i == j ? 1.0 : 0.0; }
    for (int c = 0; c < 4; ++c) {
        int piv = c;
        for (int r = c + 1; r < 4; ++r) if (std::fabs(m[r][c]) > std::fabs(m[piv][c])) piv = r;
        if (std::fabs(m[piv][c]) < 1e-30) return false;
        if (piv != c) for (int j = 0; j < 8; ++j) std::swap(m[c][j], m[piv][j]);
        const double d = m[c][c];
        for (int j = 0; j < 8; ++j) m[c][j] /= d;
        for (int r = 0; r < 4; ++r) if (r != c && m[r][c] != 0.0) { const double f = m[r][c]; for (int j = 0; j < 8; ++j) m[r][j] -= f * m[c][j]; }
    }
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) out[i * 4 + j] = m[i][j + 4];
    return true;
}

// FrameData from the scene renderer's camera, exactly as the harness builds it from an exported set
// (runtime/upscale/main.cpp, renderFrame: view rows are right / up / forward; P * V, previous P * V).
void cameraToFrame(const gdl::gpu::TemporalCamera& c, float aspectFallback, FrameData& f) {
    if (!c.valid) {
        const float sy = 1.0f / std::tan(0.5f), sx = sy / std::max(aspectFallback, 1e-3f);
        float p[16] = {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0};
        std::memcpy(f.viewToClip, p, sizeof p);
        float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        std::memcpy(f.clipToPrevClip, id, sizeof id);
        f.fovY = 1.0f; f.aspect = aspectFallback; f.nearPlane = c.near_plane;
        return;
    }
    double v[16] = {}, pv[16] = {}, p[16], pp[16];
    for (int i = 0; i < 12; ++i) { v[i] = c.view[i]; pv[i] = c.prev_view[i]; }
    v[15] = pv[15] = 1.0;
    for (int i = 0; i < 16; ++i) { p[i] = c.projection[i]; pp[i] = c.prev_projection[i]; }
    // The harness rounds every product to float (Mat4 mul); do the same so the matrices are bit-identical.
    auto roundf16 = [](double* m) { for (int i = 0; i < 16; ++i) m[i] = (float)m[i]; };
    double pvCur[16], pvPrev[16], inv[16], ctp[16];
    mul4(p, v, pvCur); roundf16(pvCur);
    mul4(pp, pv, pvPrev); roundf16(pvPrev);
    if (!inv4(pvCur, inv)) for (int i = 0; i < 16; ++i) inv[i] = i % 5 == 0 ? 1.0 : 0.0;
    roundf16(inv);
    mul4(pvPrev, inv, ctp);
    for (int i = 0; i < 16; ++i) { f.viewToClip[i] = c.projection[i]; f.clipToPrevClip[i] = (float)ctp[i]; }
    for (int k = 0; k < 3; ++k) {
        f.cameraPos[k] = c.camera_position[k];
        f.cameraRight[k] = c.view[k];
        f.cameraUp[k] = c.view[4 + k];
        f.cameraForward[k] = c.view[8 + k];
    }
    f.nearPlane = c.near_plane;
    const bool validProj = std::fabs(c.projection[5]) > 1e-6f && std::fabs(c.projection[0]) > 1e-6f;
    f.fovY = validProj ? 2.0f * std::atan(1.0f / c.projection[5]) : 1.0f;
    f.aspect = validProj ? (c.projection[5] / c.projection[0]) : aspectFallback;
}

// Debug (headless): GDL_MOTION_BLUR_DUMP=DIR@first:step:count writes, for count blurred frames starting at the
// first-th (every step-th), or with DIR@t:first:step:count for the frames at source time first, first + step, ...
// (emulated scanouts of the game clock: the same game moments in every run), DIR/mb_NNNN.txt (source time) and
// DIR/mb_NNNN_sharp.ppm (the upscaled picture before the blur), _blur.ppm (after it) and
// _mv.ppm (the vectors: hue = direction, brightness = length), so a before / after pair is the same frame of the same run.
float halfToFloat(uint16_t h) {
    const uint32_t sign = (h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 1023u;
    uint32_t x;
    if (e == 0) {
        if (!m) x = sign;
        else { int ee = -1; uint32_t mm = m; do { ++ee; mm <<= 1; } while (!(mm & 1024u)); mm &= 1023u; x = sign | (uint32_t(127 - 15 - ee) << 23) | (mm << 13); }
    } else if (e == 31) x = sign | 0x7f800000u | (m << 13);
    else x = sign | ((e - 15 + 127) << 23) | (m << 13);
    float f; std::memcpy(&f, &x, 4); return f;
}
struct BlurDump {
    bool enabled = false, pending = false, byTime = false;
    std::string dir;
    uint64_t first = 0, step = 1, count = 0, done = 0;
    double nextTime = 0, stepTime = 1, lastSourceTime = 0;
    ID3D12Resource *rb[6] = {};                      // sharp, blur, mv, hudless, ui, reactive mask
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[6] = {};
    uint32_t w[6] = {}, h[6] = {};
    bool have[6] = {};
    uint64_t index = 0, evalFrame = ~0ull;
    BlurDump() {
        const char* e = std::getenv("GDL_MOTION_BLUR_DUMP");
        if (!e || !*e) return;
        const std::string v(e);
        const size_t at = v.rfind('@');
        if (at == std::string::npos) return;
        dir = v.substr(0, at);
        unsigned long long a = 0, b = 1, c = 1;
        if (v.compare(at + 1, 2, "t:") == 0) {
            double ta = 0, tb = 1;
            std::sscanf(v.c_str() + at + 3, "%lf:%lf:%llu", &ta, &tb, &c);
            byTime = true; nextTime = ta; stepTime = tb > 0 ? tb : 1;
        } else {
            std::sscanf(v.c_str() + at + 1, "%llu:%llu:%llu", &a, &b, &c);
            first = a; step = b ? b : 1;
        }
        count = c;
        enabled = true;
    }
    ~BlurDump() { for (auto*& r : rb) if (r) { r->Release(); r = nullptr; } }
    bool wanted(uint64_t blurredIndex, double sourceTime) const {
        if (!enabled || pending || done >= count) return false;
        if (byTime) return sourceTime >= nextTime;
        return blurredIndex >= first && (blurredIndex - first) % step == 0;
    }
    ID3D12Resource* readback(ID3D12Device* d, int k, ID3D12Resource* src) {
        const D3D12_RESOURCE_DESC rd = src->GetDesc();
        UINT64 total = 0;
        d->GetCopyableFootprints(&rd, 0, 1, 0, &fp[k], nullptr, nullptr, &total);
        w[k] = static_cast<uint32_t>(rd.Width); h[k] = rd.Height;
        if (rb[k]) { rb[k]->Release(); rb[k] = nullptr; }
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
        bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&rb[k])))) rb[k] = nullptr;
        return rb[k];
    }
    // The three resources are in `states`; copies are recorded, the files are written by write() once the GPU is idle.
    void copy(ID3D12Device* d, ID3D12GraphicsCommandList* cmd, int k, ID3D12Resource* src, D3D12_RESOURCE_STATES st) {
        have[k] = false;
        if (!src || !readback(d, k, src)) return;
        barrier(cmd, src, st, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dl{}, sl{};
        dl.pResource = rb[k]; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dl.PlacedFootprint = fp[k];
        sl.pResource = src; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        barrier(cmd, src, D3D12_RESOURCE_STATE_COPY_SOURCE, st);
        have[k] = true;
    }
    void record(ID3D12Device* d, ID3D12GraphicsCommandList* cmd, ID3D12Resource* const src[3], const D3D12_RESOURCE_STATES st[3], uint64_t frame, uint64_t frameIndex) {
        have[3] = have[4] = have[5] = false;
        for (int k = 0; k < 3; ++k) copy(d, cmd, k, src[k], st[k]);
        index = byTime ? done : frame; evalFrame = frameIndex; pending = true;
        if (byTime) nextTime = std::max(nextTime, lastSourceTime) + stepTime;
    }
    void write() {
        pending = false;
        char name[512];
        std::snprintf(name, sizeof name, "%s/mb_%04llu.txt", dir.c_str(), static_cast<unsigned long long>(index));
        if (std::FILE* f = std::fopen(name, "w")) { std::fprintf(f, "source_time=%.4f\n", lastSourceTime); std::fclose(f); }
        for (int k = 0; k < 6; ++k) {
            uint8_t* map = nullptr;
            if (!have[k] || !rb[k] || FAILED(rb[k]->Map(0, nullptr, reinterpret_cast<void**>(&map)))) continue;
            static const char* suffix[6] = {"sharp", "blur", "mv", "hudless", "ui", "mask"};
            std::snprintf(name, sizeof name, "%s/mb_%04llu_%s.ppm", dir.c_str(), static_cast<unsigned long long>(index), suffix[k]);
            if (std::FILE* f = std::fopen(name, "wb")) {
                std::fprintf(f, "P6\n%u %u\n255\n", w[k], h[k]);
                std::vector<uint8_t> row(size_t(w[k]) * 3);
                for (uint32_t y = 0; y < h[k]; ++y) {
                    const uint16_t* p = reinterpret_cast<const uint16_t*>(map + fp[k].Offset + size_t(y) * fp[k].Footprint.RowPitch);
                    for (uint32_t x = 0; x < w[k]; ++x) {
                        if (k == 5) {
                            const uint8_t v = *(map + fp[k].Offset + size_t(y) * fp[k].Footprint.RowPitch + x);
                            row[x * 3] = row[x * 3 + 1] = row[x * 3 + 2] = v;
                        } else if (k >= 3) {
                            // RGBA8: the hud-free picture, and the UI layer (premultiplied colour; alpha written to its own file below)
                            const uint8_t* q = reinterpret_cast<const uint8_t*>(p) + x * 4;
                            row[x * 3] = q[0]; row[x * 3 + 1] = q[1]; row[x * 3 + 2] = q[2];
                        } else if (k < 2) {
                            for (int c = 0; c < 3; ++c) { const float v = std::min(std::max(halfToFloat(p[x * 4 + c]), 0.0f), 1.0f); row[x * 3 + c] = static_cast<uint8_t>(std::lround(v * 255.0f)); }
                        } else {
                            const float mx = halfToFloat(p[x * 2]), my = halfToFloat(p[x * 2 + 1]);
                            const float len = std::sqrt(mx * mx + my * my), b = std::min(len / 24.0f, 1.0f);
                            const float ang = std::atan2(my, mx) * 0.15915494f + 0.5f;   // 0..1
                            const float hh = ang * 6.0f; const int i = int(hh) % 6; const float fr = hh - std::floor(hh);
                            const float rgb[6][3] = {{1, fr, 0}, {1 - fr, 1, 0}, {0, 1, fr}, {0, 1 - fr, 1}, {fr, 0, 1}, {1, 0, 1 - fr}};
                            for (int c = 0; c < 3; ++c) row[x * 3 + c] = len < 1e-4f ? uint8_t(16) : static_cast<uint8_t>(std::lround(rgb[i][c] * b * 255.0f));
                        }
                    }
                    std::fwrite(row.data(), 1, row.size(), f);
                }
                std::fclose(f);
            }
            if (k == 4) {
                // the coverage of the UI layer, as a grey picture
                std::snprintf(name, sizeof name, "%s/mb_%04llu_ui_a.ppm", dir.c_str(), static_cast<unsigned long long>(index));
                if (std::FILE* f = std::fopen(name, "wb")) {
                    std::fprintf(f, "P6\n%u %u\n255\n", w[k], h[k]);
                    std::vector<uint8_t> row(size_t(w[k]) * 3);
                    for (uint32_t y = 0; y < h[k]; ++y) {
                        const uint8_t* q = map + fp[k].Offset + size_t(y) * fp[k].Footprint.RowPitch;
                        for (uint32_t x = 0; x < w[k]; ++x) row[x * 3] = row[x * 3 + 1] = row[x * 3 + 2] = q[x * 4 + 3];
                        std::fwrite(row.data(), 1, row.size(), f);
                    }
                    std::fclose(f);
                }
            }
            rb[k]->Unmap(0, nullptr);
        }
        ++done;
    }
};

bool sameConfig(const StageConfig& a, const StageConfig& b) {
    return a.technique == b.technique && a.quality == b.quality && a.dlssPreset == b.dlssPreset && a.hdrColour == b.hdrColour;
}

} // namespace

// ------------------------------------------------------------------ PresenterStage

struct PresenterStage::Impl {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    LUID luid{};
    uint32_t vendorId = 0;

    mutable std::mutex mutex;           // config, status, last frame
    StageConfig pending, current;
    bool configDirty = true;
    StageStatus st;

    std::unique_ptr<Upscaler> up;       // the configured technique, or the copy when it could not be created
    std::unique_ptr<Upscaler> copy;     // for frames whose temporal inputs are not valid
    bool upIsCopy = false;
    uint32_t slGenerationSeen = 0;     // streamline::generation() when the upscaler was last (re)made
    ID3D12Fence* fence = nullptr;       // to wait for frames in flight before an SDK context or the output is replaced
    HANDLE fenceEvent = nullptr;
    uint64_t fenceValue = 0;
    ID3D12Resource* output = nullptr;
    uint32_t outputW = 0, outputH = 0;
    DXGI_FORMAT outputFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    uint32_t targetW = 0, targetH = 0;  // back buffer
    bool needReset = true;
    bool history = false;
    // DLSS Ray Reconstruction (docs/raytracing.md): availability (queried once), serial of the last guides taken
    int rrAvailable = -1;
    uint64_t rrSerial = 0;
    uint64_t lastFrameIndex = 0;
    double lastSourceTime = 0, lastDisplayTime = 0;

    bool haveLast = false;
    FrameData lastFrame;
    GpuImage lastInputs;
    uint64_t lastIndex = 0;
    // Motion blur (motion_blur.h). blurSourceTime / blurChangeDisplay: the source clock position last seen and the
    // display time it last changed, to leave a held picture (pause) sharp.
    std::unique_ptr<MotionBlur> blur;
    // Built by set_config (the settings thread) when a configuration asks for motion blur, handed to the presenter thread
    // under the mutex at its next evaluate: blurBuilt keeps set_config from building it twice.
    std::unique_ptr<MotionBlur> blurPending;
    std::atomic<bool> blurBuilt{false};
    BlurDump dump;
    double blurSourceTime = -1.0, blurChangeDisplay = 0.0;
    MotionBlurLevel blurLastLevel = MotionBlurLevel::Off;
    uint32_t blurLastRenderW = 0, blurLastRenderH = 0, blurLastOutW = 0, blurLastOutH = 0;
    // HUD-free picture and UI layer of the frame being recorded (set_frame_ui), for the device provider
    gdl::gpu::FrameUiInputs lastUi;
    bool haveUi = false;

    ~Impl() {
        waitIdle();
        up.reset(); copy.reset(); blur.reset(); blurPending.reset();
        if (output) output->Release();
        if (fence) fence->Release();
        if (fenceEvent) CloseHandle(fenceEvent);
    }

    // Everything submitted to the queue so far has executed. Used only when a context or the output
    // texture is about to be destroyed (technique / quality / size change), never per frame.
    void waitIdle() {
        if (!queue || !device) return;
        if (!fence) {
            if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence)))) { fence = nullptr; return; }
            fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!fenceEvent) return;
        }
        if (!fenceEvent) return;
        if (FAILED(queue->Signal(fence, ++fenceValue))) return;
        if (fence->GetCompletedValue() >= fenceValue || FAILED(fence->SetEventOnCompletion(fenceValue, fenceEvent))) return;
        // A timed-out wait must not fall through to releasing resources the GPU still reads (as presenter wait_for):
        // stop on device removal (nothing executes any more), otherwise keep waiting up to a minute.
        for (int tries = 0; WaitForSingleObject(fenceEvent, 10000) != WAIT_OBJECT_0; ++tries) {
            if (FAILED(device->GetDeviceRemovedReason()) || fence->GetCompletedValue() >= fenceValue || tries >= 5) return;
        }
    }

    void applyConfig() {
        std::lock_guard lock(mutex);
        if (!configDirty) return;
        configDirty = false;
        if (up && !sameConfig(pending, current)) { waitIdle(); up.reset(); }
        current = pending;
        if (current.technique != Technique::Dlss) gdl::rt::request_ray_reconstruction(false);
    }

    CreateParams params(uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH, Technique t) const {
        CreateParams p;
        p.device = device; p.queue = queue; p.adapterLuid = &luid; p.vendorId = vendorId;
        p.technique = t; p.quality = current.quality;
        p.renderW = renderW; p.renderH = renderH; p.outW = outW; p.outH = outH;
        p.flags = current.hdrColour ? kFlagHdrColour : kFlagNone;
        if (t == Technique::Dlss) p.flags |= kFlagRayReconstruction;     // used on frames that bring ray-tracing guides
        p.dlssPreset = current.dlssPreset;
        return p;
    }

    // Upscaler for this output size; renderW / renderH 0 = the SDK's size for the configured quality.
    void ensure(uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH) {
        applyConfig();
        // DLSS asked for while Streamline was still starting (deferred start): the copy stood in; try again now.
        const uint32_t slGeneration = streamline::generation();
        if (slGeneration != slGenerationSeen) {
            slGenerationSeen = slGeneration;
            if (up && upIsCopy && current.technique == Technique::Dlss) { waitIdle(); up.reset(); }
        }
        if (up && (up->outputWidth() != outW || up->outputHeight() != outH)) {
            waitIdle();
            if (up->resize(upIsCopy ? renderW : 0, upIsCopy ? renderH : 0, outW, outH)) { needReset = true; std::lock_guard lock(mutex); ++st.recreations; }
            else up.reset();
        }
        if (up && renderW && renderH && (up->renderWidth() != renderW || up->renderHeight() != renderH)) {
            waitIdle();
            if (up->resize(renderW, renderH, outW, outH)) { needReset = true; std::lock_guard lock(mutex); ++st.recreations; }
            else up.reset();
        }
        if (up) return;
        std::string error;
        upIsCopy = false;
        if (current.technique != Technique::None) up = Upscaler::create(params(outW, outH, renderW, renderH, current.technique), &error);
        std::lock_guard lock(mutex);
        if (!up) {
            if (current.technique != Technique::None) {
                st.fallbackReason = std::string(techniqueName(current.technique)) + ": " + error;
                detail::logMsg(1, "upscale stage: %s; using the copy", st.fallbackReason.c_str());
            } else {
                st.fallbackReason.clear();
            }
            up = Upscaler::create(params(outW, outH, renderW, renderH, Technique::None), &error);
            upIsCopy = true;
        } else {
            st.fallbackReason.clear();
        }
        needReset = true;
        ++st.recreations;
    }

    void ensureOutput(uint32_t w, uint32_t h) {
        if (output && w == outputW && h == outputH) return;
        // The previous output may still be read by a command list in flight.
        if (output) { waitIdle(); output->Release(); output = nullptr; }
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = outputFormat; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                                   __uuidof(ID3D12Resource), reinterpret_cast<void**>(&output)))) {
            output = nullptr; outputW = outputH = 0;
            return;
        }
        output->SetName(L"upscale stage output");
        outputW = w; outputH = h;
    }

    // Output size: the aspect rectangle of the back buffer, the same rectangle source B renders
    // (scene_source.cpp): full height, width from the aspect. The back buffer size comes with the image
    // (GpuImage::target_width, set by the presenter) or from resize().
    void regionFor(const GpuImage& in, uint32_t& w, uint32_t& h) const {
        const uint32_t tw = in.target_width ? in.target_width : targetW, th = in.target_height ? in.target_height : targetH;
        const float aspect = in.aspect;
        if (!tw || !th || aspect <= 0.0f) { w = in.width; h = in.height; return; }
        h = th;
        w = static_cast<uint32_t>(std::lround(h * double(aspect)));
        if (w > tw) { w = tw; h = static_cast<uint32_t>(std::lround(w / double(aspect))); }
        if (!w) w = 1;
        if (!h) h = 1;
    }
};

PresenterStage::PresenterStage(ID3D12Device* device, ID3D12CommandQueue* queue, const LUID& luid, uint32_t vendorId) : impl_(std::make_unique<Impl>()) {
    impl_->device = device; impl_->queue = queue; impl_->luid = luid; impl_->vendorId = vendorId;
    // Motion blur's root signature and three compute pipelines are built by set_config when a configuration first asks for
    // it, not here: the stage is made on the main thread at boot whenever any upscaler or frame generation is wanted, and
    // motion blur is off by default (2026-12-17, c_shaders-5: three shader reads or compiles and PSOs at every boot).
}
PresenterStage::~PresenterStage() {
    if (impl_ && impl_->st.rayReconstruction)
        std::fprintf(stderr, "UPSCALE ray reconstruction frames=%llu\n", static_cast<unsigned long long>(impl_->st.rayReconstruction));
}

void PresenterStage::set_config(const StageConfig& config) {
    // Built on the calling (settings) thread before the presenter needs it, so that switching motion blur on does not
    // compile on the presenter thread mid-game (evaluate keeps a lazy build as the fallback).
    std::unique_ptr<MotionBlur> blur;
    if (config.motionBlur != MotionBlurLevel::Off && impl_->device && !impl_->blurBuilt.exchange(true)) {
        gdl::pso::BuildScope build_scope;
        blur = std::make_unique<MotionBlur>(impl_->device);
    }
    std::lock_guard lock(impl_->mutex);
    if (blur) impl_->blurPending = std::move(blur);
    impl_->pending = config;
    impl_->configDirty = true;
}
StageConfig PresenterStage::config() const { std::lock_guard lock(impl_->mutex); return impl_->pending; }
StageStatus PresenterStage::status() const { std::lock_guard lock(impl_->mutex); return impl_->st; }
void PresenterStage::wait_gpu_idle() { impl_->waitIdle(); }

RenderRequest PresenterStage::render_request(uint32_t regionW, uint32_t regionH) {
    Impl& m = *impl_;
    RenderRequest r;
    r.width = regionW; r.height = regionH;
    if (!regionW || !regionH) return r;
    m.ensure(regionW, regionH, 0, 0);
    if (m.upIsCopy || !m.up) {
        // DLSS asked for while Streamline is still starting (deferred start): the copy stands in for about three
        // seconds. The request is already the one DLSS will make (its render size for this region and quality, jittered):
        // a change of size or jitter makes the scene source build its renderer again, synchronously on the presenter
        // thread, 0.8 s with the picture held, when DLSS arrived (2026-12-02, DLAA). Until 2026-12-17 only DLAA was sized
        // ahead; Balanced at 3840x2160 built 683x384 (internal scale 1) and then 2227x1253 (s_boot-4).
        // recommendedRenderSize matches the SDK's answer at the common output sizes; should the SDK differ by a pixel,
        // render_request returns its size once DLSS is up and the renderer is built once more, as before.
        if (m.current.technique == Technique::Dlss && streamline::startPending()) {
            uint32_t rw = regionW, rh = regionH;
            recommendedRenderSize(Technique::Dlss, m.current.quality, regionW, regionH, rw, rh);
            r.width = rw; r.height = rh;
            r.jitter = true;
            r.jitter_phases = static_cast<uint32_t>(jitterPhaseCount(r.width, regionW));
            r.mip_bias = recommendedMipBias(r.width, regionW);
        }
        return r;              // copy: render the region itself, no jitter
    }
    r.width = m.up->renderWidth();
    r.height = m.up->renderHeight();
    r.jitter = true;
    r.jitter_phases = static_cast<uint32_t>(jitterPhaseCount(r.width, regionW));
    r.mip_bias = recommendedMipBias(r.width, regionW);
    return r;
}

void PresenterStage::resize(uint32_t w, uint32_t h) {
    Impl& m = *impl_;
    if (w == m.targetW && h == m.targetH) return;
    m.targetW = w; m.targetH = h;
    m.needReset = true;     // the upscaler itself is resized at the next evaluate, when the region is known
}

GpuImage PresenterStage::evaluate(const FrameTime& time, ID3D12GraphicsCommandList* cmd, const GpuImage& in) {
    Impl& m = *impl_;
    if (m.dump.pending) { m.waitIdle(); m.dump.write(); }
    {
        std::lock_guard lock(m.mutex);
        ++m.st.evaluations;
        m.haveLast = false;
    }
    // Source A (no depth / motion): shown as it is, and the next temporal frame starts a new history.
    if (!in.color || !in.depth || !in.motion) {
        m.history = false;
        std::lock_guard lock(m.mutex);
        ++m.st.passThrough;
        return in;
    }
    uint32_t outW = 0, outH = 0;
    m.regionFor(in, outW, outH);
    m.ensureOutput(outW, outH);
    if (!m.output) { std::lock_guard lock(m.mutex); ++m.st.failures; return in; }

    const bool temporal = in.temporal_inputs_valid;
    Upscaler* u = nullptr;
    if (temporal) {
        // Always maintain the upscaler at the SDK's optimal render resolution for (outW, outH, quality).
        // Passing in.width/in.height here would lock DLSS/FSR/XeSS to a stale input size (such as a 4K
        // frame rendered while Streamline was still starting in the background, or a held frame from
        // before a quality change), which render_request() would then hand back forever. If this frame
        // does not match the upscaler's render size yet, copy it for this transition frame so the next
        // render_request() resizes the scene renderer cleanly.
        m.ensure(outW, outH, 0, 0);
        if (m.up && !m.upIsCopy && m.up->renderWidth() == in.width && m.up->renderHeight() == in.height)
            u = m.up.get();
    }
    if (!u || m.upIsCopy) {
        if (!m.copy) {
            std::string error;
            m.copy = Upscaler::create(m.params(outW, outH, in.width, in.height, Technique::None), &error);
        } else if (m.copy->outputWidth() != outW || m.copy->outputHeight() != outH) {
            m.waitIdle();
            m.copy->resize(in.width, in.height, outW, outH);
        }
        u = m.copy.get();
    }
    if (!u) { std::lock_guard lock(m.mutex); ++m.st.failures; return in; }

    // ensure() may just have rebuilt the SDK. The copy path also supplies
    // temporal inputs to the frame generator, even at native resolution.
    bool reset = m.needReset || in.reset_history || !m.history || time.frame_index != m.lastFrameIndex + 1 ||
                 in.width != m.lastInputs.width || in.height != m.lastInputs.height ||
                 in.source_time + 1e-6 < m.lastSourceTime || in.source_time - m.lastSourceTime > kMaxSourceStep;

    FrameData f;
    f.frameIndex = static_cast<uint32_t>(time.frame_index);
    f.jitterX = in.jitter[0];
    f.jitterY = in.jitter[1];
    cameraToFrame(in.camera, in.aspect, f);
    double dt = m.history && time.display_time > m.lastDisplayTime ? time.display_time - m.lastDisplayTime : time.display_interval;
    f.frameTimeMs = dt > 0 ? static_cast<float>(dt * 1000.0) : 16.6f;
    f.preExposure = 1.0f;
    {
        std::lock_guard lock(m.mutex);
        f.sharpness = m.current.sharpness >= 0.0f ? m.current.sharpness : inputPolicy(m.current.technique, m.current.quality).suggestedSharpness;
    }
    f.reset = reset;

    // Inputs into shader-resource state, output into UAV; the module's dispatch; everything back (batched barriers).
    {
        D3D12_RESOURCE_BARRIER b[5]{};
        UINT nb = 0;
        const auto add = [&](ID3D12Resource* res, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            if (!res || from == to) return;
            b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b[nb].Transition = {res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
            ++nb;
        };
        add(in.color, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kRead);
        add(in.depth, in.depth_state, kRead);
        add(in.motion, in.motion_state, kRead);
        if (in.particle_mask) add(in.particle_mask, in.mask_state, kRead);
        add(m.output, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (nb) cmd->ResourceBarrier(nb, b);
    }
    Resources r;
    r.colour = in.color; r.depth = in.depth; r.motion = in.motion; r.reactiveMask = in.particle_mask; r.output = m.output;
    r.inputState = kRead; r.outputState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    {
        // DLSS active: ask the scene renderer for its noisy ray-traced lighting and guide buffers (rt_guides.h); with
        // fresh guides of this render size the upscaler runs Ray Reconstruction, else Super Resolution / DLAA.
        // Drive the RR request from whether DLSS is configured so a single held/copy frame does not flip-flop
        // the scene renderer back to its internal denoiser.
        const bool dlss_configured = m.up && !m.upIsCopy && m.up->technique() == Technique::Dlss;
        const bool dlss = dlss_configured && u != m.copy.get() && u == m.up.get();
        if (dlss_configured && m.rrAvailable < 0) { std::string why; m.rrAvailable = rayReconstructionAvailable(m.luid, &why) ? 1 : 0; }
        gdl::rt::request_ray_reconstruction(dlss_configured && m.rrAvailable == 1);
        gdl::rt::RrGuides g;
        if (dlss && m.rrAvailable == 1 && gdl::rt::take(g, m.rrSerial) && g.width == in.width && g.height == in.height) {
            r.normals = g.normals; r.normalsState = g.normals_state;
            r.diffuseAlbedo = g.diffuse_albedo; r.diffuseAlbedoState = g.diffuse_state;
            r.specularAlbedo = g.specular_albedo; r.specularAlbedoState = g.specular_state;
            std::memcpy(f.worldToView, g.world_to_view, sizeof f.worldToView);
        } else if (!dlss_configured || m.rrAvailable != 1) {
            gdl::rt::take(g, m.rrSerial);   // consume any stale serial so re-enabling DLSS cannot adopt an older renderer's guides
        }
    }
    bool ok = u->evaluate(cmd, r, f);
    if (ok && u->rayReconstructionLast()) {
        std::lock_guard lock(m.mutex);
        if (++m.st.rayReconstruction == 1) std::fprintf(stderr, "UPSCALE ray reconstruction active: DLSS-RR denoises the ray-traced lighting\n");
    }
    bool usedCopy = u == m.copy.get() || m.upIsCopy;
    if (!ok && u != m.copy.get()) {
        // A vendor dispatch that refuses this frame (for example a render size outside the mode's range):
        // show the copy and start a new history next time.
        if (!m.copy) { std::string e; m.copy = Upscaler::create(m.params(outW, outH, in.width, in.height, Technique::None), &e); }
        else if (m.copy->outputWidth() != outW || m.copy->outputHeight() != outH) { m.waitIdle(); m.copy->resize(in.width, in.height, outW, outH); }
        ok = m.copy && m.copy->evaluate(cmd, r, f);
        usedCopy = true;
        f.reset = reset = true;
        std::lock_guard lock(m.mutex);
        ++m.st.failures;
    }
    // Motion blur: from the scene's own motion vectors and depth, after the upscaler, on the 3D picture only (the 2D
    // layer is composited later). Left sharp on a reset (cut, gap, state restore: the vectors do not describe the
    // picture before this one) and while the source holds one picture (pause: it would stay smeared).
    ID3D12Resource* shown = m.output;
    bool blurred = false;
    const MotionBlurLevel blurLevel = m.current.motionBlur;
    bool blurWanted = ok && temporal && blurLevel != MotionBlurLevel::Off;
    bool held = false, blurReset = false;
    if (blurWanted) {
        if (in.source_time != m.blurSourceTime) { m.blurSourceTime = in.source_time; m.blurChangeDisplay = time.display_time; }
        // 120 ms: above the 50 ms period of the slowest logic rate (20.1 Hz) without interpolation, so that one capture
        // shown for several refreshes is never taken for a pause
        held = time.display_time - m.blurChangeDisplay > 0.12;
        blurReset = reset;
        if (held || blurReset) blurWanted = false;
    }
    D3D12_RESOURCE_STATES outputCurState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (blurWanted) {
        if (!m.blur) { std::lock_guard lock(m.mutex); m.blur = std::move(m.blurPending); }
        if (!m.blur) { m.blurBuilt.store(true); m.blur = std::make_unique<MotionBlur>(m.device); }
        if (m.blur->ready()) {
            // MotionBlur::ensure() releases tile/output textures and rewrites descriptors in place whenever
            // level (maxLength -> tile size), render size, or output size changes. Drain in-flight GPU work first.
            if (m.blurLastRenderW != 0 && (blurLevel != m.blurLastLevel || in.width != m.blurLastRenderW ||
                                           in.height != m.blurLastRenderH || outW != m.blurLastOutW || outH != m.blurLastOutH)) {
                m.waitIdle();
            }
            barrier(cmd, m.output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead);
            outputCurState = kRead;
            MotionBlurFrame mf;
            mf.level = blurLevel; mf.renderW = in.width; mf.renderH = in.height; mf.outW = outW; mf.outH = outH;
            mf.nearPlane = f.nearPlane; mf.frameTimeMs = f.frameTimeMs; mf.frameIndex = f.frameIndex;
            if (ID3D12Resource* blurOut = m.blur->apply(cmd, m.output, in.motion, in.depth, mf)) {
                m.blurLastLevel = blurLevel;
                m.blurLastRenderW = in.width; m.blurLastRenderH = in.height;
                m.blurLastOutW = outW; m.blurLastOutH = outH;
                shown = blurOut; blurred = true;
                if (m.dump.wanted(m.st.motionBlurFrames, in.source_time)) {
                    m.dump.lastSourceTime = in.source_time;
                    ID3D12Resource* const src[3] = {m.output, blurOut, in.motion};
                    const D3D12_RESOURCE_STATES stt[3] = {kRead, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kRead};
                    m.dump.record(m.device, cmd, src, stt, m.st.motionBlurFrames, time.frame_index);
                    if (in.particle_mask) m.dump.copy(m.device, cmd, 5, in.particle_mask, kRead);
                }
            }
        }
    }
    {
        std::lock_guard lock(m.mutex);
        m.st.motionBlur = blurLevel;
        if (blurred) ++m.st.motionBlurFrames;
        else if (ok && temporal && blurLevel != MotionBlurLevel::Off) {
            if (held) ++m.st.motionBlurHeld; else if (blurReset) ++m.st.motionBlurReset;
        }
        if (m.blur && !m.blur->error().empty()) m.st.motionBlurError = m.blur->error();
    }
    {
        D3D12_RESOURCE_BARRIER b[5]{};
        UINT nb = 0;
        const auto add = [&](ID3D12Resource* res, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            if (!res || from == to) return;
            b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b[nb].Transition = {res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
            ++nb;
        };
        add(m.output, outputCurState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (in.particle_mask) add(in.particle_mask, kRead, in.mask_state);
        add(in.motion, kRead, in.motion_state);
        add(in.depth, kRead, in.depth_state);
        add(in.color, kRead, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (nb) cmd->ResourceBarrier(nb, b);
    }

    // A permanent copy still provides depth and motion. Resetting every
    // copy frame would prevent FSR FG from interpolating any of them.
    // A one-frame substitute for a vendor dispatch must restart that SDK.
    m.history = ok && temporal;
    m.needReset = !m.history || (usedCopy && !m.upIsCopy);
    m.lastFrameIndex = time.frame_index;
    m.lastSourceTime = in.source_time;
    m.lastDisplayTime = time.display_time;
    {
        std::lock_guard lock(m.mutex);
        if (usedCopy) ++m.st.copies;
        if (reset && !usedCopy) ++m.st.resets;
        m.st.requested = m.current.technique;
        m.st.active = m.upIsCopy || !m.up ? Technique::None : m.up->technique();
        m.st.quality = m.current.quality;
        m.st.renderW = in.width; m.st.renderH = in.height; m.st.outW = outW; m.st.outH = outH;
        m.st.description = usedCopy && m.copy ? m.copy->description() : (m.up ? m.up->description() : std::string());
        if (m.history) {
            m.haveLast = true;
            m.lastFrame = f;
            m.lastInputs = in;
            m.lastIndex = time.frame_index;
        }
    }
    if (!ok) return in;
    GpuImage out = in;
    out.color = shown;
    out.width = out.texture_width = outW;
    out.height = out.texture_height = outH;
    out.format = m.outputFormat;
    // Render-size inputs do not describe the output: later stages see an ordinary picture.
    out.depth = out.motion = out.particle_mask = nullptr;
    out.jitter[0] = out.jitter[1] = 0.0f;
    out.temporal_inputs_valid = false;
    // FSR applies its RCAS sharpening in the dispatch (up_fsr.cpp); the presenter's and the post chain's own
    // sharpening is lowered by this much so that the picture is not sharpened twice.
    out.sharpened = (!usedCopy && u && u->technique() == Technique::Fsr && f.sharpness > 0.0f) ? f.sharpness : 0.0f;
    return out;
}

void PresenterStage::set_frame_ui(const gdl::gpu::FrameUiInputs& ui) {
    Impl& m = *impl_;
    // debug dump: the hud-free picture and the UI layer of the frame whose blur was just recorded
    if (m.dump.pending && ui.cmd && ui.hudless && ui.frame_index == m.dump.evalFrame && ui.hudless_format == DXGI_FORMAT_R8G8B8A8_UNORM) {
        m.dump.copy(m.device, ui.cmd, 3, ui.hudless, ui.hudless_state);
        m.dump.copy(m.device, ui.cmd, 4, ui.ui, ui.ui_state);
    }
    std::lock_guard lock(impl_->mutex);
    impl_->lastUi = ui;
    impl_->haveUi = ui.hudless != nullptr;
}
void PresenterStage::note_hud_free(bool have) {
    std::lock_guard lock(impl_->mutex);
    if (have) ++impl_->st.hudFreeFrames; else ++impl_->st.hudFreeMissing;
}
bool PresenterStage::last_ui(gdl::gpu::FrameUiInputs& ui) const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->haveUi) return false;
    ui = impl_->lastUi;
    return true;
}

bool PresenterStage::last_frame(FrameData& frame, GpuImage& inputs, uint64_t& frameIndex) const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->haveLast) return false;
    frame = impl_->lastFrame;
    inputs = impl_->lastInputs;
    frameIndex = impl_->lastIndex;
    return true;
}

// ------------------------------------------------------------------ PresenterDeviceProvider

struct PresenterDeviceProvider::Impl {
    bool useStreamline = true, loadFrameGeneration = true, deferred = false, loadReflex = false;
    std::atomic<bool> slActive{false};
    mutable std::mutex errorMutex;      // slError: written by the background start, read by the presenter / UI
    std::string slError;
    std::thread starter;                // deferred start: slInit + slSetD3DDevice
    std::atomic<bool> starterDone{false};   // the deferred start has returned (safe to join)
    std::atomic<PresenterStage*> stage{nullptr};
    std::atomic<int> mode{static_cast<int>(FrameGeneration::Off)};
    std::atomic<bool> allowed{true};
    gdl::gpu::SwapChainKind kind = gdl::gpu::SwapChainKind::plain;   // of the current swap chain
    bool dlssgWanted = false, dlssgOn = false, fsrContext = false, fsrContextAttempted = false;
    streamline::FrameGenerationParams dlssgParams;
    uint32_t frameIndex = 0;
    uint32_t width = 0, height = 0;
    ID3D12Device* device = nullptr;                    // of the current swap chain
    uint32_t fsrMaxW = 0, fsrMaxH = 0;                 // largest render size the FSR frame generation context takes
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uint32_t picX = 0, picY = 0, picW = 0, picH = 0;   // this frame's picture rectangle in the back buffer

    void renderSize(uint32_t& rw, uint32_t& rh) const {
        rw = width; rh = height;
        if (PresenterStage* s = stage.load()) {
            StageStatus st = s->status();
            if (st.renderW && st.renderH) { rw = st.renderW; rh = st.renderH; }
        }
    }
    // FSR keeps the motion and depth of a frame in textures of maxRenderSize: the part of a larger render that does not
    // fit is dropped without an error, and generated frames ghost everywhere outside that corner. So the context always
    // takes a render as large as the output (the last frame's size is not the next one's: the window grew, or a higher
    // quality mode was picked), and before_execute makes a larger one for a supersampled render.
    void makeFsrContext(uint32_t renderW, uint32_t renderH) {
        fsrMaxW = std::max(width, renderW); fsrMaxH = std::max(height, renderH);
        std::string error;
        fsrContextAttempted = true;
        fsrContext = fsrfg::createContext(device, width, height, fsrMaxW, fsrMaxH, format, &error);
        if (!fsrContext) detail::logMsg(2, "FSR frame generation context: %s", error.c_str());
    }
};

PresenterDeviceProvider::PresenterDeviceProvider() : impl_(std::make_unique<Impl>()) {}
PresenterDeviceProvider::~PresenterDeviceProvider() { if (impl_->starter.joinable()) impl_->starter.join(); }

void PresenterDeviceProvider::configure(bool useStreamline, bool loadFrameGeneration, bool deferred, bool loadReflex) {
    impl_->useStreamline = useStreamline;
    impl_->loadFrameGeneration = loadFrameGeneration && !deferred;
    impl_->deferred = useStreamline && deferred;
    impl_->loadReflex = loadReflex;
}
bool PresenterDeviceProvider::streamline_active() const { return impl_->slActive.load(); }
std::string PresenterDeviceProvider::streamline_error() const { std::lock_guard lock(impl_->errorMutex); return impl_->slError; }
uint32_t PresenterDeviceProvider::state_generation() { return streamline::generation(); }
void PresenterDeviceProvider::set_stage(PresenterStage* stage) { impl_->stage.store(stage); }
void PresenterDeviceProvider::set_frame_generation(FrameGeneration mode) { impl_->mode.store(static_cast<int>(mode)); }
FrameGeneration PresenterDeviceProvider::frame_generation() const { return static_cast<FrameGeneration>(impl_->mode.load()); }
void PresenterDeviceProvider::set_frame_generation_allowed(bool allowed) { impl_->allowed.store(allowed); }

void PresenterDeviceProvider::startup() {
    if (!impl_->useStreamline) return;
    if (impl_->deferred) { streamline::setStartPending(true); std::lock_guard lock(impl_->errorMutex); impl_->slError = "starting in the background"; return; }
    streamline::InitParams p;
    p.frameGeneration = impl_->loadFrameGeneration;
    std::string error;
    impl_->slActive = streamline::init(p, &error);
    { std::lock_guard lock(impl_->errorMutex); impl_->slError = error; }
    if (!impl_->slActive) detail::logMsg(0, "Streamline not started: %s", error.c_str());
}

// Deferred start: NVIDIA's start-up (NVAPI, NGX feature loads, DLSS kernels; 3-4 s on an RTX 50 with driver 621)
// runs beside the first frames, which are presented through the plain swap chain with the upscale stage's copy.
void PresenterDeviceProvider::device_created(ID3D12Device* device) {
    if (!impl_->deferred || impl_->starter.joinable()) return;
    device->AddRef();
    impl_->starter = std::thread([this, device] {
        const auto t0 = std::chrono::steady_clock::now();
        streamline::InitParams p;
        p.frameGeneration = false;
        p.manualHooking = true;
        p.reflex = impl_->loadReflex;
        std::string error;
        const bool ok = streamline::init(p, &error) && streamline::attachDevice(device, &error);
        device->Release();
        const long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        { std::lock_guard lock(impl_->errorMutex); impl_->slError = ok ? std::string() : error; }
        if (ok) impl_->slActive.store(true);
        streamline::setStartPending(false);
        if (ok) detail::logMsg(0, "Streamline ready in the background after %lld ms", ms);
        else detail::logMsg(0, "Streamline not started (background, %lld ms): %s", ms, error.c_str());
        if (std::getenv("GDL_BOOT_PROBE")) { std::printf("Timing: streamline %s +%lld ms (background)%c", ok ? "ready" : "failed", ms, '\n'); std::fflush(stdout); }
        impl_->starterDone.store(true);
    });
}

HRESULT PresenterDeviceProvider::create_factory(UINT flags, REFIID riid, void** factory) { return streamline::createFactory(flags, riid, factory); }
HRESULT PresenterDeviceProvider::create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** device) {
    return streamline::createDevice(adapter, level, riid, device);
}

gdl::gpu::SwapChainKind PresenterDeviceProvider::swap_chain_kind() {
    if (frame_generation() == FrameGeneration::Fsr && fsrfg::available(nullptr)) return gdl::gpu::SwapChainKind::fsr_frame_generation;
    return impl_->slActive ? gdl::gpu::SwapChainKind::streamline : gdl::gpu::SwapChainKind::plain;
}
gdl::gpu::SwapChainKind PresenterDeviceProvider::current_swap_chain_kind() const { return impl_->kind; }
bool PresenterDeviceProvider::frame_generation_ready() const {
    return impl_->kind == gdl::gpu::SwapChainKind::fsr_frame_generation &&
           (!impl_->fsrContextAttempted || impl_->fsrContext);
}

HRESULT PresenterDeviceProvider::create_swap_chain(IDXGIFactory2* factory, ID3D12CommandQueue* queue, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc,
                                                   gdl::gpu::SwapChainKind kind, IDXGISwapChain4** chain) {
    impl_->kind = kind;
    impl_->fsrContextAttempted = false;
    if (kind == gdl::gpu::SwapChainKind::fsr_frame_generation) {
        std::string error;
        if (fsrfg::createSwapChain(factory, queue, window, desc, chain, &error)) return S_OK;
        detail::logMsg(2, "FSR frame generation swap chain: %s; using a plain one", error.c_str());
        impl_->kind = impl_->slActive ? gdl::gpu::SwapChainKind::streamline : gdl::gpu::SwapChainKind::plain;
    }
    if (impl_->kind == gdl::gpu::SwapChainKind::streamline && impl_->deferred) {
        IDXGISwapChain1* first = nullptr;
        HRESULT hr = streamline::createSwapChainManual(factory, queue, window, desc, &first);
        if (SUCCEEDED(hr)) {
            hr = first->QueryInterface(__uuidof(IDXGISwapChain4), reinterpret_cast<void**>(chain));
            first->Release();
            if (SUCCEEDED(hr)) return hr;
        }
        detail::logMsg(2, "Streamline swap chain (manual hooking) failed (0x%08lx); using a plain one", (unsigned long)hr);
        impl_->kind = gdl::gpu::SwapChainKind::plain;
    }
    return DeviceProvider::create_swap_chain(factory, queue, window, desc, impl_->kind, chain);
}

void PresenterDeviceProvider::swap_chain_created(ID3D12Device* device, uint32_t width, uint32_t height, DXGI_FORMAT format) {
    Impl& m = *impl_;
    m.width = width; m.height = height; m.format = format; m.device = device;
    uint32_t rw, rh;
    m.renderSize(rw, rh);
    if (m.kind == gdl::gpu::SwapChainKind::fsr_frame_generation) {
        m.makeFsrContext(rw, rh);
    } else {
        // DLSS-G is switched on with the first frame that has temporal inputs (before_execute).
        m.dlssgWanted = frame_generation() == FrameGeneration::Dlss && m.slActive;
        m.dlssgParams = streamline::FrameGenerationParams{};
        m.dlssgParams.outW = width; m.dlssgParams.outH = height; m.dlssgParams.renderW = rw; m.dlssgParams.renderH = rh;
        m.dlssgParams.backBufferFormat = format;
        // the HUD-free picture is made in the back-buffer format and colour space, the UI layer is RGBA8 premultiplied
        m.dlssgParams.hudlessFormat = format;
        m.dlssgParams.uiFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    }
}

void PresenterDeviceProvider::swap_chain_releasing() {
    Impl& m = *impl_;
    if (m.fsrContext) { fsrfg::destroyContext(); m.fsrContext = false; }
    m.fsrContextAttempted = false;
    if (m.dlssgOn) { streamline::setFrameGeneration(false, streamline::FrameGenerationParams{}); m.dlssgOn = false; }
    m.dlssgWanted = false;
}

void PresenterDeviceProvider::swap_chain_released() {
    if (impl_->kind == gdl::gpu::SwapChainKind::fsr_frame_generation) fsrfg::destroySwapChainContext();
}

void PresenterDeviceProvider::begin_frame(uint32_t frameIndex) {
    impl_->frameIndex = frameIndex;
    streamline::beginFrame(frameIndex);
}

void PresenterDeviceProvider::marker(gdl::gpu::FrameMarker m) {
    streamline::Marker s = streamline::Marker::SimulationStart;
    switch (m) {
    case gdl::gpu::FrameMarker::simulation_start: s = streamline::Marker::SimulationStart; break;
    case gdl::gpu::FrameMarker::simulation_end: s = streamline::Marker::SimulationEnd; break;
    case gdl::gpu::FrameMarker::render_submit_start: s = streamline::Marker::RenderSubmitStart; break;
    case gdl::gpu::FrameMarker::render_submit_end: s = streamline::Marker::RenderSubmitEnd; break;
    case gdl::gpu::FrameMarker::present_start: s = streamline::Marker::PresentStart; break;
    case gdl::gpu::FrameMarker::present_end: s = streamline::Marker::PresentEnd; break;
    }
    streamline::marker(s);
}

void PresenterDeviceProvider::picture_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    Impl& m = *impl_;
    m.picX = x; m.picY = y; m.picW = w; m.picH = h;
}

void PresenterDeviceProvider::before_execute(ID3D12GraphicsCommandList* cmd) {
    Impl& m = *impl_;
    FrameData f;
    GpuImage in;
    uint64_t index = 0;
    PresenterStage* s = m.stage.load();
    const bool temporal = s && s->last_frame(f, in, index) && static_cast<uint32_t>(index) == m.frameIndex;
    // The presenter's picture without the 2D layer, and the layer alone (presenter_stages.h FrameUiInputs). The
    // generator then interpolates the picture and puts the HUD back over the generated frame instead of warping it.
    gdl::gpu::FrameUiInputs hud;
    const bool haveHud = temporal && s->last_ui(hud) && static_cast<uint32_t>(hud.frame_index) == m.frameIndex;
    if (temporal) streamline::setConstants(f, in.width, in.height);     // idempotent: DLSS has set them already
    const bool enabled = temporal && m.allowed.load();
    if (m.dlssgWanted && enabled != m.dlssgOn) {
        // On when temporal frames start, off for source A, menus and pause (docs/upscalers.md 13, item 4).
        if (enabled) { m.dlssgParams.renderW = in.width; m.dlssgParams.renderH = in.height; }
        const bool done = streamline::setFrameGeneration(enabled, m.dlssgParams);
        m.dlssgOn = enabled && done;
    }
    if (m.dlssgOn && enabled) {
        streamline::FrameGenerationInputs t;
        t.depth = in.depth; t.motion = in.motion;
        t.depthMotionState = in.depth_state; t.motionState = in.motion_state;
        t.renderW = in.width; t.renderH = in.height; t.outW = m.width; t.outH = m.height;
        if (haveHud) {
            t.hudless = hud.hudless; t.hudlessState = hud.hudless_state;
            t.ui = hud.ui; t.uiState = hud.ui_state;
        }
        if (m.picW && m.picH && m.picX + m.picW <= m.width && m.picY + m.picH <= m.height) {
            t.pictureX = m.picX; t.pictureY = m.picY; t.pictureW = m.picW; t.pictureH = m.picH;
        }
        streamline::tagFrameGenerationInputs(cmd, t);
        if (s) s->note_hud_free(haveHud);
    }
    if (m.fsrContext) {
        // FSR frame generation reads depth and motion in a shader-resource state (ffx-api has no depth
        // state): only frames whose source hands them over that way are generated from.
        const bool readable = (in.depth_state & ~kRead) == 0 && (in.motion_state & ~kRead) == 0;
        if (enabled && readable && (in.width > m.fsrMaxW || in.height > m.fsrMaxH)) {
            s->wait_gpu_idle();             // frames in flight still use the old context
            m.makeFsrContext(in.width, in.height);
        }
        fsrfg::Inputs t;
        t.depth = in.depth; t.motion = in.motion; t.state = kRead;
        t.hudless = haveHud ? hud.hudless : nullptr;      // the back buffer contains the 2D layer; FSR finds it by difference
        t.renderW = in.width; t.renderH = in.height; t.outW = m.width; t.outH = m.height;
        t.pictureX = m.picX; t.pictureY = m.picY; t.pictureW = m.picW; t.pictureH = m.picH;
        if (enabled && readable && s) s->note_hud_free(haveHud);
        fsrfg::frame(cmd, f, t, enabled && readable);
    }
}

void PresenterDeviceProvider::shutdown() {
    if (impl_->starter.joinable()) {
        // Called from the exit-time destructor of the shared context. A start that is still running (an early exit,
        // e.g. the missing-disk error) cannot be joined: the CRT holds its exit-table lock while running destructors,
        // and the Streamline plugin DLLs register their own exit handlers while loading, so join() deadlocked forever.
        // Give it a moment, then leave it to process exit and skip the Streamline teardown it has not finished.
        for (int i = 0; i < 50 && !impl_->starterDone.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (!impl_->starterDone.load()) {
            impl_->starter.detach();
            detail::logMsg(0, "Streamline start still running at exit: left to process exit");
            return;
        }
        impl_->starter.join();   // finished: Streamline must not outlive the device
    }
    swap_chain_releasing();
    streamline::shutdown();
    impl_->slActive = false;
}

} // namespace gdl::upscale
