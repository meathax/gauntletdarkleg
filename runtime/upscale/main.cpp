// gdl_upscale_test: Direct3D 12 harness for DLSS / DLSS-G / Reflex / FSR 3.1 / XeSS / MSAA / SSAA
// on geometry exported from Gauntlet Dark Legacy (tools/scene_export + tools/upscale/pack_scene.py).
#include "common.h"
#include "shaders.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <map>

Options g_opt;

namespace {

// ------------------------------------------------------------------ options
struct Args {
    std::wstring scene, outDir = L".", ext;   // ext: prefix of an external frame sequence (docs/scene_render.md section 10)
    float extGamma = 1.7f;
    std::string mode = "none", view, fg = "none", prefix, statsFile;
    uint32_t outW = 3840, outH = 2160;
    int frames = 120, warmup = 0;
    double fps = 60.0, speed = 1.0, seconds = 6.0, startTime = 0.0;
    std::vector<int> dumpFrames;
    int dumpEvery = 0;
    float sharpen = 0.0f, mipBias = 0.0f, maskScale = 1.0f, alphaRef = 0.5f;
    int blendMv = -1;   // -1 follow the module's rule for the technique, 0 blended draws write no motion vectors, 1 blended surfaces do, 2 surfaces and particles do, 3 surfaces write vectors and depth
    bool mipBiasAuto = true, useMask = true, window = false, isStatic = false, hud = true, reflex = true;
    bool noJitter = false, vsync = false, focus = false, list = false, resizeTest = false, dumpHudless = false;
    float renderScale = 0.0f;
    int refSamples = 64;
    int crop[4] = {0, 0, 0, 0};
    int cropFrom = -1, cropTo = -1;     // frames dumped as crops (named prefix_crop_NNNN); --dump frames are then full (prefix_full_NNNN)
};
Args A;

struct Tex {
    Com<ID3D12Resource> res;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    uint32_t w = 0, h = 0, samples = 1;
    int srv = -1, rtv = -1, dsv = -1;
};

struct Vertex { float pos[3]; float prev[3]; float uv[2]; uint8_t rgba[4]; };
struct Draw { uint32_t first, count, tex, group; Vec3 centroid; };
struct Group { Vec3 centre; uint32_t kind; };
struct SceneTex { uint32_t w, h, cls; int srv; Com<ID3D12Resource> res; };

struct FrameCB {
    Mat4 viewProjJ, viewProj, prevViewProj, viewRot, prevViewRot;
    float renderSize[4], proj[4], jitterNdc[4], misc[4];
};
struct DrawCB { Mat4 model, prevModel; float params[4]; };
struct PostCB { float a[4], src[4], dst[4], b[4]; };

struct Camera { Vec3 right, up, fwd, eye; };

// ------------------------------------------------------------------ globals
Com<IDXGIFactory6> g_factory;
Com<IDXGIAdapter1> g_adapter;
Com<ID3D12Device> g_dev;
Com<ID3D12CommandQueue> g_queue;
Com<ID3D12CommandAllocator> g_alloc;
Com<ID3D12GraphicsCommandList> g_cmd;
Com<ID3D12Fence> g_fence;
HANDLE g_fenceEvent = nullptr;
uint64_t g_fenceValue = 0;
Com<ID3D12DescriptorHeap> g_srvHeap, g_rtvHeap, g_dsvHeap;
uint32_t g_srvInc = 0, g_rtvInc = 0, g_dsvInc = 0;
int g_srvNext = 0, g_rtvNext = 0, g_dsvNext = 0;
const int kSrvHeapSize = 1024, kScratchBase = 512;
int g_scratchNext = kScratchBase;
Com<ID3D12RootSignature> g_sceneRS, g_postRS;
Com<ID3D12Resource> g_cbRing;
uint8_t* g_cbPtr = nullptr;
size_t g_cbOffset = 0;
const size_t kCbRingSize = 4u << 20;
Com<ID3D12Resource> g_vb, g_particleVb;
uint8_t* g_particlePtr = nullptr;
Com<ID3D12QueryHeap> g_queryHeap;
Com<ID3D12Resource> g_queryBuf, g_readback;
uint64_t g_tsFreq = 1;

std::vector<SceneTex> g_tex;
std::vector<Vertex> g_verts;
std::vector<Draw> g_draws;
std::vector<Group> g_groups;
Camera g_cam0;
float g_hfov = 1.047f, g_near = 1.0f;
int g_smokeTex = -1;
const int kParticles = 56;

Tex g_extColor, g_extDepth, g_extMv, g_ext2d, g_extMask;
bool g_extMaskLoaded = false;    // this frame's set has a _mask.png (particle coverage, docs/scene_render.md 13.2)
std::vector<std::wstring> g_extFrames;
uint32_t g_extW = 0, g_extH = 0;
Com<ID3D12Resource> g_extUpload;
Tex g_color, g_mv, g_mask, g_depth, g_resolved, g_output, g_hudless, g_ui, g_final, g_dummy, g_prevColor;
uint32_t g_renderW = 0, g_renderH = 0, g_samples = 1;
Upscaler* g_up = nullptr;
UpscalerInfo g_upInfo;
int g_accumSamples = 0;     // > 0: supersampling by accumulation
int g_jitterPhases = 0;

Com<ID3DBlob> g_vsScene, g_psOpaque, g_psCutout, g_psBlend, g_vsSky, g_psSky, g_vsFull, g_psBlit, g_psFinal, g_psDebug, g_psUi, g_psComposite, g_psCopy;
std::map<std::string, Com<ID3D12PipelineState>> g_pso;

HWND g_hwnd = nullptr;
Com<IDXGISwapChain4> g_swap;
bool g_quit = false;

// ------------------------------------------------------------------ helpers
D3D12_CPU_DESCRIPTOR_HANDLE cpuAt(ID3D12DescriptorHeap* h, uint32_t inc, int i) {
    D3D12_CPU_DESCRIPTOR_HANDLE c = h->GetCPUDescriptorHandleForHeapStart();
    c.ptr += (SIZE_T)inc * i;
    return c;
}
D3D12_GPU_DESCRIPTOR_HANDLE gpuAt(int i) {
    D3D12_GPU_DESCRIPTOR_HANDLE g = g_srvHeap->GetGPUDescriptorHandleForHeapStart();
    g.ptr += (UINT64)g_srvInc * i;
    return g;
}
D3D12_CPU_DESCRIPTOR_HANDLE srvCpu(int i) { return cpuAt(g_srvHeap, g_srvInc, i); }
D3D12_CPU_DESCRIPTOR_HANDLE rtvCpu(int i) { return cpuAt(g_rtvHeap, g_rtvInc, i); }
D3D12_CPU_DESCRIPTOR_HANDLE dsvCpu(int i) { return cpuAt(g_dsvHeap, g_dsvInc, i); }

void tr(Tex& t, D3D12_RESOURCE_STATES s) {
    if (!t.res || t.state == s) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = t.res;
    b.Transition.StateBefore = t.state;
    b.Transition.StateAfter = s;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g_cmd->ResourceBarrier(1, &b);
    t.state = s;
}

void waitGpu() {
    ++g_fenceValue;
    CHECK_HR(g_queue->Signal(g_fence, g_fenceValue));
    if (g_fence->GetCompletedValue() < g_fenceValue) {
        CHECK_HR(g_fence->SetEventOnCompletion(g_fenceValue, g_fenceEvent));
        WaitForSingleObject(g_fenceEvent, INFINITE);
    }
}

void executeAndWait() {
    CHECK_HR(g_cmd->Close());
    ID3D12CommandList* lists[] = {g_cmd};
    g_queue->ExecuteCommandLists(1, lists);
    waitGpu();
    CHECK_HR(g_alloc->Reset());
    CHECK_HR(g_cmd->Reset(g_alloc, nullptr));
}

D3D12_HEAP_PROPERTIES heapProps(D3D12_HEAP_TYPE t) { D3D12_HEAP_PROPERTIES p{}; p.Type = t; return p; }

Com<ID3D12Resource> makeBuffer(uint64_t size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES hp = heapProps(heap);
    Com<ID3D12Resource> r;
    CHECK_HR(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)));
    return r;
}

DXGI_FORMAT srvFormat(DXGI_FORMAT f) { return f == DXGI_FORMAT_R32_TYPELESS ? DXGI_FORMAT_R32_FLOAT : f; }

void makeTex(Tex& t, uint32_t w, uint32_t h, DXGI_FORMAT fmt, uint32_t samples, bool rt, bool ds, bool uav, const float* clear, const wchar_t* name) {
    t = Tex{};
    t.w = w; t.h = h; t.fmt = fmt; t.samples = samples;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = fmt;
    d.SampleDesc.Count = samples;
    if (rt) d.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if (ds) d.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    if (uav) d.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_CLEAR_VALUE cv{};
    cv.Format = ds ? DXGI_FORMAT_D32_FLOAT : fmt;
    if (ds) cv.DepthStencil.Depth = 0.0f;
    else if (clear) memcpy(cv.Color, clear, 16);
    t.state = ds ? D3D12_RESOURCE_STATE_DEPTH_WRITE : (rt ? D3D12_RESOURCE_STATE_RENDER_TARGET : D3D12_RESOURCE_STATE_COMMON);
    D3D12_HEAP_PROPERTIES hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
    CHECK_HR(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, t.state, (rt || ds) ? &cv : nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&t.res)));
    t.res->SetName(name);
    t.srv = g_srvNext++;
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = srvFormat(fmt);
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (samples > 1) sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
    else { sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1; }
    g_dev->CreateShaderResourceView(t.res, &sd, srvCpu(t.srv));
    if (rt) { t.rtv = g_rtvNext++; g_dev->CreateRenderTargetView(t.res, nullptr, rtvCpu(t.rtv)); }
    if (ds) {
        t.dsv = g_dsvNext++;
        D3D12_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.ViewDimension = samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
        g_dev->CreateDepthStencilView(t.res, &dd, dsvCpu(t.dsv));
    }
}

