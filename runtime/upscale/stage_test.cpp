// gdl_upscale_stage_test: drives gdl::upscale::PresenterStage and PresenterDeviceProvider exactly as the
// presenter (runtime/gpu/presenter.cpp) would, with exported scene sets (PREFIX_fNNN.json, _3d.png,
// _depth.f32, _motion.f32, _mask.png) standing in for source B. No game, no window.
//
// Per frame, in the presenter's order: provider.begin_frame(n); source: render_request(region) and the
// set uploaded on its own command list (source B submits its scene list the same way); marker
// simulation_end / render_submit_start; stage.evaluate(time, list, image); a read-back stands in for the
// post stage; provider.before_execute(list); ExecuteCommandLists; markers.
//
//   gdl_upscale_stage_test --ext PREFIX --tech dlss|fsr|xess|none --quality aa|uq|q|b|p|up [--preset N]
//        [--ow W --oh H] [--out DIR --name NAME] [--mask 0|1] [--dll-dir DIR] [--no-streamline]
//        [--sharpness S] [--switch N:TECH:QUALITY] [--gap N] [--resize N:W:H] [--dump-from N]
// --switch changes the technique at frame N through set_config (as the settings menu would);
// --gap skips frame index N (a frame of source A in between); --resize calls stage.resize at frame N.
// Output: OUT/NAME_NNNN.png (the stage output, 8-bit, before any gamma) for tools/upscale/analyse_game.py.
#include "common.h"
#include "upscale_stage.h"

#include <cstdlib>
#include <map>

namespace up = gdl::upscale;

namespace {

struct Args {
    std::wstring ext, out = L".", dllDir;
    std::string name = "stage", tech = "none", quality = "aa";
    int preset = 0;
    float sharpness = -1.0f;
    uint32_t ow = 0, oh = 0;
    bool mask = true, streamline = true;
    int switchAt = -1; std::string switchTech, switchQuality;
    int gapAt = -1;
    int resizeAt = -1; uint32_t resizeW = 0, resizeH = 0;
    int dumpFrom = 0;
} A;

std::string narrow(const wchar_t* w) { std::string s; for (; *w; ++w) s.push_back((char)*w); return s; }

up::Technique techOf(const std::string& t) {
    return t == "dlss" ? up::Technique::Dlss : t == "fsr" ? up::Technique::Fsr : t == "xess" ? up::Technique::Xess : up::Technique::None;
}
up::Quality qualityOf(const std::string& m) {
    return m == "aa" ? up::Quality::NativeAA : m == "uq" ? up::Quality::UltraQuality : m == "q" ? up::Quality::Quality
         : m == "b" ? up::Quality::Balanced : m == "p" ? up::Quality::Performance : up::Quality::UltraPerformance;
}

std::vector<uint8_t> readFile(const std::wstring& path) {
    std::vector<uint8_t> d;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return d;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    d.resize((size_t)n);
    if (n > 0 && fread(d.data(), 1, (size_t)n, f) != (size_t)n) d.clear();
    fclose(f);
    return d;
}

bool jsonArray(const std::string& js, const char* key, float* out, int n) {
    size_t p = js.find(std::string("\"") + key + "\":[");
    if (p == std::string::npos) return false;
    p = js.find('[', p) + 1;
    for (int i = 0; i < n; ++i) {
        out[i] = (float)atof(js.c_str() + p);
        p = js.find_first_of(",]", p);
        if (p == std::string::npos) return false;
        ++p;
    }
    return true;
}
double jsonNumber(const std::string& js, const char* key, double dflt) {
    size_t p = js.find(std::string("\"") + key + "\":");
    if (p == std::string::npos) return dflt;
    return atof(js.c_str() + js.find(':', p) + 1);
}
bool jsonBool(const std::string& js, const char* key) {
    size_t p = js.find(std::string("\"") + key + "\":");
    return p != std::string::npos && js.compare(js.find(':', p) + 1, 4, "true") == 0;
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

// ---- device objects
ID3D12Device* g_dev = nullptr;
ID3D12CommandQueue* g_queue = nullptr;
ID3D12CommandAllocator* g_alloc[2] = {};
ID3D12GraphicsCommandList* g_list = nullptr;
ID3D12Fence* g_fence = nullptr;
HANDLE g_event = nullptr;
uint64_t g_fenceValue = 0;

void waitIdle() {
    CHECK_HR(g_queue->Signal(g_fence, ++g_fenceValue));
    if (g_fence->GetCompletedValue() < g_fenceValue) { g_fence->SetEventOnCompletion(g_fenceValue, g_event); WaitForSingleObject(g_event, INFINITE); }
}

ID3D12Resource* texture(uint32_t w, uint32_t h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, const wchar_t* name) {
    D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = f; d.SampleDesc.Count = 1; d.Flags = flags;
    ID3D12Resource* r = nullptr;
    CHECK_HR(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)));
    r->SetName(name);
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
void tr(ID3D12GraphicsCommandList* c, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    if (a == b) return;
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    x.Transition.StateBefore = a; x.Transition.StateAfter = b;
    c->ResourceBarrier(1, &x);
}

// The "source": the textures source B owns (colour PSR when handed over; depth DEPTH_WRITE; motion and mask RENDER_TARGET).
struct Source {
    uint32_t w = 0, h = 0;
    ID3D12Resource *colour = nullptr, *depth = nullptr, *motion = nullptr, *mask = nullptr;
    ID3D12Resource* upload = nullptr;
    uint64_t uploadSize = 0;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    std::vector<std::wstring> frames;
    float aspect = 16.0f / 9.0f;

