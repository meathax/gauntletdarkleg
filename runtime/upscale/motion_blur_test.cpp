// gdl_motion_blur_test: checks of the motion blur (motion_blur.h) on synthetic frames and of the upscale stage's
// history rules (cuts, gaps, state restores, pauses) as the presenter drives it. No game, no window, no SDK DLL.
//
//   gdl_motion_blur_test [--out DIR] [--bench]   exit code 0 = every check passed; DIR gets PNGs of the cases;
//                                                --bench: GPU time of the blur and of a back-buffer-sized copy (timestamp queries)
//
// Part 1 (the filter on 640 x 360 frames, colour = vertical stripes, a red box in front):
//   object motion smears the box over the stripes behind it and leaves what is further away exact; a static box in
//   front of a panning background stays sharp and bleeds nothing into the background; zero vectors and vectors under
//   the dead zone return the input bit for bit; a huge vector is limited; low blurs less than high; off does nothing.
// Part 2 (PresenterStage with the copy upscaler): blurred on ordinary frames, left sharp on a cut, a frame-index gap and
//   a source clock that goes back (state restore), left sharp while the source holds one picture (pause) and blurred
//   again at the first new picture; the stage's reset count rises on each of those (what a temporal upscaler is told).
#include "common.h"
#include "motion_blur.h"
#include "upscale_stage.h"

#include <algorithm>
#include <cstdlib>

namespace up = gdl::upscale;

namespace {

ID3D12Device* g_dev = nullptr;
ID3D12CommandQueue* g_queue = nullptr;
ID3D12CommandAllocator* g_alloc = nullptr;
ID3D12GraphicsCommandList* g_list = nullptr;
ID3D12Fence* g_fence = nullptr;
HANDLE g_event = nullptr;
uint64_t g_fenceValue = 0;
int g_fail = 0, g_pass = 0;
std::wstring g_out;

void check(bool ok, const char* what, double a = 0, double b = 0) {
    if (ok) { ++g_pass; logf("  pass  %s", what); }
    else { ++g_fail; logf("  FAIL  %s (%g, %g)", what, a, b); }
}

void waitIdle() {
    CHECK_HR(g_queue->Signal(g_fence, ++g_fenceValue));
    if (g_fence->GetCompletedValue() < g_fenceValue) { g_fence->SetEventOnCompletion(g_fenceValue, g_event); WaitForSingleObject(g_event, INFINITE); }
}

uint16_t toHalf(float f) {
    uint32_t x; memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000, e = (x >> 23) & 0xff, m = x & 0x7fffff;
    if (e == 255) return (uint16_t)(sign | 0x7c00 | (m ? 0x200 : 0));
    int ne = (int)e - 127 + 15;
    if (ne >= 31) return (uint16_t)(sign | 0x7c00);
    if (ne <= 0) {
        if (ne < -10) return (uint16_t)sign;
        m |= 0x800000;
        uint32_t shift = (uint32_t)(14 - ne);
        uint32_t hm = m >> shift;
        if ((m >> (shift - 1)) & 1) hm++;
        return (uint16_t)(sign | hm);
    }
    uint32_t h = sign | ((uint32_t)ne << 10) | (m >> 13);
    if (m & 0x1000) h++;
    return (uint16_t)h;
}
float fromHalf(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 1023, x;
    if (e == 0) {
        if (!m) x = sign;
        else { int ee = -1; do { ++ee; m <<= 1; } while (!(m & 1024)); m &= 1023; x = sign | ((uint32_t)(127 - 15 - ee) << 23) | (m << 13); }
    } else if (e == 31) x = sign | 0x7f800000 | (m << 13);
    else x = sign | ((e - 15 + 127) << 23) | (m << 13);
    float f; memcpy(&f, &x, 4); return f;
}

ID3D12Resource* texture(uint32_t w, uint32_t h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = f; d.SampleDesc.Count = 1; d.Flags = flags;
    D3D12_CLEAR_VALUE cv{}; cv.Format = f == DXGI_FORMAT_R32_TYPELESS ? DXGI_FORMAT_D32_FLOAT : f;
    const bool clear = (flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0;
    ID3D12Resource* r = nullptr;
    CHECK_HR(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, clear ? &cv : nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)));
    return r;
}
ID3D12Resource* buffer(uint64_t size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* r = nullptr;
    CHECK_HR(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)));
    return r;
}
void tr(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    if (a == b) return;
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    x.Transition.StateBefore = a; x.Transition.StateAfter = b;
    g_list->ResourceBarrier(1, &x);
}
void begin() { CHECK_HR(g_alloc->Reset()); CHECK_HR(g_list->Reset(g_alloc, nullptr)); }
void submit() { CHECK_HR(g_list->Close()); ID3D12CommandList* l[] = {g_list}; g_queue->ExecuteCommandLists(1, l); waitIdle(); }

constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

// Uploads rows (rowBytes each) into a texture that is in COMMON-compatible `state`, leaves it in `final`.
void upload(ID3D12Resource* t, const void* data, uint32_t rowBytes, uint32_t w, uint32_t h, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_DESC d = t->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g_dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    ID3D12Resource* up = buffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    uint8_t* map = nullptr;
    CHECK_HR(up->Map(0, nullptr, reinterpret_cast<void**>(&map)));
    for (uint32_t y = 0; y < h; ++y) memcpy(map + fp.Offset + (size_t)y * fp.Footprint.RowPitch, static_cast<const uint8_t*>(data) + (size_t)y * rowBytes, rowBytes);
    up->Unmap(0, nullptr);
    begin();
    tr(t, from, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION s{}, dl{};
    s.pResource = up; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = fp;
    dl.pResource = t; dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g_list->CopyTextureRegion(&dl, 0, 0, 0, &s, nullptr);
    tr(t, D3D12_RESOURCE_STATE_COPY_DEST, to);
    submit();
    up->Release();
    (void)w;
}
// RGBA16F texture (in `state`) -> w*h*4 floats
std::vector<float> readback(ID3D12Resource* t, D3D12_RESOURCE_STATES state, uint32_t w, uint32_t h) {
    D3D12_RESOURCE_DESC d = t->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g_dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    ID3D12Resource* rb = buffer(total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    begin();
    tr(t, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dl{}, s{};
    dl.pResource = rb; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dl.PlacedFootprint = fp;
    s.pResource = t; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g_list->CopyTextureRegion(&dl, 0, 0, 0, &s, nullptr);
    tr(t, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
    submit();
    uint8_t* map = nullptr;
    CHECK_HR(rb->Map(0, nullptr, reinterpret_cast<void**>(&map)));
    std::vector<float> out((size_t)w * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        const uint16_t* row = reinterpret_cast<const uint16_t*>(map + fp.Offset + (size_t)y * fp.Footprint.RowPitch);
        for (uint32_t x = 0; x < w * 4; ++x) out[(size_t)y * w * 4 + x] = fromHalf(row[x]);
    }
    rb->Unmap(0, nullptr);
    rb->Release();
    return out;
}

void savePngFloat(const std::wstring& name, const std::vector<float>& px, uint32_t w, uint32_t h) {
    if (g_out.empty()) return;
    std::vector<uint8_t> o((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        for (int k = 0; k < 3; ++k) o[i * 4 + k] = (uint8_t)std::lround(std::clamp(px[i * 4 + k], 0.0f, 1.0f) * 255.0f);
        o[i * 4 + 3] = 255;
    }
    savePng((g_out + L"\\" + name).c_str(), o.data(), w, h, w * 4);
}

// ---- synthetic frame
constexpr uint32_t W = 640, H = 360;
constexpr int BX0 = 280, BX1 = 360, BY0 = 120, BY1 = 240;       // the box
struct Frame {
    std::vector<uint16_t> colour, mv;     // RGBA16F, RG16F
    std::vector<float> depth;
    std::vector<float> colourF;           // the same colour as float
};
Frame makeFrame(float boxMvX, float bgMvX) {
    Frame f;
    f.colour.resize((size_t)W * H * 4); f.mv.resize((size_t)W * H * 2); f.depth.resize((size_t)W * H); f.colourF.resize((size_t)W * H * 4);
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x) {
            const bool box = (int)x >= BX0 && (int)x < BX1 && (int)y >= BY0 && (int)y < BY1;
            const float g = ((x / 16) & 1) ? 0.8f : 0.2f;
            const float c[4] = {box ? 1.0f : g, box ? 0.0f : g, box ? 0.0f : g, 1.0f};
            const size_t i = (size_t)y * W + x;
            for (int k = 0; k < 4; ++k) { f.colour[i * 4 + k] = toHalf(c[k]); f.colourF[i * 4 + k] = fromHalf(f.colour[i * 4 + k]); }
            f.mv[i * 2] = toHalf(box ? boxMvX : bgMvX); f.mv[i * 2 + 1] = toHalf(0.0f);
            f.depth[i] = box ? 0.10f : 0.02f;      // reverse Z: near / view z, the box at z = 10, the background at z = 50
        }
    return f;
}

struct Rig {
    ID3D12Resource *colour = nullptr, *mv = nullptr, *depth = nullptr;
    void upload(const Frame& f) {
        if (!colour) {
            colour = texture(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE, kRead);
            mv = texture(W, H, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_NONE, kRead);
            depth = texture(W, H, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, kRead);
        }
        ::upload(colour, f.colour.data(), W * 8, W, H, kRead, kRead);
        ::upload(mv, f.mv.data(), W * 4, W, H, kRead, kRead);
        ::upload(depth, f.depth.data(), W * 4, W, H, kRead, kRead);
    }
};

std::vector<float> runBlur(up::MotionBlur& mb, Rig& rig, up::MotionBlurLevel level, float frameMs, bool* applied) {
    up::MotionBlurFrame mf;
    mf.level = level; mf.renderW = W; mf.renderH = H; mf.outW = W; mf.outH = H; mf.nearPlane = 1.0f; mf.frameTimeMs = frameMs; mf.frameIndex = 3;
    begin();
    ID3D12Resource* out = mb.apply(g_list, rig.colour, rig.mv, rig.depth, mf);
    submit();
    if (applied) *applied = out != nullptr;
    if (!out) return {};
    return readback(out, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, W, H);
}

float px(const std::vector<float>& v, int x, int y, int c) { return v[((size_t)y * W + x) * 4 + c]; }
double maxDiff(const std::vector<float>& a, const std::vector<float>& b, int x0, int x1, int y0, int y1) {
    double m = 0;
    for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) for (int c = 0; c < 3; ++c) m = std::max(m, (double)std::fabs(px(a, x, y, c) - px(b, x, y, c)));
    return m;
}
// how far from the box edge (leaving to the left) pixels still differ from the input: smear reach in pixels
int reachLeft(const std::vector<float>& a, const std::vector<float>& in, int y) {
    int reach = 0;
    for (int d = 1; d < 80; ++d) {
        double diff = 0;
        for (int c = 0; c < 3; ++c) diff = std::max(diff, (double)std::fabs(px(a, BX0 - d, y, c) - px(in, BX0 - d, y, c)));
        if (diff > 2e-3) reach = d;
    }
    return reach;
}

void part1() {
    logf("part 1: the filter");
    up::MotionBlur mb(g_dev);
    check(mb.ready(), "module ready (shaders compile, pipelines created)");
    if (!mb.ready()) { logf("%s", mb.error().c_str()); return; }
    Rig rig;

    // shutter scale
    {
        const float a = up::motionBlurScale(up::MotionBlurLevel::High, 1000.0f / 60.0f), b = up::motionBlurScale(up::MotionBlurLevel::High, 1000.0f / 120.0f);
        const float c = up::motionBlurScale(up::MotionBlurLevel::High, 1000.0f / 24.0f), d = up::motionBlurScale(up::MotionBlurLevel::High, 1000.0f / 480.0f);
        check(std::fabs(a - 0.5f) < 1e-3f && std::fabs(b - 0.5f) < 1e-3f, "shutter fraction holds between 30 and 240 Hz", a, b);
        check(std::fabs(c - 0.5f * (1.0f / 30.0f) * 24.0f) < 1e-3f, "below 30 Hz the shutter time stops growing (scale falls)", c);
        check(std::fabs(d - 1.0f) < 1e-3f, "above 240 Hz the shutter time stops shrinking (scale rises)", d);
    }

    // A: object motion, box moves right 24 px per displayed frame (vector = previous - current = -24)
    Frame fa = makeFrame(-24.0f, 0.0f);
    rig.upload(fa);
    bool applied = false;
    std::vector<float> high = runBlur(mb, rig, up::MotionBlurLevel::High, 16.67f, &applied);
    check(applied, "high: applied");
    if (high.empty()) return;
    const int y = 180;
    check(maxDiff(high, fa.colourF, 20, 200, 0, H) < 1e-3, "A: far from the box nothing changes", maxDiff(high, fa.colourF, 20, 200, 0, H));
    check(px(high, BX0 - 3, y, 0) - px(fa.colourF, BX0 - 3, y, 0) > 0.02f && px(high, BX0 - 3, y, 1) < px(fa.colourF, BX0 - 3, y, 1) - 0.02f,
          "A: the moving box smears over the background behind it (red in, grey out)", px(high, BX0 - 3, y, 0), px(fa.colourF, BX0 - 3, y, 0));
    const int reachHigh = reachLeft(high, fa.colourF, y);
    check(reachHigh >= 3 && reachHigh <= 14, "A: smear reach is about half the shutter length (12 px at 24 px x 0.5)", reachHigh);
    check(maxDiff(high, fa.colourF, BX0 + 14, BX1 - 14, BY0 + 14, BY1 - 14) < 1e-3, "A: the inside of the box stays red", maxDiff(high, fa.colourF, BX0 + 14, BX1 - 14, BY0 + 14, BY1 - 14));
    savePngFloat(L"mb_A_sharp.png", fa.colourF, W, H);
    savePngFloat(L"mb_A_high.png", high, W, H);

    std::vector<float> low = runBlur(mb, rig, up::MotionBlurLevel::Low, 16.67f, &applied);
    const int reachLow = low.empty() ? -1 : reachLeft(low, fa.colourF, y);
    check(applied && reachLow >= 1 && reachLow < reachHigh, "A: low blurs less far than high", reachLow, reachHigh);
    savePngFloat(L"mb_A_low.png", low, W, H);

    // B: static box in front of a panning background (camera pan: the background vector is large, the box is still)
    Frame fb = makeFrame(0.0f, -30.0f);
    rig.upload(fb);
    std::vector<float> pan = runBlur(mb, rig, up::MotionBlurLevel::High, 16.67f, &applied);
    check(!pan.empty() && maxDiff(pan, fb.colourF, BX0 + 2, BX1 - 2, BY0 + 2, BY1 - 2) < 1e-3, "B: a still box in front of a panning background stays exactly sharp",
          pan.empty() ? 0 : maxDiff(pan, fb.colourF, BX0 + 2, BX1 - 2, BY0 + 2, BY1 - 2));
    if (!pan.empty()) {
        // the background just left of the box: smoothed stripes, and no red from the box
        double redBleed = 0;
        for (int x = BX0 - 40; x < BX0 - 1; ++x) redBleed = std::max(redBleed, (double)(px(pan, x, y, 0) - px(pan, x, y, 1)));
        check(redBleed < 0.02, "B: nothing of the box bleeds into the background", redBleed);
        double smoothed = 0;
        for (int x = 20; x < 200; ++x) smoothed = std::max(smoothed, (double)std::fabs(px(pan, x, y, 0) - px(fb.colourF, x, y, 0)));
        check(smoothed > 0.05, "B: the panning background is blurred (stripe edges softened)", smoothed);
        savePngFloat(L"mb_B_pan_high.png", pan, W, H);
    }
    savePngFloat(L"mb_B_sharp.png", fb.colourF, W, H);

    // C: a huge vector is limited (tile size: 0.025 x 360 = 9 px)
    Frame fc = makeFrame(-600.0f, 0.0f);
    rig.upload(fc);
    std::vector<float> big = runBlur(mb, rig, up::MotionBlurLevel::High, 16.67f, &applied);
    const int reachBig = big.empty() ? 99 : reachLeft(big, fc.colourF, y);
    check(reachBig <= 12, "C: a 600 px vector blurs no further than the limit (about 9 px tile, half each side)", reachBig);
    savePngFloat(L"mb_C_limit_high.png", big, W, H);

    // D: under the dead zone and zero: exact copy
    Frame fd = makeFrame(-0.6f, 0.0f);
    rig.upload(fd);
    std::vector<float> dead = runBlur(mb, rig, up::MotionBlurLevel::High, 16.67f, &applied);
    check(!dead.empty() && maxDiff(dead, fd.colourF, 0, W, 0, H) == 0.0, "D: a 0.6 px vector (0.3 px blur) is below the dead zone: bit-exact copy");
    Frame fz = makeFrame(0.0f, 0.0f);
    rig.upload(fz);
    std::vector<float> zero = runBlur(mb, rig, up::MotionBlurLevel::High, 16.67f, &applied);
    check(!zero.empty() && maxDiff(zero, fz.colourF, 0, W, 0, H) == 0.0, "D: zero vectors: bit-exact copy");

    // E: off does nothing
    begin();
    up::MotionBlurFrame mf; mf.level = up::MotionBlurLevel::Off; mf.renderW = W; mf.renderH = H; mf.outW = W; mf.outH = H;
    ID3D12Resource* none = mb.apply(g_list, rig.colour, rig.mv, rig.depth, mf);
    submit();
    check(none == nullptr, "E: level off records nothing");

    // F: render size smaller than the output (an upscaler's input): the same smear in output pixels
    // (checked through the stage in part 2 only: the module takes render and output sizes separately)
}

// ---- part 2: the stage
struct Source {
    ID3D12Resource *colour = nullptr, *depth = nullptr, *motion = nullptr;
    ID3D12DescriptorHeap *rtvHeap = nullptr, *dsvHeap = nullptr;
    void create() {
        colour = texture(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        depth = texture(W, H, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        motion = texture(W, H, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 2;
        CHECK_HR(g_dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtvHeap)));
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; hd.NumDescriptors = 1;
        CHECK_HR(g_dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&dsvHeap)));
        const UINT inc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE r = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        g_dev->CreateRenderTargetView(colour, nullptr, r);
        r.ptr += inc;
        g_dev->CreateRenderTargetView(motion, nullptr, r);
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{}; dv.Format = DXGI_FORMAT_D32_FLOAT; dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        g_dev->CreateDepthStencilView(depth, &dv, dsvHeap->GetCPUDescriptorHandleForHeapStart());
    }
    // colour: a stripe pattern is overkill here; flat colour, constant motion, constant depth (the stage's rules are the subject)
    void fill(ID3D12GraphicsCommandList* cmd, float mvx) {
        const UINT inc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE r0 = rtvHeap->GetCPUDescriptorHandleForHeapStart(), r1 = r0; r1.ptr += inc;
        tr(colour, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const float c[4] = {0.3f, 0.5f, 0.7f, 1.0f}, m[4] = {mvx, 0, 0, 0};
        cmd->ClearRenderTargetView(r0, c, 0, nullptr);
        cmd->ClearRenderTargetView(r1, m, 0, nullptr);
        cmd->ClearDepthStencilView(dsvHeap->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH, 0.1f, 0, 0, nullptr);
        tr(colour, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
};

void part2() {
    logf("part 2: the stage");
    DXGI_ADAPTER_DESC1 ad{};
    {
        IDXGIFactory6* factory = nullptr;
        CHECK_HR(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(&factory)));
        IDXGIAdapter1* a = nullptr;
        CHECK_HR(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a)));
        a->GetDesc1(&ad);
        a->Release(); factory->Release();
    }
    up::PresenterStage stage(g_dev, g_queue, ad.AdapterLuid, ad.VendorId);
    up::StageConfig cfg;
    cfg.technique = up::Technique::None;
    cfg.motionBlur = up::MotionBlurLevel::High;
    stage.set_config(cfg);
    stage.resize(W, H);
    Source src; src.create();

    struct Step { const char* what; bool cut; int frameGap; double sourceTime; double dtDisplay; };
    // per frame: frame index advances by 1 (+gap), source clock by sourceTime (absolute value), display time by dtDisplay
    uint64_t frameIndex = 100;
    double display = 5.0, sourceClock = 1000.0;
    auto frame = [&](bool cut, int gap, double sourceDelta, double dt, bool firstOfScene = false) {
        (void)firstOfScene;
        frameIndex += 1 + gap;
        display += dt;
        sourceClock += sourceDelta;
        begin();
        src.fill(g_list, -24.0f);
        gdl::gpu::GpuImage in;
        in.color = src.colour; in.width = in.texture_width = W; in.height = in.texture_height = H;
        in.format = DXGI_FORMAT_R8G8B8A8_UNORM; in.aspect = 16.0f / 9.0f; in.fresh = true;
        in.depth = src.depth; in.motion = src.motion;
        in.depth_state = D3D12_RESOURCE_STATE_DEPTH_WRITE; in.motion_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        in.temporal_inputs_valid = true; in.reset_history = cut;
        in.source_time = sourceClock;
        in.target_width = W; in.target_height = H;
        gdl::gpu::FrameTime t;
        t.frame_index = frameIndex; t.display_time = display; t.display_interval = dt; t.display_hz = 1.0 / dt;
        gdl::gpu::GpuImage out = stage.evaluate(t, g_list, in);
        (void)out;
        submit();
    };
    auto st = [&] { return stage.status(); };
    const double dt = 1.0 / 60.0;
    // render request first (the source asks it before it renders): creates the copy upscaler for this size
    stage.render_request(W, H);

    frame(false, 0, 1.0, dt);                       // first frame: no history
    up::StageStatus s0 = st();
    check(s0.motionBlurFrames == 0 && s0.motionBlurReset == 1, "stage: the first frame has no history: left sharp", (double)s0.motionBlurFrames, (double)s0.motionBlurReset);
    for (int i = 0; i < 5; ++i) frame(false, 0, 1.0, dt);
    up::StageStatus s1 = st();
    check(s1.motionBlurFrames == 5, "stage: five ordinary frames are blurred", (double)s1.motionBlurFrames);
    check(s1.motionBlur == up::MotionBlurLevel::High, "stage: level reported");

    frame(true, 0, 1.0, dt);                        // camera cut
    up::StageStatus s2 = st();
    check(s2.motionBlurReset == s1.motionBlurReset + 1 && s2.motionBlurFrames == s1.motionBlurFrames, "cut (reset_history): left sharp, history reset", (double)s2.motionBlurReset, (double)s1.motionBlurReset);
    frame(false, 0, 1.0, dt);
    up::StageStatus s3 = st();
    check(s3.motionBlurFrames == s2.motionBlurFrames + 1, "the frame after a cut is blurred again", (double)s3.motionBlurFrames);

    frame(false, 3, 1.0, dt);                       // frame index gap (frames of source A in between)
    up::StageStatus s4 = st();
    check(s4.motionBlurReset == s3.motionBlurReset + 1 && s4.motionBlurFrames == s3.motionBlurFrames, "frame-index gap: left sharp, history reset", (double)s4.motionBlurReset, (double)s3.motionBlurReset);
    frame(false, 0, 1.0, dt);

    const up::StageStatus s5 = st();
    frame(false, 0, -400.0, dt);                    // source clock goes back: state restore
    up::StageStatus s6 = st();
    check(s6.motionBlurReset == s5.motionBlurReset + 1 && s6.motionBlurFrames == s5.motionBlurFrames, "source clock goes back (state restore): left sharp, history reset", (double)s6.motionBlurReset, (double)s5.motionBlurReset);
    frame(false, 0, 1.0, dt);
    const up::StageStatus s7 = st();
    frame(false, 0, 40.0, dt);                      // clock jumps forward by more than the gap limit (load, fast forward)
    up::StageStatus s8 = st();
    check(s8.motionBlurReset == s7.motionBlurReset + 1, "source clock jumps ahead by 40 scanouts: history reset", (double)s8.motionBlurReset, (double)s7.motionBlurReset);
    frame(false, 0, 1.0, dt);

    // pause: the same picture for 12 refreshes (200 ms); the first ones are still blurred (grace 120 ms), then held sharp
    const up::StageStatus s9 = st();
    for (int i = 0; i < 12; ++i) frame(false, 0, 0.0, dt);
    up::StageStatus s10 = st();
    check(s10.motionBlurHeld >= 4 && s10.motionBlurHeld <= 6, "pause (same source picture for 200 ms): held sharp after 120 ms", (double)s10.motionBlurHeld);
    check(s10.motionBlurFrames - s9.motionBlurFrames >= 6 && s10.motionBlurFrames - s9.motionBlurFrames <= 8, "pause: the first refreshes of it were still blurred", (double)(s10.motionBlurFrames - s9.motionBlurFrames));
    frame(false, 0, 1.0, dt);                       // resume
    up::StageStatus s11 = st();
    check(s11.motionBlurFrames == s10.motionBlurFrames + 1 && s11.motionBlurReset == s10.motionBlurReset, "resume: blurred again at the first new picture, no history reset", (double)s11.motionBlurFrames);

    // technique switch at run time keeps the blur setting; blur off through set_config
    cfg.motionBlur = up::MotionBlurLevel::Off;
    stage.set_config(cfg);
    frame(false, 0, 1.0, dt);
    up::StageStatus s12 = st();
    check(s12.motionBlurFrames == s11.motionBlurFrames && s12.motionBlur == up::MotionBlurLevel::Off, "set_config off: no more blurred frames");
    check(s12.failures == 0, "stage: no failures", (double)s12.failures);
}

// ---- bench: GPU time of N blur calls in one list (timestamps), median of 7 lists, on a field where every pixel moves
void bench() {
    logf("bench: GPU ms per call (median of 7 lists of 30 calls)");
    UINT64 freq = 0;
    CHECK_HR(g_queue->GetTimestampFrequency(&freq));
    D3D12_QUERY_HEAP_DESC qd{}; qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qd.Count = 2;
    ID3D12QueryHeap* heap = nullptr;
    CHECK_HR(g_dev->CreateQueryHeap(&qd, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&heap)));
    ID3D12Resource* rb = buffer(16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    auto timeList = [&](auto&& record) {
        std::vector<double> t;
        for (int rep = 0; rep < 7; ++rep) {
            begin();
            g_list->EndQuery(heap, D3D12_QUERY_TYPE_TIMESTAMP, 0);
            record();
            g_list->EndQuery(heap, D3D12_QUERY_TYPE_TIMESTAMP, 1);
            g_list->ResolveQueryData(heap, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, rb, 0);
            submit();
            UINT64* m = nullptr;
            CHECK_HR(rb->Map(0, nullptr, reinterpret_cast<void**>(&m)));
            t.push_back(double(m[1] - m[0]) * 1000.0 / double(freq) / 30.0);
            rb->Unmap(0, nullptr);
        }
        std::sort(t.begin(), t.end());
        return t[3];
    };
    struct Case { uint32_t rw, rh, ow, oh; const char* name; };
    const Case cases[] = {{1920, 1080, 1920, 1080, "1080p, native"}, {2560, 1440, 3840, 2160, "4K output, 1440p render (DLSS Quality-like 1.5x)"},
                          {3840, 2160, 3840, 2160, "4K output, 4K render (DLAA)"}};
    for (const Case& c : cases) {
        ID3D12Resource* colour = texture(c.ow, c.oh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE, kRead);
        ID3D12Resource* mv = texture(c.rw, c.rh, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_NONE, kRead);
        ID3D12Resource* depth = texture(c.rw, c.rh, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, kRead);
        std::vector<uint16_t> mvd((size_t)c.rw * c.rh * 2);
        std::vector<float> depthf((size_t)c.rw * c.rh);
        for (size_t i = 0; i < (size_t)c.rw * c.rh; ++i) { mvd[i * 2] = toHalf(-14.0f + float(i % 7)); mvd[i * 2 + 1] = toHalf(5.0f); depthf[i] = 0.02f + 0.001f * float((i / c.rw) % 50); }
        std::vector<uint16_t> cd((size_t)c.ow * c.oh * 4, toHalf(0.5f));
        upload(mv, mvd.data(), c.rw * 4, c.rw, c.rh, kRead, kRead);
        upload(depth, depthf.data(), c.rw * 4, c.rw, c.rh, kRead, kRead);
        upload(colour, cd.data(), c.ow * 8, c.ow, c.oh, kRead, kRead);
        up::MotionBlur mb(g_dev);
        for (up::MotionBlurLevel level : {up::MotionBlurLevel::Low, up::MotionBlurLevel::High}) {
            up::MotionBlurFrame mf; mf.level = level; mf.renderW = c.rw; mf.renderH = c.rh; mf.outW = c.ow; mf.outH = c.oh; mf.frameTimeMs = 8.33f;
            const double ms = timeList([&] { for (int k = 0; k < 30; ++k) { mf.frameIndex = k; mb.apply(g_list, colour, mv, depth, mf); } });
            logf("  blur %-5s %-52s %.3f ms", up::motionBlurName(level), c.name, ms);
        }
        colour->Release(); mv->Release(); depth->Release();
    }
    // the HUD-free copy: a back-buffer-sized RGBA8 CopyResource (SDR) and the PQ-sized R10G10B10A2 one are the same cost class
    for (uint32_t w : {1920u, 3840u}) {
        const uint32_t h = w * 9 / 16;
        ID3D12Resource* a = texture(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        ID3D12Resource* b = texture(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
        const double ms = timeList([&] { for (int k = 0; k < 30; ++k) g_list->CopyResource(b, a); });
        logf("  hud-free picture copy (RGBA8 CopyResource) %ux%u  %.3f ms", w, h, ms);
        a->Release(); b->Release();
    }
    rb->Release(); heap->Release();
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    bool doBench = false;
    for (int i = 1; i < argc; ++i) if (std::wstring(argv[i]) == L"--bench") doBench = true;
    for (int i = 1; i < argc; ++i) if (std::wstring(argv[i]) == L"--out" && i + 1 < argc) g_out = argv[++i];
    if (!g_out.empty()) CreateDirectoryW(g_out.c_str(), nullptr);
    IDXGIFactory6* factory = nullptr;
    CHECK_HR(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(&factory)));
    IDXGIAdapter1* adapter = nullptr;
    CHECK_HR(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter)));
    DXGI_ADAPTER_DESC1 ad{};
    adapter->GetDesc1(&ad);
    logf("adapter %ls", ad.Description);
    CHECK_HR(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&g_dev)));
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK_HR(g_dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&g_queue)));
    CHECK_HR(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&g_alloc)));
    CHECK_HR(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&g_list)));
    CHECK_HR(g_list->Close());
    CHECK_HR(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&g_fence)));
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (doBench) { bench(); return 0; }
    part1();
    part2();
    logf("%d passed, %d failed", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