template <class T> D3D12_GPU_VIRTUAL_ADDRESS pushCb(const T& v) {
    size_t sz = (sizeof(T) + 255) & ~(size_t)255;
    if (g_cbOffset + sz > kCbRingSize) fatal("constant ring overflow");
    memcpy(g_cbPtr + g_cbOffset, &v, sizeof(T));
    D3D12_GPU_VIRTUAL_ADDRESS a = g_cbRing->GetGPUVirtualAddress() + g_cbOffset;
    g_cbOffset += sz;
    return a;
}

Com<ID3DBlob> compile(const char* src, const char* entry, const char* target) {
    Com<ID3DBlob> code, err;
    HRESULT hr = D3DCompile(src, strlen(src), entry, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) fatal("shader %s: %s", entry, err ? (const char*)err->GetBufferPointer() : "?");
    return code;
}

// ------------------------------------------------------------------ scene
void loadScene() {
    FILE* f = _wfopen(A.scene.c_str(), L"rb");
    if (!f) fatal("cannot open scene file");
    char magic[8];
    uint32_t n[4];
    float cam[14];
    int32_t smoke;
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "GDLUPSC1", 8) != 0) fatal("bad scene magic");
    auto rd = [&](void* dst, size_t size, size_t count) { if (fread(dst, size, count, f) != count) fatal("scene file is truncated"); };
    rd(n, 4, 4); rd(cam, 4, 14); rd(&smoke, 4, 1);
    g_cam0.right = {cam[0], cam[1], cam[2]}; g_cam0.up = {cam[3], cam[4], cam[5]}; g_cam0.fwd = {cam[6], cam[7], cam[8]};
    g_cam0.eye = {cam[9], cam[10], cam[11]};
    g_hfov = cam[12]; g_near = cam[13];
    g_smokeTex = smoke;
    std::vector<std::vector<uint8_t>> texels(n[0]);
    g_tex.resize(n[0]);
    for (uint32_t i = 0; i < n[0]; ++i) {
        uint32_t h[3];
        rd(h, 4, 3);
        g_tex[i].w = h[0]; g_tex[i].h = h[1]; g_tex[i].cls = h[2];
        texels[i].resize((size_t)h[0] * h[1] * 4);
        rd(texels[i].data(), 1, texels[i].size());
    }
    g_verts.resize(n[1]);
    for (uint32_t i = 0; i < n[1]; ++i) {
        struct { float p[3]; float uv[2]; uint8_t c[4]; } v;
        rd(&v, 24, 1);
        Vertex& o = g_verts[i];
        memcpy(o.pos, v.p, 12); memcpy(o.prev, v.p, 12); memcpy(o.uv, v.uv, 8); memcpy(o.rgba, v.c, 4);
    }
    g_draws.resize(n[2]);
    for (uint32_t i = 0; i < n[2]; ++i) {
        uint32_t d[4];
        rd(d, 4, 4);
        Draw& o = g_draws[i];
        o.first = d[0]; o.count = d[1]; o.tex = d[2]; o.group = d[3];
        if ((uint64_t)o.first + o.count > g_verts.size() || o.tex >= g_tex.size() || o.group >= n[3]) fatal("scene draw %u is out of range", i);
        Vec3 c{0, 0, 0};
        for (uint32_t k = 0; k < o.count; ++k) { const float* p = g_verts[o.first + k].pos; c = c + Vec3{p[0], p[1], p[2]}; }
        o.centroid = c * (1.0f / (float)std::max(1u, o.count));
    }
    g_groups.resize(n[3]);
    for (uint32_t i = 0; i < n[3]; ++i) {
        struct { float c[3]; uint32_t kind; } g;
        rd(&g, 16, 1);
        g_groups[i].centre = {g.c[0], g.c[1], g.c[2]};
        g_groups[i].kind = g.kind;
    }
    fclose(f);

    // vertex buffer
    uint64_t vbSize = g_verts.size() * sizeof(Vertex);
    g_vb = makeBuffer(vbSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* p = nullptr;
    CHECK_HR(g_vb->Map(0, nullptr, &p));
    memcpy(p, g_verts.data(), vbSize);
    g_vb->Unmap(0, nullptr);
    g_particleVb = makeBuffer(kParticles * 6 * sizeof(Vertex), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    CHECK_HR(g_particleVb->Map(0, nullptr, reinterpret_cast<void**>(&g_particlePtr)));

    // textures with a full box-filtered mip chain
    for (uint32_t i = 0; i < n[0]; ++i) {
        SceneTex& t = g_tex[i];
        std::vector<std::vector<uint8_t>> mips;
        std::vector<std::pair<uint32_t, uint32_t>> dims;
        mips.push_back(texels[i]);
        dims.push_back({t.w, t.h});
        while (dims.back().first > 1 || dims.back().second > 1) {
            uint32_t pw = dims.back().first, ph = dims.back().second;
            uint32_t w = std::max(1u, pw / 2), h = std::max(1u, ph / 2);
            const std::vector<uint8_t>& s = mips.back();
            std::vector<uint8_t> d((size_t)w * h * 4);
            for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
                uint32_t x0 = std::min(pw - 1, x * 2), x1 = std::min(pw - 1, x * 2 + 1);
                uint32_t y0 = std::min(ph - 1, y * 2), y1 = std::min(ph - 1, y * 2 + 1);
                for (int c = 0; c < 4; ++c) {
                    uint32_t sum = s[((size_t)y0 * pw + x0) * 4 + c] + s[((size_t)y0 * pw + x1) * 4 + c] + s[((size_t)y1 * pw + x0) * 4 + c] + s[((size_t)y1 * pw + x1) * 4 + c];
                    d[((size_t)y * w + x) * 4 + c] = (uint8_t)((sum + 2) / 4);
                }
            }
            mips.push_back(std::move(d));
            dims.push_back({w, h});
        }
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = t.w; d.Height = t.h; d.DepthOrArraySize = 1; d.MipLevels = (UINT16)mips.size();
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
        D3D12_HEAP_PROPERTIES hp = heapProps(D3D12_HEAP_TYPE_DEFAULT);
        CHECK_HR(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&t.res)));
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(mips.size());
        std::vector<UINT> rows(mips.size());
        std::vector<UINT64> rowSize(mips.size());
        UINT64 total = 0;
        g_dev->GetCopyableFootprints(&d, 0, (UINT)mips.size(), 0, fp.data(), rows.data(), rowSize.data(), &total);
        Com<ID3D12Resource> up = makeBuffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        uint8_t* dst = nullptr;
        CHECK_HR(up->Map(0, nullptr, reinterpret_cast<void**>(&dst)));
        for (size_t m = 0; m < mips.size(); ++m) {
            for (uint32_t y = 0; y < dims[m].second; ++y)
                memcpy(dst + fp[m].Offset + (size_t)y * fp[m].Footprint.RowPitch, mips[m].data() + (size_t)y * dims[m].first * 4, (size_t)dims[m].first * 4);
            D3D12_TEXTURE_COPY_LOCATION sl{}, dl{};
            sl.pResource = up; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; sl.PlacedFootprint = fp[m];
            dl.pResource = t.res; dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dl.SubresourceIndex = (UINT)m;
            g_cmd->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        }
        up->Unmap(0, nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = t.res; b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        g_cmd->ResourceBarrier(1, &b);
        executeAndWait();
        t.srv = g_srvNext++;
        g_dev->CreateShaderResourceView(t.res, nullptr, srvCpu(t.srv));
    }
    logf("scene: %u textures, %u vertices, %u draws, %u groups", n[0], n[1], n[2], n[3]);
}

Mat4 rotY(float a) {
    Mat4 r = Mat4::identity();
    float c = cosf(a), s = sinf(a);
    r.m[0][0] = c; r.m[0][2] = s; r.m[2][0] = -s; r.m[2][2] = c;
    return r;
}
Mat4 translate(Vec3 t) { Mat4 r = Mat4::identity(); r.m[0][3] = t.x; r.m[1][3] = t.y; r.m[2][3] = t.z; return r; }

Mat4 groupMatrix(uint32_t gi, double t) {
    const Group& g = g_groups[gi];
    float ph = (float)gi * 1.7f, ft = (float)t;
    Mat4 about = mul(translate(g.centre), mul(rotY(0.0f), translate(g.centre * -1.0f)));
    switch (g.kind) {
    case 1: about = mul(translate(g.centre + Vec3{3.0f * sinf(0.9f * ft), 0.0f, 3.0f * cosf(0.9f * ft) - 3.0f}), mul(rotY(0.8f * ft), translate(g.centre * -1.0f))); break;
    case 2: about = mul(translate(g.centre + Vec3{0.0f, 0.6f * sinf(2.0f * ft + ph), 0.0f}), mul(rotY(1.5f * ft + ph), translate(g.centre * -1.0f))); break;
    case 3: about = translate(Vec3{2.5f * sinf(1.7f * ft + ph), 0.0f, 2.5f * cosf(1.3f * ft + 2.0f * ph)}); break;
    default: about = Mat4::identity(); break;
    }
    return about;
}

Camera cameraAt(double t) {
    float ft = (float)t;
    float yaw = 0.10f * sinf(0.6f * ft);
    Mat4 r = rotY(yaw);
    auto rot = [&](Vec3 v) { return Vec3{r.m[0][0] * v.x + r.m[0][2] * v.z, v.y, r.m[2][0] * v.x + r.m[2][2] * v.z}; };
    Camera c;
    c.right = rot(g_cam0.right); c.up = rot(g_cam0.up); c.fwd = rot(g_cam0.fwd);
    c.eye = g_cam0.eye + g_cam0.right * (5.0f * sinf(0.5f * ft)) + g_cam0.up * (1.5f * sinf(0.8f * ft)) + g_cam0.fwd * (4.0f * sinf(0.35f * ft));
    return c;
}
Mat4 viewRot(const Camera& c) {
    Mat4 v = Mat4::identity();
    v.m[0][0] = c.right.x; v.m[0][1] = c.right.y; v.m[0][2] = c.right.z;
    v.m[1][0] = c.up.x; v.m[1][1] = c.up.y; v.m[1][2] = c.up.z;
    v.m[2][0] = c.fwd.x; v.m[2][1] = c.fwd.y; v.m[2][2] = c.fwd.z;
    return v;
}
Mat4 viewMatrix(const Camera& c) {
    Mat4 v = viewRot(c);
    v.m[0][3] = -dot(c.right, c.eye); v.m[1][3] = -dot(c.up, c.eye); v.m[2][3] = -dot(c.fwd, c.eye);
    return v;
}
// Reversed Z, infinite far plane, view space +z forward, +y up.
Mat4 projMatrix(float sx, float sy, float nearPlane, float jxNdc, float jyNdc) {
    Mat4 p{};
    p.m[0][0] = sx; p.m[0][2] = jxNdc;
    p.m[1][1] = sy; p.m[1][2] = jyNdc;
    p.m[2][3] = nearPlane;
    p.m[3][2] = 1.0f;
    return p;
}