    void create() {
        colour = texture(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, L"source colour");
        depth = texture(w, h, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, L"source depth");
        motion = texture(w, h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, L"source motion");
        mask = texture(w, h, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, L"source mask");
        CHECK_HR(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&alloc)));
        CHECK_HR(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&list)));
        CHECK_HR(list->Close());
        uploadSize = (uint64_t)w * h * 4 * 4 + 4 * 65536;
        upload = buffer(uploadSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    }

    // Uploads one set and submits it on the source's own list (as SceneRenderer submits its scene list).
    bool load(int i, gdl::gpu::GpuImage& img, bool withMask) {
        const std::wstring& base = frames[(size_t)i % frames.size()];
        std::vector<uint8_t> j = readFile(base + L".json");
        std::string js(j.begin(), j.end());
        float jit[2] = {0, 0};
        if (!jsonArray(js, "jitter_pixels", jit, 2)) fatal("jitter_pixels missing in %ls", base.c_str());
        img.jitter[0] = jit[0]; img.jitter[1] = jit[1];
        gdl::gpu::TemporalCamera& c = img.camera;
        c.valid = jsonArray(js, "view", c.view, 12) && jsonArray(js, "prev_view", c.prev_view, 12) && jsonArray(js, "projection", c.projection, 16) &&
                  jsonArray(js, "prev_projection", c.prev_projection, 16) && jsonArray(js, "camera_position", c.camera_position, 3);
        c.near_plane = (float)jsonNumber(js, "near", 1.0);
        img.reset_history = jsonBool(js, "reset_history");

        std::vector<uint8_t> rgba; uint32_t pw = 0, ph = 0;
        if (!loadPng((base + L"_3d.png").c_str(), rgba, pw, ph) || pw != w || ph != h) fatal("cannot load colour of %ls", base.c_str());
        std::vector<uint8_t> dep = readFile(base + L"_depth.f32");
        if (dep.size() != (size_t)w * h * 4) fatal("depth size mismatch");
        std::vector<uint8_t> mv = readFile(base + L"_motion.f32");
        if (mv.size() != (size_t)w * h * 8) fatal("motion size mismatch");
        std::vector<uint16_t> half((size_t)w * h * 2);
        const float* fm = reinterpret_cast<const float*>(mv.data());
        for (size_t k = 0; k < half.size(); ++k) half[k] = toHalf(fm[k]);
        std::vector<uint8_t> m8;
        bool haveMask = false;
        if (withMask && GetFileAttributesW((base + L"_mask.png").c_str()) != INVALID_FILE_ATTRIBUTES) {
            std::vector<uint8_t> mr; uint32_t mw = 0, mh = 0;
            if (!loadPng((base + L"_mask.png").c_str(), mr, mw, mh) || mw != w || mh != h) fatal("cannot load mask of %ls", base.c_str());
            m8.resize((size_t)w * h);
            for (size_t k = 0; k < m8.size(); ++k) m8[k] = mr[k * 4];
            haveMask = true;
        }

        CHECK_HR(alloc->Reset());
        CHECK_HR(list->Reset(alloc, nullptr));
        uint8_t* map = nullptr;
        CHECK_HR(upload->Map(0, nullptr, reinterpret_cast<void**>(&map)));
        uint64_t offset = 0;
        auto put = [&](ID3D12Resource* t, const uint8_t* data, uint32_t rowBytes, D3D12_RESOURCE_STATES state) {
            D3D12_RESOURCE_DESC d = t->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
            UINT64 total = 0;
            g_dev->GetCopyableFootprints(&d, 0, 1, offset, &fp, nullptr, nullptr, &total);
            for (uint32_t y = 0; y < h; ++y) memcpy(map + fp.Offset + (size_t)y * fp.Footprint.RowPitch, data + (size_t)y * rowBytes, rowBytes);
            offset = (fp.Offset + total + 65535) & ~uint64_t(65535);
            tr(list, t, state, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION s{}, dl{};
            s.pResource = upload; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = fp;
            dl.pResource = t; dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list->CopyTextureRegion(&dl, 0, 0, 0, &s, nullptr);
            tr(list, t, D3D12_RESOURCE_STATE_COPY_DEST, state);
        };
        put(colour, rgba.data(), w * 4, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        put(depth, dep.data(), w * 4, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        put(motion, reinterpret_cast<const uint8_t*>(half.data()), w * 4, D3D12_RESOURCE_STATE_RENDER_TARGET);
        if (haveMask) put(mask, m8.data(), w, D3D12_RESOURCE_STATE_RENDER_TARGET);
        upload->Unmap(0, nullptr);
        CHECK_HR(list->Close());
        ID3D12CommandList* l[] = {list};
        g_queue->ExecuteCommandLists(1, l);
        waitIdle();      // one upload buffer: the next set may overwrite it

        img.color = colour; img.width = img.texture_width = w; img.height = img.texture_height = h;
        img.format = DXGI_FORMAT_R8G8B8A8_UNORM; img.aspect = aspect;
        img.fresh = true;
        img.depth = depth; img.motion = motion; img.particle_mask = haveMask ? mask : nullptr;
        img.depth_state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        img.motion_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        img.mask_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        img.temporal_inputs_valid = true;
        return true;
    }
};

bool parse(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        auto next = [&]() -> const wchar_t* { if (i + 1 >= argc) fatal("missing value for %ls", a.c_str()); return argv[++i]; };
        if (a == L"--ext") A.ext = next();
        else if (a == L"--out") A.out = next();
        else if (a == L"--name") A.name = narrow(next());
        else if (a == L"--tech") A.tech = narrow(next());
        else if (a == L"--quality") A.quality = narrow(next());
        else if (a == L"--preset") A.preset = _wtoi(next());
        else if (a == L"--sharpness") A.sharpness = (float)_wtof(next());
        else if (a == L"--ow") A.ow = (uint32_t)_wtoi(next());
        else if (a == L"--oh") A.oh = (uint32_t)_wtoi(next());
        else if (a == L"--mask") A.mask = _wtoi(next()) != 0;
        else if (a == L"--dll-dir") A.dllDir = next();
        else if (a == L"--no-streamline") A.streamline = false;
        else if (a == L"--gap") A.gapAt = _wtoi(next());
        else if (a == L"--dump-from") A.dumpFrom = _wtoi(next());
        else if (a == L"--switch") {
            std::string v = narrow(next());
            char t[16] = {}, q[16] = {};
            if (sscanf(v.c_str(), "%d:%15[^:]:%15s", &A.switchAt, t, q) != 3) fatal("bad --switch");
            A.switchTech = t; A.switchQuality = q;
        } else if (a == L"--resize") {
            std::string v = narrow(next());
            if (sscanf(v.c_str(), "%d:%u:%u", &A.resizeAt, &A.resizeW, &A.resizeH) != 3) fatal("bad --resize");
        } else { logf("unknown option %ls", a.c_str()); return false; }
    }
    if (A.ext.empty()) { logf("usage: gdl_upscale_stage_test --ext PREFIX --tech dlss|fsr|xess|none --quality aa|q|... [--ow W --oh H] [--out DIR --name NAME]"); return false; }
    return true;
}

void moduleLog(int level, const char* msg) {
    if (level == 0) return;
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == 10 || msg[n - 1] == 13)) --n;
    logf("[%s] %.*s", level == 2 ? "error" : "warn", (int)n, msg);
}

} // namespace

Options g_opt;

int wmain(int argc, wchar_t** argv) {
    if (!parse(argc, argv)) return 1;
    up::setLogCallback(moduleLog);
    if (!A.dllDir.empty()) up::setDllFolder(A.dllDir);

    // Device through the provider, as gpu_context.cpp does with an installed provider.
    up::PresenterDeviceProvider provider;
    provider.configure(A.streamline, false);
    provider.startup();
    logf("Streamline %s%s%s", provider.streamline_active() ? "active" : "not active", provider.streamline_error().empty() ? "" : ": ", provider.streamline_error().c_str());
    IDXGIFactory6* factory = nullptr;
    CHECK_HR(provider.create_factory(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(&factory)));
    IDXGIAdapter1* adapter = nullptr;
    CHECK_HR(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter)));
    DXGI_ADAPTER_DESC1 ad{};
    adapter->GetDesc1(&ad);
    logf("adapter %ls", ad.Description);
    CHECK_HR(provider.create_device(adapter, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&g_dev)));
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK_HR(g_dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&g_queue)));
    for (auto& a : g_alloc) CHECK_HR(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&a)));
    CHECK_HR(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc[0], nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&g_list)));
    CHECK_HR(g_list->Close());
    CHECK_HR(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&g_fence)));
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    for (const up::Availability& a : up::enumerate(ad.AdapterLuid, ad.VendorId))
        logf("available: %-5s %s%s%s", up::techniqueName(a.technique), a.available ? "yes" : "no", a.available ? "" : "  ", a.reason.c_str());

    // Source sets.
    Source src;
    for (int i = 0; i < 4096; ++i) {
        wchar_t suffix[16];
        swprintf(suffix, 16, L"_f%03d", i);
        if (GetFileAttributesW((A.ext + suffix + L".json").c_str()) == INVALID_FILE_ATTRIBUTES) break;
        src.frames.push_back(A.ext + suffix);
    }
    if (src.frames.empty()) fatal("no sets at %ls_f000.json", A.ext.c_str());
    {
        std::vector<uint8_t> j = readFile(src.frames[0] + L".json");
        std::string js(j.begin(), j.end());
        src.w = (uint32_t)jsonNumber(js, "width", 0); src.h = (uint32_t)jsonNumber(js, "height", 0);
    }
    if (!A.ow) { A.ow = src.w; A.oh = src.h; }
    src.aspect = (float)A.ow / (float)A.oh;      // the sets fill the output rectangle
    src.create();

    up::PresenterStage stage(g_dev, g_queue, ad.AdapterLuid, ad.VendorId);
    provider.set_stage(&stage);
    up::StageConfig cfg;
    cfg.technique = techOf(A.tech);
    cfg.quality = qualityOf(A.quality);
    cfg.dlssPreset = A.preset;
    cfg.sharpness = A.sharpness;
    stage.set_config(cfg);
    stage.resize(A.ow, A.oh);

    CreateDirectoryW(A.out.c_str(), nullptr);
    ID3D12Resource* readback = nullptr;
    uint64_t readbackSize = 0;
    int failures = 0;
    uint64_t frameIndex = 0;
    uint32_t bbW = A.ow, bbH = A.oh;     // back buffer
    const int n = (int)src.frames.size();
    for (int i = 0; i < n; ++i, ++frameIndex) {
        if (i == A.gapAt) ++frameIndex;          // a frame shown from source A in between
        if (i == A.switchAt) {
            up::StageConfig c2 = cfg;
            c2.technique = techOf(A.switchTech);
            c2.quality = qualityOf(A.switchQuality);
            stage.set_config(c2);
            logf("frame %d: set_config(%s %s)", i, up::techniqueName(c2.technique), up::qualityName(c2.quality));
        }
        if (i == A.resizeAt) { waitIdle(); bbW = A.resizeW; bbH = A.resizeH; stage.resize(bbW, bbH); logf("frame %d: resize(%u, %u)", i, A.resizeW, A.resizeH); }
        provider.begin_frame((uint32_t)frameIndex);
        gdl::gpu::FrameTime time;
        time.frame_index = frameIndex;
        time.display_hz = 120.0;
        time.display_interval = 1.0 / 120.0;
        time.display_time = (double)frameIndex / 120.0;
        time.vsync_locked = true;

        // Source B's image_for: the region, the stage's render request, the render (here: the set).
        gdl::gpu::GpuImage img;
        img.target_width = bbW; img.target_height = bbH;
        img.upscale = &stage;
        uint32_t regionH = bbH, regionW = (uint32_t)std::lround(regionH * (double)src.aspect);
        if (regionW > bbW) { regionW = bbW; regionH = (uint32_t)std::lround(regionW / (double)src.aspect); }
        const gdl::gpu::RenderRequest req = img.upscale->render_request(regionW, regionH);
        if (i == 0 || i == A.switchAt || i == A.resizeAt)
            logf("frame %d: region %ux%u, render request %ux%u jitter %d phases %u mip bias %.3f", i, regionW, regionH, req.width, req.height, (int)req.jitter, req.jitter_phases, req.mip_bias);
        if (req.width != src.w || req.height != src.h) {
            logf("frame %d: the stage asks for %ux%u, the sets are %ux%u: frame skipped", i, req.width, req.height, src.w, src.h);
            ++failures;
            continue;
        }
        src.load(i, img, A.mask);
        img.sequence = (uint64_t)i;
        img.source_time = i * 0.5;      // 120 Hz display of a 60.386 Hz source clock, roughly

        CHECK_HR(g_alloc[frameIndex & 1]->Reset());
        CHECK_HR(g_list->Reset(g_alloc[frameIndex & 1], nullptr));
        provider.marker(gdl::gpu::FrameMarker::simulation_end);
        provider.marker(gdl::gpu::FrameMarker::render_submit_start);
        gdl::gpu::GpuImage out = stage.evaluate(time, g_list, img);
        if (out.color == img.color) { logf("frame %d: stage returned the input unchanged", i); ++failures; }
        if (cfg.technique == up::Technique::None && A.switchAt < 0 && A.resizeAt < 0) {
            // Frame generation also consumes motion and depth at native resolution.
            up::FrameData f;
            gdl::gpu::GpuImage inputs;
            uint64_t index = 0;
            const bool expectedReset = i == 0 || i == A.gapAt || img.reset_history;
            if (!stage.last_frame(f, inputs, index) || index != frameIndex || f.reset != expectedReset) {
                logf("frame %d: copy lost frame-generation history (expected reset %d)", i, int(expectedReset));
                ++failures;
            }
        }
        // The post stage would sample out.color here; the test reads it back.
        D3D12_RESOURCE_DESC od = out.color->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT64 total = 0;
        g_dev->GetCopyableFootprints(&od, 0, 1, 0, &fp, nullptr, nullptr, &total);
        if (total > readbackSize) {
            if (readback) { waitIdle(); readback->Release(); }
            readback = buffer(total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            readbackSize = total;
        }
        tr(g_list, out.color, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION s{}, d{};
        s.pResource = out.color; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        d.pResource = readback; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint = fp;
        g_list->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
        tr(g_list, out.color, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        provider.before_execute(g_list);
        CHECK_HR(g_list->Close());
        ID3D12CommandList* l[] = {g_list};
        g_queue->ExecuteCommandLists(1, l);
        provider.marker(gdl::gpu::FrameMarker::render_submit_end);
        provider.marker(gdl::gpu::FrameMarker::present_start);
        provider.marker(gdl::gpu::FrameMarker::present_end);
        waitIdle();
        if (g_dev->GetDeviceRemovedReason() != S_OK) fatal("device removed at frame %d", i);
        if (i >= A.dumpFrom) {
            uint8_t* p = nullptr;
            CHECK_HR(readback->Map(0, nullptr, reinterpret_cast<void**>(&p)));
            const uint32_t w = out.width, h = out.height;
            std::vector<uint8_t> rgba((size_t)w * h * 4);
            const bool half = od.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* row = p + fp.Offset + (size_t)y * fp.Footprint.RowPitch;
                for (uint32_t x = 0; x < w * 4; ++x) {
                    float v = half ? fromHalf(reinterpret_cast<const uint16_t*>(row)[x]) : row[x] / 255.0f;
                    v = v < 0 ? 0 : v > 1 ? 1 : v;
                    rgba[(size_t)y * w * 4 + x] = (uint8_t)std::nearbyint(v * 255.0f);
                }
                for (uint32_t x = 0; x < w; ++x) rgba[((size_t)y * w + x) * 4 + 3] = 255;
            }
            D3D12_RANGE wr{0, 0};
            readback->Unmap(0, &wr);
            wchar_t name[600];
            std::wstring pre(A.name.begin(), A.name.end());
            swprintf(name, 600, L"%ls\\%ls_%04d.png", A.out.c_str(), pre.c_str(), i);
            if (!savePng(name, rgba.data(), w, h, w * 4)) logf("cannot write %ls", name);
        }
    }
    const up::StageStatus st = stage.status();
    logf("stage: requested %s, active %s %s, render %ux%u -> %ux%u; evaluations %llu, pass-through %llu, copies %llu, resets %llu, recreations %llu, failures %llu",
         up::techniqueName(st.requested), up::techniqueName(st.active), up::qualityName(st.quality), st.renderW, st.renderH, st.outW, st.outH,
         (unsigned long long)st.evaluations, (unsigned long long)st.passThrough, (unsigned long long)st.copies, (unsigned long long)st.resets,
         (unsigned long long)st.recreations, (unsigned long long)st.failures);
    logf("stage: %s%s%s", st.description.c_str(), st.fallbackReason.empty() ? "" : "; fallback: ", st.fallbackReason.c_str());
    waitIdle();
    provider.set_stage(nullptr);
    return failures ? 3 : 0;
}