float halton(int i, int b) {
    float f = 1.0f, r = 0.0f;
    while (i > 0) { f /= (float)b; r += f * (float)(i % b); i /= b; }
    return r;
}

// ------------------------------------------------------------------ pipelines
void createRootSignatures(float mipBias) {
    {
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range.NumDescriptors = 1; range.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER p[3]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[1].Descriptor.ShaderRegister = 1;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[2].DescriptorTable.NumDescriptorRanges = 1; p[2].DescriptorTable.pDescriptorRanges = &range;
        p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC s{};
        s.Filter = D3D12_FILTER_ANISOTROPIC; s.MaxAnisotropy = 16;
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        s.MipLODBias = mipBias; s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC d{};
        d.NumParameters = 3; d.pParameters = p; d.NumStaticSamplers = 1; d.pStaticSamplers = &s;
        d.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        Com<ID3DBlob> blob, err;
        CHECK_HR(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err));
        CHECK_HR(g_dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&g_sceneRS)));
    }
    {
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range.NumDescriptors = 4; range.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER p[2]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[1].DescriptorTable.NumDescriptorRanges = 1; p[1].DescriptorTable.pDescriptorRanges = &range;
        D3D12_STATIC_SAMPLER_DESC s[2]{};
        s[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; s[0].AddressU = s[0].AddressV = s[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; s[0].MaxLOD = D3D12_FLOAT32_MAX; s[0].ShaderRegister = 0;
        s[1] = s[0]; s[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT; s[1].ShaderRegister = 1;
        D3D12_ROOT_SIGNATURE_DESC d{};
        d.NumParameters = 2; d.pParameters = p; d.NumStaticSamplers = 2; d.pStaticSamplers = s;
        Com<ID3DBlob> blob, err;
        CHECK_HR(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err));
        CHECK_HR(g_dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&g_postRS)));
    }
}

void compileShaders() {
    g_vsScene = compile(kSceneHlsl, "VSMain", "vs_5_1");
    g_psOpaque = compile(kSceneHlsl, "PSOpaque", "ps_5_1");
    g_psCutout = compile(kSceneHlsl, "PSCutout", "ps_5_1");
    g_psBlend = compile(kSceneHlsl, "PSBlend", "ps_5_1");
    g_vsSky = compile(kSceneHlsl, "VSSky", "vs_5_1");
    g_psSky = compile(kSceneHlsl, "PSSky", "ps_5_1");
    g_vsFull = compile(kPostHlsl, "VSFull", "vs_5_1");
    g_psBlit = compile(kPostHlsl, "PSBlit", "ps_5_1");
    g_psFinal = compile(kPostHlsl, "PSFinal", "ps_5_1");
    g_psDebug = compile(kPostHlsl, "PSDebug", "ps_5_1");
    g_psUi = compile(kPostHlsl, "PSUi", "ps_5_1");
    g_psComposite = compile(kPostHlsl, "PSComposite", "ps_5_1");
    g_psCopy = compile(kPostHlsl, "PSCopy", "ps_5_1");
}

// kind: 0 sky, 1 opaque, 2 cutout, 3 blend
ID3D12PipelineState* scenePso(int kind, bool mvWrite, bool blendDepthWrite = false) {
    char key[64];
    snprintf(key, sizeof key, "scene%d_%u_%d_%d", kind, g_samples, mvWrite ? 1 : 0, blendDepthWrite ? 1 : 0);
    auto it = g_pso.find(key);
    if (it != g_pso.end()) return it->second;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    static const D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"PREVPOS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    d.pRootSignature = g_sceneRS;
    ID3DBlob* vs = kind == 0 ? g_vsSky.get() : g_vsScene.get();
    ID3DBlob* ps = kind == 0 ? g_psSky.get() : kind == 1 ? g_psOpaque.get() : kind == 2 ? g_psCutout.get() : g_psBlend.get();
    d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    if (kind != 0) d.InputLayout = {layout, 4};
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.RasterizerState.MultisampleEnable = g_samples > 1;
    d.BlendState.IndependentBlendEnable = TRUE;
    d.BlendState.AlphaToCoverageEnable = (kind == 2 && g_samples > 1);
    for (int i = 0; i < 3; ++i) d.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    if (kind == 3) {
        auto& b0 = d.BlendState.RenderTarget[0];
        b0.BlendEnable = TRUE; b0.SrcBlend = D3D12_BLEND_SRC_ALPHA; b0.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; b0.BlendOp = D3D12_BLEND_OP_ADD;
        b0.SrcBlendAlpha = D3D12_BLEND_ONE; b0.DestBlendAlpha = D3D12_BLEND_ONE; b0.BlendOpAlpha = D3D12_BLEND_OP_MAX;
        if (!mvWrite) d.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
        auto& b2 = d.BlendState.RenderTarget[2];
        b2.BlendEnable = TRUE; b2.SrcBlend = D3D12_BLEND_ONE; b2.DestBlend = D3D12_BLEND_ONE; b2.BlendOp = D3D12_BLEND_OP_MAX;
        b2.SrcBlendAlpha = D3D12_BLEND_ONE; b2.DestBlendAlpha = D3D12_BLEND_ONE; b2.BlendOpAlpha = D3D12_BLEND_OP_MAX;
    } else if (!(kind == 2 && A.view == "class")) {
        d.BlendState.RenderTarget[2].RenderTargetWriteMask = 0;
    }
    d.DepthStencilState.DepthEnable = kind != 0;
    d.DepthStencilState.DepthWriteMask = (kind == 1 || kind == 2 || (kind == 3 && blendDepthWrite)) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 3;
    d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[1] = DXGI_FORMAT_R16G16_FLOAT; d.RTVFormats[2] = DXGI_FORMAT_R8_UNORM;
    d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    d.SampleDesc.Count = g_samples;
    Com<ID3D12PipelineState> pso;
    CHECK_HR(g_dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(&pso)));
    g_pso[key] = pso;
    return g_pso[key];
}

ID3D12PipelineState* postPso(ID3DBlob* ps, DXGI_FORMAT fmt, int blend, const char* name) {
    char key[64];
    snprintf(key, sizeof key, "post_%s_%d_%d", name, (int)fmt, blend);
    auto it = g_pso.find(key);
    if (it != g_pso.end()) return it->second;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = g_postRS;
    d.VS = {g_vsFull->GetBufferPointer(), g_vsFull->GetBufferSize()};
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    auto& b = d.BlendState.RenderTarget[0];
    b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    if (blend == 1) {   // additive
        b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_ONE; b.BlendOp = D3D12_BLEND_OP_ADD;
        b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlendAlpha = D3D12_BLEND_ONE; b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    }
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = fmt;
    d.SampleDesc.Count = 1;
    Com<ID3D12PipelineState> pso;
    CHECK_HR(g_dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(&pso)));
    g_pso[key] = pso;
    return g_pso[key];
}

void setViewport(uint32_t w, uint32_t h) {
    D3D12_VIEWPORT vp{0, 0, (float)w, (float)h, 0, 1};
    D3D12_RECT sc{0, 0, (LONG)w, (LONG)h};
    g_cmd->RSSetViewports(1, &vp);
    g_cmd->RSSetScissorRects(1, &sc);
}

// Full-screen pass. srcs: up to 4 textures (null = dummy).
void postPass(ID3D12PipelineState* pso, Tex* srcs[4], D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h, const PostCB& cb) {
    if (g_scratchNext + 4 > kSrvHeapSize) g_scratchNext = kScratchBase;
    int base = g_scratchNext;
    g_scratchNext += 4;
    for (int i = 0; i < 4; ++i) {
        Tex* t = srcs[i] ? srcs[i] : &g_dummy;
        g_dev->CopyDescriptorsSimple(1, srvCpu(base + i), srvCpu(t->srv), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    ID3D12DescriptorHeap* heaps[] = {g_srvHeap};
    g_cmd->SetDescriptorHeaps(1, heaps);
    g_cmd->SetGraphicsRootSignature(g_postRS);
    g_cmd->SetPipelineState(pso);
    g_cmd->SetGraphicsRootConstantBufferView(0, pushCb(cb));
    g_cmd->SetGraphicsRootDescriptorTable(1, gpuAt(base));
    g_cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    setViewport(w, h);
    g_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_cmd->DrawInstanced(3, 1, 0, 0);
}

PostCB postCb(float a0, float a1, float a2, const Tex* src, uint32_t dw, uint32_t dh) {
    PostCB cb{};
    cb.a[0] = a0; cb.a[1] = a1; cb.a[2] = a2;
    if (src) { cb.src[0] = (float)src->w; cb.src[1] = (float)src->h; cb.src[2] = 1.0f / src->w; cb.src[3] = 1.0f / src->h; }
    cb.dst[0] = (float)dw; cb.dst[1] = (float)dh; cb.dst[2] = 1.0f / dw; cb.dst[3] = 1.0f / dh;
    return cb;
}

// ------------------------------------------------------------------ external frames
// Frames written by the scene renderer tool: PREFIX_tNNNN_3d.png (colour before the DAC gamma),
// _2d.png (premultiplied 2D layer), _depth.f32 (reverse Z, near / view z), _motion.f32 (previous minus
// current, pixels, +x right, +y down, no jitter), .json (size, near, jitter in pixels).
uint16_t toHalf(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int exp = (int)((x >> 23) & 0xFF) - 127 + 15;
    uint32_t man = x & 0x7FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return (uint16_t)sign;
        man = (man | 0x800000u) >> (1 - exp);
        return (uint16_t)(sign | ((man + 0x1000u) >> 13));
    }
    if (exp >= 31) return (uint16_t)(sign | 0x7C00u);
    return (uint16_t)(sign | ((uint32_t)exp << 10) | ((man + 0x1000u) >> 13));
}

std::vector<uint8_t> readFile(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) fatal("cannot open %ls", path.c_str());
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> d((size_t)n);
    if (n && fread(d.data(), 1, (size_t)n, f) != (size_t)n) fatal("short read %ls", path.c_str());
    fclose(f);
    return d;
}

void uploadTex(Tex& t, const uint8_t* data, uint32_t rowBytes) {
    D3D12_RESOURCE_DESC d = t.res->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g_dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    Com<ID3D12Resource> up = makeBuffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    uint8_t* dst = nullptr;
    CHECK_HR(up->Map(0, nullptr, reinterpret_cast<void**>(&dst)));
    for (uint32_t y = 0; y < t.h; ++y) memcpy(dst + fp.Offset + (size_t)y * fp.Footprint.RowPitch, data + (size_t)y * rowBytes, rowBytes);
    up->Unmap(0, nullptr);
    tr(t, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION sl{}, dl{};
    sl.pResource = up; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; sl.PlacedFootprint = fp;
    dl.pResource = t.res; dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g_cmd->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
    tr(t, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    executeAndWait();
}

struct ExtCamera { bool valid = false; float view[12], prevView[12], proj[16], prevProj[16], pos[3]; };
ExtCamera g_extCam;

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

void extInit() {
    for (int i = 0; i < 4096; ++i) {
        wchar_t suffix[16];
        swprintf(suffix, 16, L"_f%03d", i);
        if (GetFileAttributesW((A.ext + suffix + L".json").c_str()) == INVALID_FILE_ATTRIBUTES) break;
        g_extFrames.push_back(A.ext + suffix);
    }
    if (g_extFrames.empty()) fatal("no frames at %ls_f000.json", A.ext.c_str());
    std::vector<uint8_t> j = readFile(g_extFrames[0] + L".json");
    std::string js(j.begin(), j.end());
    auto num = [&](const char* key) { size_t p = js.find(key); if (p == std::string::npos) fatal("json key %s missing", key); return atof(js.c_str() + js.find(':', p) + 1); };
    g_extW = (uint32_t)num("\"width\""); g_extH = (uint32_t)num("\"height\"");
    g_near = (float)num("\"near\"");
}

void extLoadFrame(uint32_t frame, float& jx, float& jy) {
    const std::wstring& base = g_extFrames[frame % g_extFrames.size()];
    std::vector<uint8_t> j = readFile(base + L".json");
    std::string js(j.begin(), j.end());
    size_t p = js.find("\"jitter_pixels\"");
    if (p == std::string::npos) fatal("jitter_pixels missing");
    p = js.find('[', p);
    jx = (float)atof(js.c_str() + p + 1);
    jy = (float)atof(js.c_str() + js.find(',', p) + 1);
    g_extCam.valid = jsonArray(js, "view", g_extCam.view, 12) && jsonArray(js, "prev_view", g_extCam.prevView, 12) && jsonArray(js, "projection", g_extCam.proj, 16) &&
                     jsonArray(js, "prev_projection", g_extCam.prevProj, 16) && jsonArray(js, "camera_position", g_extCam.pos, 3);
    std::vector<uint8_t> rgba;
    uint32_t w = 0, h = 0;
    if (!loadPng((base + L"_3d.png").c_str(), rgba, w, h) || w != g_extW || h != g_extH) fatal("cannot load colour of %ls", base.c_str());
    uploadTex(g_extColor, rgba.data(), w * 4);
    if (!loadPng((base + L"_2d.png").c_str(), rgba, w, h) || w != g_extW || h != g_extH) fatal("cannot load 2D layer of %ls", base.c_str());
    uploadTex(g_ext2d, rgba.data(), w * 4);
    std::vector<uint8_t> depth = readFile(base + L"_depth.f32");
    if (depth.size() != (size_t)g_extW * g_extH * 4) fatal("depth size mismatch");
    uploadTex(g_extDepth, depth.data(), g_extW * 4);
    std::vector<uint8_t> mv = readFile(base + L"_motion.f32");
    if (mv.size() != (size_t)g_extW * g_extH * 8) fatal("motion size mismatch");
    std::vector<uint16_t> half((size_t)g_extW * g_extH * 2);
    const float* f = reinterpret_cast<const float*>(mv.data());
    for (size_t i = 0; i < half.size(); ++i) half[i] = toHalf(f[i]);
    uploadTex(g_extMv, reinterpret_cast<const uint8_t*>(half.data()), g_extW * 4);
    // Reactive mask: the set's _mask.png (grey, 0..255 = particle alpha), red channel into R8_UNORM.
    g_extMaskLoaded = false;
    if (GetFileAttributesW((base + L"_mask.png").c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (!loadPng((base + L"_mask.png").c_str(), rgba, w, h) || w != g_extW || h != g_extH) fatal("cannot load mask of %ls", base.c_str());
        std::vector<uint8_t> r((size_t)w * h);
        for (size_t i = 0; i < r.size(); ++i) r[i] = rgba[i * 4];
        uploadTex(g_extMask, r.data(), w);
        g_extMaskLoaded = true;
    }
}

// ------------------------------------------------------------------ frame
struct FrameState {
    Camera cam, prevCam;
    Mat4 view, prevView, proj;      // proj without jitter
    float sx, sy;
    std::vector<D3D12_GPU_VIRTUAL_ADDRESS> drawCb;
    D3D12_GPU_VIRTUAL_ADDRESS particleCb = 0;
    std::vector<int> blendOrder;
    double t, tPrev;
};

void buildParticles(const FrameState& fs) {
    // smoke plume: billboards, alpha blended, no depth write
    Vertex* v = reinterpret_cast<Vertex*>(g_particlePtr);
    Vec3 emit = g_groups.size() > 1 ? g_groups[1].centre + Vec3{6.0f, 0.0f, 4.0f} : Vec3{0, 0, 0};
    for (auto& g : g_groups) if (g.kind == 1) { emit = g.centre + g_cam0.right * 9.0f + g_cam0.fwd * 7.0f + Vec3{0.0f, -1.0f, 0.0f}; break; }
    struct P { float z; Vertex q[6]; };
    std::vector<P> ps(kParticles);
    double dt = fs.t - fs.tPrev;
    for (int i = 0; i < kParticles; ++i) {
        float life = 3.0f;
        float phase = (float)i / kParticles;
        float a = fmodf((float)(fs.t / life) + phase, 1.0f);
        float ap = a - (float)(dt / life);
        auto posAt = [&](float age) {
            float s = (float)i * 2.399f;
            return emit + Vec3{sinf(s) * (0.3f + 1.4f * age) + 1.5f * age * age, 9.0f * age, cosf(s) * (0.3f + 1.4f * age)};
        };
        auto sizeAt = [&](float age) { return 0.7f + 2.4f * age; };
        Vec3 c = posAt(a), cp = posAt(ap);
        float sz = sizeAt(a), szp = sizeAt(ap);
        float alpha = std::min(1.0f, a * 6.0f) * (1.0f - a) * 0.9f;
        uint8_t grey = (uint8_t)(150 + 60 * sinf((float)i));
        static const float corner[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
        for (int k = 0; k < 6; ++k) {
            Vec3 p = c + fs.cam.right * (corner[k][0] * sz) + fs.cam.up * (corner[k][1] * sz);
            Vec3 pp = cp + fs.prevCam.right * (corner[k][0] * szp) + fs.prevCam.up * (corner[k][1] * szp);
            Vertex& o = ps[i].q[k];
            o.pos[0] = p.x; o.pos[1] = p.y; o.pos[2] = p.z;
            o.prev[0] = pp.x; o.prev[1] = pp.y; o.prev[2] = pp.z;
            o.uv[0] = corner[k][0] * 0.5f + 0.5f; o.uv[1] = 0.5f - corner[k][1] * 0.5f;
            o.rgba[0] = grey; o.rgba[1] = grey; o.rgba[2] = (uint8_t)std::min(255, grey + 10); o.rgba[3] = (uint8_t)(alpha * 255.0f);
        }
        ps[i].z = dot(c - fs.cam.eye, fs.cam.fwd);
    }
    std::sort(ps.begin(), ps.end(), [](const P& a, const P& b) { return a.z > b.z; });
    for (int i = 0; i < kParticles; ++i) memcpy(v + i * 6, ps[i].q, sizeof(Vertex) * 6);
}

void prepareFrame(FrameState& fs, double t, double tPrev) {
    fs.t = t; fs.tPrev = tPrev;
    fs.cam = cameraAt(t); fs.prevCam = cameraAt(tPrev);
    fs.view = viewMatrix(fs.cam); fs.prevView = viewMatrix(fs.prevCam);
    fs.sx = 1.0f / tanf(g_hfov * 0.5f);
    fs.sy = fs.sx * (float)A.outW / (float)A.outH;
    fs.proj = projMatrix(fs.sx, fs.sy, g_near, 0, 0);
    std::vector<Mat4> gm(g_groups.size()), gp(g_groups.size());
    for (size_t i = 0; i < g_groups.size(); ++i) { gm[i] = groupMatrix((uint32_t)i, t); gp[i] = groupMatrix((uint32_t)i, tPrev); }
    fs.drawCb.resize(g_draws.size());
    std::vector<std::pair<float, int>> order;
    for (size_t i = 0; i < g_draws.size(); ++i) {
        const Draw& d = g_draws[i];
        DrawCB cb{};
        cb.model = gm[d.group]; cb.prevModel = gp[d.group];
        cb.params[0] = A.alphaRef; cb.params[1] = g_samples > 1 ? 1.0f : 0.0f;
        fs.drawCb[i] = pushCb(cb);
        if (g_tex[d.tex].cls == 2) {
            const Mat4& m = gm[d.group];
            Vec3 c = d.centroid;
            Vec3 w{m.m[0][0] * c.x + m.m[0][1] * c.y + m.m[0][2] * c.z + m.m[0][3], m.m[1][0] * c.x + m.m[1][1] * c.y + m.m[1][2] * c.z + m.m[1][3], m.m[2][0] * c.x + m.m[2][1] * c.y + m.m[2][2] * c.z + m.m[2][3]};
            order.push_back({dot(w - fs.cam.eye, fs.cam.fwd), (int)i});
        }
    }
    std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.first > b.first; });
    fs.blendOrder.clear();
    for (auto& o : order) fs.blendOrder.push_back(o.second);
    DrawCB pcb{};
    pcb.model = Mat4::identity(); pcb.prevModel = Mat4::identity();
    fs.particleCb = pushCb(pcb);
    buildParticles(fs);
}

// One scene pass at render resolution with the given jitter (pixels).
void scenePass(const FrameState& fs, float jx, float jy) {
    FrameCB cb{};
    float jxn = 2.0f * jx / (float)g_renderW, jyn = -2.0f * jy / (float)g_renderH;
    Mat4 pj = projMatrix(fs.sx, fs.sy, g_near, jxn, jyn);
    cb.viewProjJ = mul(pj, fs.view);
    cb.viewProj = mul(fs.proj, fs.view);
    cb.prevViewProj = mul(fs.proj, fs.prevView);
    cb.viewRot = viewRot(fs.cam); cb.prevViewRot = viewRot(fs.prevCam);
    cb.renderSize[0] = (float)g_renderW; cb.renderSize[1] = (float)g_renderH; cb.renderSize[2] = 1.0f / g_renderW; cb.renderSize[3] = 1.0f / g_renderH;
    cb.proj[0] = fs.sx; cb.proj[1] = fs.sy; cb.proj[2] = g_near;
    cb.jitterNdc[0] = jxn; cb.jitterNdc[1] = jyn;
    cb.misc[0] = A.view == "class" ? 1000.0f : A.maskScale;
    cb.misc[1] = 0.5f;
    D3D12_GPU_VIRTUAL_ADDRESS fcb = pushCb(cb);

    tr(g_color, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(g_mv, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(g_mask, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(g_depth, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[3] = {rtvCpu(g_color.rtv), rtvCpu(g_mv.rtv), rtvCpu(g_mask.rtv)};
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvCpu(g_depth.dsv);
    const float zero[4] = {0, 0, 0, 0};
    g_cmd->ClearRenderTargetView(rtvs[0], zero, 0, nullptr);
    g_cmd->ClearRenderTargetView(rtvs[1], zero, 0, nullptr);
    g_cmd->ClearRenderTargetView(rtvs[2], zero, 0, nullptr);
    g_cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
    g_cmd->OMSetRenderTargets(3, rtvs, FALSE, &dsv);
    setViewport(g_renderW, g_renderH);
    ID3D12DescriptorHeap* heaps[] = {g_srvHeap};
    g_cmd->SetDescriptorHeaps(1, heaps);
    g_cmd->SetGraphicsRootSignature(g_sceneRS);
    g_cmd->SetGraphicsRootConstantBufferView(0, fcb);
    g_cmd->SetGraphicsRootConstantBufferView(1, fs.particleCb);
    g_cmd->SetGraphicsRootDescriptorTable(2, gpuAt(g_tex[0].srv));
    g_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_cmd->SetPipelineState(scenePso(0, true));
    g_cmd->DrawInstanced(3, 1, 0, 0);

    D3D12_VERTEX_BUFFER_VIEW vbv{g_vb->GetGPUVirtualAddress(), (UINT)(g_verts.size() * sizeof(Vertex)), sizeof(Vertex)};
    g_cmd->IASetVertexBuffers(0, 1, &vbv);
    for (int cls = 0; cls < 2; ++cls) {
        g_cmd->SetPipelineState(scenePso(cls + 1, true));
        for (size_t i = 0; i < g_draws.size(); ++i) {
            const Draw& d = g_draws[i];
            if ((int)g_tex[d.tex].cls != cls) continue;
            g_cmd->SetGraphicsRootConstantBufferView(1, fs.drawCb[i]);
            g_cmd->SetGraphicsRootDescriptorTable(2, gpuAt(g_tex[d.tex].srv));
            g_cmd->DrawInstanced(d.count, 1, d.first, 0);
        }
    }
    g_cmd->SetPipelineState(scenePso(3, A.blendMv >= 1, A.blendMv == 3));
    for (int i : fs.blendOrder) {
        const Draw& d = g_draws[i];
        g_cmd->SetGraphicsRootConstantBufferView(1, fs.drawCb[i]);
        g_cmd->SetGraphicsRootDescriptorTable(2, gpuAt(g_tex[d.tex].srv));
        g_cmd->DrawInstanced(d.count, 1, d.first, 0);
    }
    if (g_smokeTex >= 0) {
        D3D12_VERTEX_BUFFER_VIEW pv{g_particleVb->GetGPUVirtualAddress(), (UINT)(kParticles * 6 * sizeof(Vertex)), sizeof(Vertex)};
        g_cmd->IASetVertexBuffers(0, 1, &pv);
        g_cmd->SetPipelineState(scenePso(3, A.blendMv == 2, false));
        g_cmd->SetGraphicsRootConstantBufferView(1, fs.particleCb);
        g_cmd->SetGraphicsRootDescriptorTable(2, gpuAt(g_tex[g_smokeTex].srv));
        g_cmd->DrawInstanced(kParticles * 6, 1, 0, 0);
    }
}

void jitterFor(uint32_t frame, float& jx, float& jy) {
    if (A.noJitter || g_jitterPhases <= 0) { jx = jy = 0; return; }
    int i = (int)(frame % (uint32_t)g_jitterPhases) + 1;
    jx = halton(i, 2) - 0.5f;
    jy = halton(i, 3) - 0.5f;
}

struct Timing { double scene = 0, upscale = 0, post = 0; int n = 0; std::vector<double> vScene, vUpscale, vPost; } g_timing;
double median(std::vector<double> v) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }

// Renders one frame into target (RGBA8, output resolution). Returns the filled inputs for frame generation.
FrameInputs renderFrame(uint32_t frame, double t, double tPrev, D3D12_CPU_DESCRIPTOR_HANDLE targetRtv, Tex* targetTex) {
    g_cbOffset = 0;
    FrameState fs;
    const bool ext = !A.ext.empty();
    float extJx = 0, extJy = 0;
    if (ext) extLoadFrame(frame, extJx, extJy);      // uploads (and flushes the command list) before anything is recorded
    prepareFrame(fs, t, tPrev);
    if (ext) fs.sy = fs.sx * (float)g_extW / (float)g_extH, fs.proj = projMatrix(fs.sx, fs.sy, g_near, 0, 0);
    FrameInputs in{};
    in.cmd = g_cmd;
    in.renderW = g_renderW; in.renderH = g_renderH; in.outW = A.outW; in.outH = A.outH;
    in.viewToClip = fs.proj;
    in.clipToPrevClip = ext ? Mat4::identity() : mul(mul(fs.proj, fs.prevView), inverse(mul(fs.proj, fs.view)));
    in.camPos = fs.cam.eye; in.camRight = fs.cam.right; in.camUp = fs.cam.up; in.camFwd = fs.cam.fwd;
    in.nearPlane = g_near; in.fovY = 2.0f * atanf(1.0f / fs.sy); in.aspect = (float)A.outW / (float)A.outH;
    in.frameTimeMs = (float)((t - tPrev) * 1000.0);
    if (in.frameTimeMs <= 0.0f) in.frameTimeMs = 16.6f;
    in.sharpness = 0.0f;
    in.useMask = A.useMask;
    in.particlesInMotion = A.blendMv == 2;
    in.reset = frame == 0;
    in.frameIndex = frame;
    if (ext && g_extCam.valid) {
        // camera data delivered with the frame (docs/scene_render.md section 10)
        auto view4 = [](const float* v) { Mat4 m = Mat4::identity(); for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) m.m[r][c] = v[r * 4 + c]; return m; };
        Mat4 proj, prevProj;
        memcpy(proj.m, g_extCam.proj, 64); memcpy(prevProj.m, g_extCam.prevProj, 64);
        Mat4 v = view4(g_extCam.view), pv = view4(g_extCam.prevView);
        in.viewToClip = proj;
        in.clipToPrevClip = mul(mul(prevProj, pv), inverse(mul(proj, v)));
        in.camPos = {g_extCam.pos[0], g_extCam.pos[1], g_extCam.pos[2]};
        in.camRight = {v.m[0][0], v.m[0][1], v.m[0][2]}; in.camUp = {v.m[1][0], v.m[1][1], v.m[1][2]}; in.camFwd = {v.m[2][0], v.m[2][1], v.m[2][2]};
        in.fovY = 2.0f * atanf(1.0f / proj.m[1][1]);
        in.aspect = proj.m[1][1] / proj.m[0][0];
    }

    g_cmd->EndQuery(g_queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, 0);
    const float zero[4] = {0, 0, 0, 0};
    if (g_accumSamples > 0) {
        // supersampling by accumulating jittered passes of the same instant
        static const float rgss[4][2] = {{-0.125f, -0.375f}, {0.375f, -0.125f}, {-0.375f, 0.125f}, {0.125f, 0.375f}};
        tr(g_output, D3D12_RESOURCE_STATE_RENDER_TARGET);
        g_cmd->ClearRenderTargetView(rtvCpu(g_output.rtv), zero, 0, nullptr);
        for (int k = 0; k < g_accumSamples; ++k) {
            float jx, jy;
            if (g_accumSamples == 4) { jx = rgss[k][0]; jy = rgss[k][1]; }
            else { jx = halton(k + 1, 2) - 0.5f; jy = halton(k + 1, 3) - 0.5f; }
            scenePass(fs, jx, jy);
            tr(g_color, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            Tex* s[4] = {&g_color, nullptr, nullptr, nullptr};
            postPass(postPso(g_psBlit, g_output.fmt, 1, "blit"), s, rtvCpu(g_output.rtv), A.outW, A.outH, postCb(1.0f / g_accumSamples, 0, 0, &g_color, A.outW, A.outH));
        }
        g_cmd->EndQuery(g_queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, 1);
    } else {
        if (ext) { in.jitterX = extJx; in.jitterY = extJy; }
        else { jitterFor(frame, in.jitterX, in.jitterY); scenePass(fs, in.jitterX, in.jitterY); }
        g_cmd->EndQuery(g_queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, 1);
        Tex* colorSrc = ext ? &g_extColor : &g_color;
        if (g_samples > 1) {
            tr(g_color, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
            tr(g_resolved, D3D12_RESOURCE_STATE_RESOLVE_DEST);
            g_cmd->ResolveSubresource(g_resolved.res, 0, g_color.res, 0, g_color.fmt);
            colorSrc = &g_resolved;
        }
        D3D12_RESOURCE_STATES inState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        tr(*colorSrc, inState);
        if (g_samples == 1 && !ext) { tr(g_mv, inState); tr(g_mask, inState); tr(g_depth, inState); }
        in.color = colorSrc->res; in.depth = g_depth.res; in.mvec = g_mv.res; in.mask = g_mask.res; in.output = g_output.res;
        if (ext) { in.depth = g_extDepth.res; in.mvec = g_extMv.res; in.mask = g_extMaskLoaded ? g_extMask.res : nullptr; in.useMask = A.useMask && g_extMaskLoaded; }
        if (g_up) {
            tr(g_output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (!g_up->evaluate(in)) fatal("upscaler evaluate failed");
        } else {
            tr(g_output, D3D12_RESOURCE_STATE_RENDER_TARGET);
            Tex* s[4] = {colorSrc, nullptr, nullptr, nullptr};
            postPass(postPso(g_psBlit, g_output.fmt, 0, "blit"), s, rtvCpu(g_output.rtv), A.outW, A.outH, postCb(1.0f, 0, 0, colorSrc, A.outW, A.outH));
        }
    }
    g_cmd->EndQuery(g_queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, 2);

    // post: sharpen and clamp into the HUD-less 8-bit target, HUD layer, composite
    tr(g_output, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    tr(g_hudless, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (!A.view.empty() && g_samples == 1 && g_accumSamples == 0) {
        float mode = A.view == "mv" ? 1.0f : A.view == "depth" ? 2.0f : A.view == "class" ? 4.0f : A.view == "reproj" ? 5.0f : A.view == "noreproj" ? 6.0f : 3.0f;
        bool wantPrev = mode > 4.5f;
        D3D12_RESOURCE_STATES inState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        tr(g_color, inState);
        if (wantPrev) tr(g_prevColor, inState);
        Tex* s[4] = {&g_color, &g_mv, &g_depth, wantPrev ? &g_prevColor : &g_mask};
        postPass(postPso(g_psDebug, g_hudless.fmt, 0, "debug"), s, rtvCpu(g_hudless.rtv), A.outW, A.outH, postCb(0, mode, 1.0f / 32.0f * (3840.0f / g_renderW), &g_color, A.outW, A.outH));
        if (wantPrev) {
            tr(g_color, D3D12_RESOURCE_STATE_COPY_SOURCE);
            tr(g_prevColor, D3D12_RESOURCE_STATE_COPY_DEST);
            g_cmd->CopyResource(g_prevColor.res, g_color.res);
        }
    } else {
        Tex* s[4] = {&g_output, nullptr, nullptr, nullptr};
        postPass(postPso(g_psFinal, g_hudless.fmt, 0, "final"), s, rtvCpu(g_hudless.rtv), A.outW, A.outH, postCb(A.sharpen, 0, 0, &g_output, A.outW, A.outH));
    }
    tr(g_ui, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (ext) {
        Tex* s[4] = {&g_ext2d, nullptr, nullptr, nullptr};
        postPass(postPso(g_psCopy, g_ui.fmt, 0, "copy"), s, rtvCpu(g_ui.rtv), A.outW, A.outH, postCb(0, 0, 0, &g_ext2d, A.outW, A.outH));
    } else if (A.hud) {
        Tex hudTex{};
        hudTex.srv = g_tex[0].srv;
        Tex* s[4] = {&hudTex, nullptr, nullptr, nullptr};
        postPass(postPso(g_psUi, g_ui.fmt, 0, "ui"), s, rtvCpu(g_ui.rtv), A.outW, A.outH, postCb(0, 0, 0, nullptr, A.outW, A.outH));
    } else {
        g_cmd->ClearRenderTargetView(rtvCpu(g_ui.rtv), zero, 0, nullptr);
    }
    tr(g_hudless, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    tr(g_ui, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (targetTex) tr(*targetTex, D3D12_RESOURCE_STATE_RENDER_TARGET);
    {
        Tex* s[4] = {&g_hudless, &g_ui, nullptr, nullptr};
        postPass(postPso(g_psComposite, DXGI_FORMAT_R8G8B8A8_UNORM, 0, "composite"), s, targetRtv, A.outW, A.outH, postCb(ext && A.extGamma > 0.0f ? 1.0f / A.extGamma : 0.0f, 0, 0, &g_hudless, A.outW, A.outH));
    }
    g_cmd->EndQuery(g_queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, 3);
    g_cmd->ResolveQueryData(g_queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, g_queryBuf, 0);
    return in;
}

void readTimings(bool count) {
    uint64_t* ts = nullptr;
    D3D12_RANGE r{0, 32};
    if (FAILED(g_queryBuf->Map(0, &r, reinterpret_cast<void**>(&ts)))) return;
    if (count) {
        g_timing.scene += (double)(ts[1] - ts[0]) * 1000.0 / (double)g_tsFreq;
        g_timing.upscale += (double)(ts[2] - ts[1]) * 1000.0 / (double)g_tsFreq;
        g_timing.post += (double)(ts[3] - ts[2]) * 1000.0 / (double)g_tsFreq;
        g_timing.n++;
        g_timing.vScene.push_back((double)(ts[1] - ts[0]) * 1000.0 / (double)g_tsFreq);
        g_timing.vUpscale.push_back((double)(ts[2] - ts[1]) * 1000.0 / (double)g_tsFreq);
        g_timing.vPost.push_back((double)(ts[3] - ts[2]) * 1000.0 / (double)g_tsFreq);
    }
    D3D12_RANGE w{0, 0};
    g_queryBuf->Unmap(0, &w);
}

// ------------------------------------------------------------------ setup
bool parseArgs(int argc, wchar_t** argv) {
    auto narrow = [](const wchar_t* w) { std::string s; for (; *w; ++w) s.push_back((char)*w); return s; };
    for (int i = 1; i < argc; ++i) {
        std::string a = narrow(argv[i]);
        auto next = [&]() -> const wchar_t* { if (i + 1 >= argc) fatal("missing value for %s", a.c_str()); return argv[++i]; };
        if (a == "--scene") A.scene = next();
        else if (a == "--out") A.outDir = next();
        else if (a == "--ext") A.ext = next();
        else if (a == "--ext-gamma") A.extGamma = (float)_wtof(next());
        else if (a == "--mode") A.mode = narrow(next());
        else if (a == "--view") A.view = narrow(next());
        else if (a == "--fg") A.fg = narrow(next());
        else if (a == "--prefix") A.prefix = narrow(next());
        else if (a == "--stats") A.statsFile = narrow(next());
        else if (a == "--ow") A.outW = (uint32_t)_wtoi(next());
        else if (a == "--oh") A.outH = (uint32_t)_wtoi(next());
        else if (a == "--frames") A.frames = _wtoi(next());
        else if (a == "--warmup") A.warmup = _wtoi(next());
        else if (a == "--fps") A.fps = _wtof(next());
        else if (a == "--speed") A.speed = _wtof(next());
        else if (a == "--start") A.startTime = _wtof(next());
        else if (a == "--seconds") A.seconds = _wtof(next());
        else if (a == "--dump-every") A.dumpEvery = _wtoi(next());
        else if (a == "--dump") { std::string s = narrow(next()); size_t p = 0; while (p < s.size()) { A.dumpFrames.push_back(atoi(s.c_str() + p)); p = s.find(',', p); if (p == std::string::npos) break; ++p; } }
        else if (a == "--crop") { std::string s = narrow(next()); sscanf(s.c_str(), "%d,%d,%d,%d", &A.crop[0], &A.crop[1], &A.crop[2], &A.crop[3]); }
        else if (a == "--crop-range") { A.cropFrom = _wtoi(next()); A.cropTo = _wtoi(next()); }
        else if (a == "--sharpen") A.sharpen = (float)_wtof(next());
        else if (a == "--mipbias") { A.mipBias = (float)_wtof(next()); A.mipBiasAuto = false; }
        else if (a == "--mask") A.useMask = _wtoi(next()) != 0;
        else if (a == "--mask-scale") A.maskScale = (float)_wtof(next());
        else if (a == "--alpha-ref") A.alphaRef = (float)_wtof(next());
        else if (a == "--blend-mv") A.blendMv = _wtoi(next());
        else if (a == "--dump-range") { int a0 = _wtoi(next()); int a1 = _wtoi(next()); for (int k = a0; k <= a1; ++k) A.dumpFrames.push_back(k); }
        else if (a == "--hud") A.hud = _wtoi(next()) != 0;
        else if (a == "--reflex") A.reflex = _wtoi(next()) != 0;
        else if (a == "--window") A.window = true;
        else if (a == "--vsync") A.vsync = true;
        else if (a == "--focus") A.focus = true;
        else if (a == "--static") A.isStatic = true;
        else if (a == "--no-jitter") A.noJitter = true;
        else if (a == "--ref-samples") A.refSamples = _wtoi(next());
        else if (a == "--jsign") { std::string s = narrow(next()); sscanf(s.c_str(), "%f,%f", &g_opt.jitterSignX, &g_opt.jitterSignY); }
        else if (a == "--preset") g_opt.dlssPreset = _wtoi(next());
        else if (a == "--allow-unsigned") g_opt.allowUnsigned = true;
        else if (a == "--list") A.list = true;
        else if (a == "--dump-hudless") A.dumpHudless = true;
        else if (a == "--resize-test") A.resizeTest = true;
        else if (a == "--render-scale") A.renderScale = (float)_wtof(next());
        else if (a == "--verbose") g_opt.verbose = true;
        else if (a == "--dll-dir") g_opt.dllDir = next();
        else fatal("unknown option %s", a.c_str());
    }
    if (A.scene.empty()) {
        logf("usage: gdl_upscale_test --scene scene.bin --mode MODE [--out DIR] [--frames N] [--dump a,b,c] [--window --seconds S --fg dlssg|fsr]");
        logf("modes: none copy msaa4 msaa8 ssaa4 ref dlss-aa dlss-q dlss-b dlss-p dlss-up fsr-aa fsr-q fsr-b fsr-p fsr-up xess-aa xess-uq xess-q xess-b xess-p xess-up");
        return false;
    }
    return true;
}

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CLOSE || m == WM_DESTROY || (m == WM_KEYDOWN && w == VK_ESCAPE)) { g_quit = true; return 0; }
    return DefWindowProcW(h, m, w, l);
}

void createDevice(bool useSl) {
    if (useSl) CHECK_HR(slx::createFactory(&g_factory));
    else CHECK_HR(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(&g_factory)));
    CHECK_HR(g_factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&g_adapter)));
    DXGI_ADAPTER_DESC1 ad{};
    g_adapter->GetDesc1(&ad);
    logf("adapter: %ls (vendor %04X device %04X, %.1f GB)", ad.Description, ad.VendorId, ad.DeviceId, (double)ad.DedicatedVideoMemory / (1024.0 * 1024.0 * 1024.0));
    if (useSl) CHECK_HR(slx::createDevice(g_adapter, &g_dev));
    else CHECK_HR(D3D12CreateDevice(g_adapter, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&g_dev)));
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK_HR(g_dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&g_queue)));
    CHECK_HR(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&g_alloc)));
    CHECK_HR(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&g_cmd)));
    CHECK_HR(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&g_fence)));
    g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = kSrvHeapSize; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    CHECK_HR(g_dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g_srvHeap)));
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 64; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    CHECK_HR(g_dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g_rtvHeap)));
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; hd.NumDescriptors = 8;
    CHECK_HR(g_dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g_dsvHeap)));
    g_srvInc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_rtvInc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_dsvInc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    g_cbRing = makeBuffer(kCbRingSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    CHECK_HR(g_cbRing->Map(0, nullptr, reinterpret_cast<void**>(&g_cbPtr)));
    D3D12_QUERY_HEAP_DESC qh{};
    qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 4;
    CHECK_HR(g_dev->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&g_queryHeap)));
    g_queryBuf = makeBuffer(64, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    CHECK_HR(g_queue->GetTimestampFrequency(&g_tsFreq));
}

void dumpFrame(Tex& src, int frame, bool cropped, const wchar_t* suffix) {
    D3D12_RESOURCE_DESC d = src.res->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g_dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    if (!g_readback) g_readback = makeBuffer(total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    tr(src, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION sl{}, dl{};
    sl.pResource = src.res; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dl.pResource = g_readback; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dl.PlacedFootprint = fp;
    g_cmd->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
    executeAndWait();
    uint8_t* p = nullptr;
    CHECK_HR(g_readback->Map(0, nullptr, reinterpret_cast<void**>(&p)));
    uint32_t x = 0, y = 0, w = src.w, h = src.h;
    if (cropped && A.crop[2] > 0) { x = A.crop[0]; y = A.crop[1]; w = A.crop[2]; h = A.crop[3]; }
    wchar_t name[600];
    std::wstring pre(A.prefix.begin(), A.prefix.end());
    swprintf(name, 600, L"%ls\\%ls%ls_%04d.png", A.outDir.c_str(), pre.c_str(), suffix, frame);
    if (!savePng(name, p + (size_t)y * fp.Footprint.RowPitch + (size_t)x * 4, w, h, fp.Footprint.RowPitch)) logf("failed to write %ls", name);
    D3D12_RANGE wr{0, 0};
    g_readback->Unmap(0, &wr);
}

bool wantDump(int frame) {
    if (A.dumpEvery > 0 && frame % A.dumpEvery == 0) return true;
    return std::find(A.dumpFrames.begin(), A.dumpFrames.end(), frame) != A.dumpFrames.end();
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (!parseArgs(argc, argv)) return 1;
    if (A.prefix.empty()) A.prefix = A.mode;
    const bool isDlss = A.mode.rfind("dlss", 0) == 0;
    const bool isFsr = A.mode.rfind("fsr", 0) == 0;
    const bool isXess = A.mode.rfind("xess", 0) == 0;
    const bool fgDlss = A.fg == "dlssg", fgFsr = A.fg == "fsr", reflexOnly = A.fg == "reflex";
    moduleSetup();
    if ((fgDlss || fgFsr) && !A.window) fatal("frame generation needs --window");
    // Like the presenter: try Streamline first whenever it could be wanted; carry on without it if it is absent.
    bool useSl = isDlss || fgDlss || reflexOnly || A.list;
    if (useSl && !slx::load(fgDlss || reflexOnly || A.list)) useSl = false;
    createDevice(useSl);
    DXGI_ADAPTER_DESC1 ad{};
    g_adapter->GetDesc1(&ad);
    DeviceContext dc{g_dev, g_queue, g_adapter, ad.AdapterLuid, ad.VendorId};
    if (A.list || g_opt.verbose) printAvailability(ad.AdapterLuid, ad.VendorId);
    if (A.list) { if (useSl) slx::shutdown(); return 0; }
    if (A.blendMv < 0) A.blendMv = particleVectorsWanted(A.mode) ? 2 : 1;
    if (A.renderScale > 0.0f) { g_opt.forceRenderW = (uint32_t)(A.outW * A.renderScale + 0.5f); g_opt.forceRenderH = (uint32_t)(A.outH * A.renderScale + 0.5f); }

    // mode
    if (!A.ext.empty()) { extInit(); A.frames = (int)g_extFrames.size(); A.hud = true; }
    g_renderW = A.outW; g_renderH = A.outH;
    std::string sub = A.mode.find('-') != std::string::npos ? A.mode.substr(A.mode.find('-') + 1) : "";
    if (A.mode == "none") { g_upInfo.name = "no anti-aliasing"; }
    else if (A.mode == "msaa4") { g_samples = 4; g_upInfo.name = "MSAA 4x + alpha to coverage"; }
    else if (A.mode == "msaa8") { g_samples = 8; g_upInfo.name = "MSAA 8x + alpha to coverage"; }
    else if (A.mode == "ssaa4") { g_accumSamples = 4; g_upInfo.name = "supersampling 4x (rotated grid)"; }
    else if (A.mode == "ref") { g_accumSamples = A.refSamples; g_upInfo.name = "reference (accumulated supersampling)"; }
    else if (isDlss) g_up = createDlssUpscaler();
    else if (isFsr) g_up = createFsrUpscaler();
    else if (isXess) g_up = createXessUpscaler();
    else if (A.mode == "copy") g_up = createCopyUpscaler();
    else fatal("unknown mode %s", A.mode.c_str());
    if (g_up) {
        if (!g_up->init(dc, A.outW, A.outH, sub, A.useMask, g_upInfo)) fatal("upscaler init failed for %s", A.mode.c_str());
        g_renderW = g_upInfo.renderW; g_renderH = g_upInfo.renderH;
        float ratio = (float)A.outW / (float)g_renderW;
        g_jitterPhases = g_upInfo.jitterPhases > 0 ? g_upInfo.jitterPhases : (int)(8.0f * ratio * ratio + 0.5f);
        if (A.mode == "copy") g_jitterPhases = 0;
    }
    if (A.mipBiasAuto) A.mipBias = g_up ? log2f((float)g_renderW / (float)A.outW) : 0.0f;
    logf("mode %s: %s, render %ux%u -> output %ux%u, jitter phases %d, mip bias %.3f", A.mode.c_str(), g_upInfo.name.c_str(), g_renderW, g_renderH, A.outW, A.outH, g_jitterPhases, A.mipBias);

    if (!A.ext.empty() && (g_renderW != g_extW || g_renderH != g_extH))
        fatal("external frames are %ux%u but mode %s at %ux%u output renders %ux%u", g_extW, g_extH, A.mode.c_str(), A.outW, A.outH, g_renderW, g_renderH);
    compileShaders();
    createRootSignatures(A.mipBias);
    loadScene();

    const float zero[4] = {0, 0, 0, 0};
    makeTex(g_dummy, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, 1, false, false, false, nullptr, L"dummy");
    makeTex(g_color, g_renderW, g_renderH, DXGI_FORMAT_R16G16B16A16_FLOAT, g_samples, true, false, false, zero, L"sceneColor");
    makeTex(g_mv, g_renderW, g_renderH, DXGI_FORMAT_R16G16_FLOAT, g_samples, true, false, false, zero, L"sceneMotion");
    makeTex(g_mask, g_renderW, g_renderH, DXGI_FORMAT_R8_UNORM, g_samples, true, false, false, zero, L"sceneMask");
    makeTex(g_depth, g_renderW, g_renderH, DXGI_FORMAT_R32_TYPELESS, g_samples, false, true, false, nullptr, L"sceneDepth");
    if (g_samples > 1) makeTex(g_resolved, g_renderW, g_renderH, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, true, false, false, zero, L"resolved");
    makeTex(g_output, A.outW, A.outH, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, true, false, true, zero, L"upscaled");
    makeTex(g_hudless, A.outW, A.outH, DXGI_FORMAT_R8G8B8A8_UNORM, 1, true, false, false, zero, L"hudless");
    makeTex(g_ui, A.outW, A.outH, DXGI_FORMAT_R8G8B8A8_UNORM, 1, true, false, false, zero, L"ui");
    if (g_samples == 1) makeTex(g_prevColor, g_renderW, g_renderH, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, true, false, false, zero, L"prevColor");
    if (!A.ext.empty()) {
        makeTex(g_extColor, g_extW, g_extH, DXGI_FORMAT_R8G8B8A8_UNORM, 1, false, false, false, nullptr, L"extColor");
        makeTex(g_ext2d, g_extW, g_extH, DXGI_FORMAT_R8G8B8A8_UNORM, 1, false, false, false, nullptr, L"ext2d");
        makeTex(g_extDepth, g_extW, g_extH, DXGI_FORMAT_R32_FLOAT, 1, false, false, false, nullptr, L"extDepth");
        makeTex(g_extMv, g_extW, g_extH, DXGI_FORMAT_R16G16_FLOAT, 1, false, false, false, nullptr, L"extMotion");
        makeTex(g_extMask, g_extW, g_extH, DXGI_FORMAT_R8_UNORM, 1, false, false, false, nullptr, L"extMask");
    }
    makeTex(g_final, A.outW, A.outH, DXGI_FORMAT_R8G8B8A8_UNORM, 1, true, false, false, zero, L"final");
    CreateDirectoryW(A.outDir.c_str(), nullptr);

    double dt = A.speed / A.fps;
    int exitCode = 0;
    double wallMs = 0, presentedFps = 0, renderedFps = 0;
    uint32_t fgStatus = 0;
    uint64_t fgVram = 0;
    if (!A.window) {
        LARGE_INTEGER f0, f1, qf;
        QueryPerformanceFrequency(&qf);
        for (int i = 0; i < A.frames && !g_quit; ++i) {
            double t = A.isStatic ? A.startTime : A.startTime + i * dt;
            double tp = A.isStatic ? A.startTime : (i == 0 ? t : t - dt);
            if (useSl) { slx::beginFrame((uint32_t)i); }
            if (A.resizeTest && g_up && i == A.frames / 2) {
                // exercise Upscaler::resize: drop everything and recreate at the same sizes
                if (!g_up->resizeTo(g_renderW, g_renderH, A.outW, A.outH)) fatal("upscaler resize failed");
                logf("resize at frame %d: ok", i);
            }
            QueryPerformanceCounter(&f0);
            FrameInputs in = renderFrame((uint32_t)i, t, tp, rtvCpu(g_final.rtv), &g_final);
            (void)in;
            executeAndWait();
            QueryPerformanceCounter(&f1);
            bool counted = i >= std::max(A.warmup, std::min(8, A.frames / 2));
            if (!A.ext.empty()) counted = i >= 1;
            readTimings(counted);
            if (counted) wallMs += (double)(f1.QuadPart - f0.QuadPart) * 1000.0 / (double)qf.QuadPart;
            if (A.cropFrom >= 0) {
                if (wantDump(i)) dumpFrame(g_final, i, false, L"_full");
                if (i >= A.cropFrom && i <= A.cropTo) dumpFrame(g_final, i, true, L"_crop");
            } else if (wantDump(i)) dumpFrame(A.dumpHudless ? g_hudless : g_final, i, true, L"");
        }
    } else {
        WNDCLASSW wc{};
        wc.lpfnWndProc = wndProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"GdlUpscaleTest"; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"gdl_upscale_test", WS_POPUP, 0, 0, (int)A.outW, (int)A.outH, nullptr, nullptr, wc.hInstance, nullptr);
        if (A.focus) {
            // DLSS Frame Generation only interpolates while the window has the focus. A background process
            // may not take the foreground unless it has just received input, hence the synthetic key tap.
            ShowWindow(g_hwnd, SW_SHOW);
            INPUT in[2]{};
            in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_F24;
            in[1] = in[0]; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
            SetForegroundWindow(g_hwnd);
            SetFocus(g_hwnd);
        } else {
            ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
        }
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = A.outW; sd.Height = A.outH; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 3; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        if (fgFsr) {
            if (!fsrfg::createSwapChain(dc, g_factory, g_hwnd, sd, &g_swap)) fatal("FSR frame generation swap chain failed");
            if (!fsrfg::init(dc, A.outW, A.outH, g_renderW, g_renderH, sd.Format)) fatal("FSR frame generation context failed");
        } else {
            Com<IDXGISwapChain1> sc1;
            CHECK_HR(g_factory->CreateSwapChainForHwnd(g_queue, g_hwnd, &sd, nullptr, nullptr, &sc1));
            CHECK_HR(sc1->QueryInterface(__uuidof(IDXGISwapChain4), reinterpret_cast<void**>(&g_swap)));
        }
        g_factory->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);
        int bbRtv = g_rtvNext++;
        if (reflexOnly) slx::enableReflex(A.reflex);
        if (fgDlss && !slx::setFrameGen(true, A.outW, A.outH, g_renderW, g_renderH)) logf("DLSS-G could not be enabled");
        LARGE_INTEGER qf, q0, q1, qPrev;
        QueryPerformanceFrequency(&qf);
        QueryPerformanceCounter(&q0);
        qPrev = q0;
        double tPrev = A.startTime, measureStart = 0;
        uint32_t frame = 0, presentCount0 = 0, framesMeasured = 0;
        uint64_t slPresented = 0;
        bool measuring = false;
        while (!g_quit) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            if (useSl) slx::beginFrame(frame);
            QueryPerformanceCounter(&q1);
            double elapsed = (double)(q1.QuadPart - q0.QuadPart) / (double)qf.QuadPart;
            if (elapsed >= A.seconds) break;
            double t = A.startTime + elapsed * A.speed;
            if (useSl) slx::marker(1);   // simulation end
            if (useSl) slx::marker(2);   // render submit start
            Com<ID3D12Resource> bb;
            UINT bi = g_swap->GetCurrentBackBufferIndex();
            CHECK_HR(g_swap->GetBuffer(bi, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&bb)));
            g_dev->CreateRenderTargetView(bb, nullptr, rtvCpu(bbRtv));
            Tex back{};
            back.res = bb; back.state = D3D12_RESOURCE_STATE_PRESENT; back.w = A.outW; back.h = A.outH;
            FrameInputs in = renderFrame(frame, t, frame == 0 ? t : tPrev, rtvCpu(bbRtv), &back);
            tr(back, D3D12_RESOURCE_STATE_PRESENT);
            if (useSl) { slx::setConstants(in); }
            if (fgDlss) slx::tagFrameGenInputs(in, g_hudless.res, g_ui.res, g_hudless.state, g_ui.state);
            if (fgFsr) fsrfg::frame(in, g_hudless.res, g_ui.res, g_ui.state, true);
            CHECK_HR(g_cmd->Close());
            ID3D12CommandList* lists[] = {g_cmd};
            g_queue->ExecuteCommandLists(1, lists);
            if (useSl) slx::marker(3);   // render submit end
            if (useSl) slx::marker(4);   // present start
            HRESULT hr = g_swap->Present(A.vsync ? 1 : 0, A.vsync ? 0 : DXGI_PRESENT_ALLOW_TEARING);
            if (useSl) slx::marker(5);   // present end
            if (FAILED(hr)) { logf("Present failed 0x%08lX", (unsigned long)hr); exitCode = 4; break; }
            waitGpu();
            CHECK_HR(g_alloc->Reset());
            CHECK_HR(g_cmd->Reset(g_alloc, nullptr));
            readTimings(measuring);
            if (fgDlss) {
                uint32_t presented = 0;
                if (slx::frameGenState(presented, fgStatus, fgVram) && measuring) slPresented += presented;
            }
            if (measuring) ++framesMeasured;
            if (!measuring && elapsed > std::min(1.5, A.seconds * 0.3)) {
                measuring = true;
                measureStart = elapsed;
                g_swap->GetLastPresentCount(&presentCount0);
            }
            tPrev = t;
            qPrev = q1;
            ++frame;
        }
        QueryPerformanceCounter(&q1);
        double total = (double)(q1.QuadPart - q0.QuadPart) / (double)qf.QuadPart - measureStart;
        uint32_t presentCount1 = 0;
        g_swap->GetLastPresentCount(&presentCount1);
        renderedFps = total > 0 ? framesMeasured / total : 0;
        presentedFps = total > 0 ? (presentCount1 - presentCount0) / total : 0;
        logf("window had the focus at the end: %d", (int)(GetForegroundWindow() == g_hwnd));
        logf("windowed: %u frames rendered in %.2f s = %.1f fps rendered; swap chain present count %u = %.1f fps", framesMeasured, total, renderedFps, presentCount1 - presentCount0, presentedFps);
        if (fgDlss) {
            logf("DLSS-G: frames presented per rendered frame (reported by Streamline) %.2f, status 0x%X, VRAM estimate %.0f MB", framesMeasured ? (double)slPresented / framesMeasured : 0.0, fgStatus, (double)fgVram / (1024.0 * 1024.0));
            presentedFps = total > 0 ? (double)slPresented / total : 0;
            slx::reflexReport();
            slx::setFrameGen(false, A.outW, A.outH, g_renderW, g_renderH);
        }
        if (reflexOnly) slx::reflexReport();
        if (fgFsr) fsrfg::shutdown();
        waitGpu();
        g_swap.reset();
        if (fgFsr) fsrfg::destroySwapChainContext();
        DestroyWindow(g_hwnd);
    }
    double n = std::max(1, g_timing.n);
    logf("GPU ms per frame (avg over %d): scene %.3f, upscale %.3f, post %.3f, total %.3f", g_timing.n, g_timing.scene / n, g_timing.upscale / n, g_timing.post / n, (g_timing.scene + g_timing.upscale + g_timing.post) / n);
    logf("GPU ms per frame (median): scene %.3f, upscale %.3f, post %.3f", median(g_timing.vScene), median(g_timing.vUpscale), median(g_timing.vPost));
    if (!A.statsFile.empty()) {
        FILE* f = fopen(A.statsFile.c_str(), "a");
        if (f) {
            fprintf(f, "{\"mode\":\"%s\",\"fg\":\"%s\",\"name\":\"%s\",\"render\":[%u,%u],\"output\":[%u,%u],\"frames\":%d,\"gpu_ms\":{\"scene\":%.4f,\"upscale\":%.4f,\"post\":%.4f},\"gpu_ms_median\":{\"scene\":%.4f,\"upscale\":%.4f,\"post\":%.4f},\"wall_ms\":%.3f,\"rendered_fps\":%.2f,\"presented_fps\":%.2f,\"mask\":%d,\"blend_mv\":%d,\"sharpen\":%.2f,\"mip_bias\":%.3f}\n",
                    A.mode.c_str(), A.fg.c_str(), g_upInfo.name.c_str(), g_renderW, g_renderH, A.outW, A.outH, g_timing.n,
                    g_timing.scene / n, g_timing.upscale / n, g_timing.post / n, median(g_timing.vScene), median(g_timing.vUpscale), median(g_timing.vPost), wallMs / n, renderedFps, presentedFps, (int)A.useMask, A.blendMv, A.sharpen, A.mipBias);
            fclose(f);
        }
    }
    waitGpu();
    if (g_up) { g_up->shutdown(); delete g_up; g_up = nullptr; }
    if (useSl) slx::shutdown();
    return exitCode;
}
