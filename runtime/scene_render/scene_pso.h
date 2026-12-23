#pragma once
// Pipeline state creation for the scene renderer: counters for "late" creations (after the renderer was built), and an
// ID3D12PipelineLibrary that keeps the driver's compiled pipelines on disk between runs (next to the .cso cache).
//
//   GDL_SCENE_PSO_LOG=1            one stderr line per pipeline created after construction ("late"), and a summary
//   GDL_SCENE_PIPELINE_LIBRARY=0   switches the on-disk pipeline library off
//
// Threads: create_graphics / create_compute may be called from any thread. The library object is guarded by one mutex
// (Load / Store / Serialize); the driver's Create* call itself runs outside the lock, so misses compile in parallel.
// A pipeline library is a pure cache: any failure (missing file, other driver, other adapter, damaged blob, E_INVALIDARG,
// D3D12_ERROR_ADAPTER_NOT_FOUND, D3D12_ERROR_DRIVER_VERSION_MISMATCH) falls back to an empty library or to plain creation.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <exception>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include "../shader_disk_cache.h"     // (relative: the ray-tracing headers bring this file into targets without runtime/ on their path)
#include "pso_samplers.h"             // why a stored pipeline is only good for one numbering of the static samplers

#define GDL_PSO_STR2(x) #x
#define GDL_PSO_STR(x) GDL_PSO_STR2(x)
#define GDL_PSO_SITE (__FILE__ ":" GDL_PSO_STR(__LINE__))

namespace gdl::pso {

struct Counters {
    std::atomic<uint32_t> created{0}, late{0}, lib_hits{0}, lib_misses{0};
    std::atomic<uint64_t> late_us{0}, create_us{0}, hash_us{0}, lock_wait_us{0};
};
inline Counters& counters() { static Counters c; return c; }
// Renderers under construction (any thread): a creation while this is 0 happens in a frame, which is a "late" one.
inline std::atomic<int>& building() { static std::atomic<int> b{0}; return b; }
struct BuildScope {
    BuildScope() { building().fetch_add(1); }
    ~BuildScope() { building().fetch_sub(1); }
};
inline bool log_on() {
    static const bool v = [] { const char* e = std::getenv("GDL_SCENE_PSO_LOG"); return e && std::atoi(e) != 0; }();
    return v;
}
inline bool library_enabled() {
    static const bool v = [] { const char* e = std::getenv("GDL_SCENE_PIPELINE_LIBRARY"); return !(e && std::atoi(e) == 0); }();
    return v;
}
inline const char* short_site(const char* site) {
    const char* s = site;
    for (const char* p = site; *p; ++p) if (*p == '/' || *p == '\\') s = p + 1;
    return s;
}

inline void note(const char* site, uint64_t key, double ms, bool hit) {
    Counters& c = counters();
    c.created.fetch_add(1, std::memory_order_relaxed);
    c.create_us.fetch_add(static_cast<uint64_t>(ms * 1000.0), std::memory_order_relaxed);
    if (building().load(std::memory_order_relaxed) == 0) {
        c.late.fetch_add(1, std::memory_order_relaxed);
        c.late_us.fetch_add(static_cast<uint64_t>(ms * 1000.0), std::memory_order_relaxed);
        if (log_on()) std::fprintf(stderr, "SCENE PSO late: %s key=%08llx %.2f ms%s\n", short_site(site), static_cast<unsigned long long>(key), ms, hit ? " (library)" : "");
    }
}

// ---- hashing of a pipeline description (stable across runs: no pointers, no __FILE__:__LINE__)
struct Hasher {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    void mix(uint64_t v) { h ^= v; h *= 0xff51afd7ed558ccdull; h ^= h >> 32; h *= 0xc4ceb9fe1a85ec53ull; h ^= h >> 29; }
    void u(uint64_t v) { mix(v); }
    void bytes(const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        mix(n);
        size_t i = 0;
        for (; i + 8 <= n; i += 8) { uint64_t w; std::memcpy(&w, b + i, 8); mix(w); }
        uint64_t t = 0;
        if (n > i) std::memcpy(&t, b + i, n - i);
        mix(t);
    }
    void str(const char* s) { bytes(s ? s : "", s ? std::strlen(s) : 0); }
    static uint64_t hash_bytecode(const D3D12_SHADER_BYTECODE& c) {
        if (!c.pShaderBytecode || c.BytecodeLength == 0) {
            Hasher empty;
            empty.bytes("", 0);
            return empty.h;
        }
        // Sharded cache keyed by (ptr, len) + 32-byte head/tail fingerprint (covers DXBC magic + 16-byte digest + tail),
        // so hundreds of PSOs sharing ~20 shader blobs hash each blob once and reused heap addresses never collide.
        struct Entry {
            const void* ptr = nullptr;
            size_t len = 0;
            uint8_t fp[32] = {};
            uint64_t hash = 0;
        };
        struct Shard {
            std::mutex m;
            std::vector<Entry> entries;
        };
        static constexpr size_t kShards = 16;
        static std::array<Shard, kShards>* const shards = new std::array<Shard, kShards>();
        uint8_t fp[32] = {};
        const auto* b = static_cast<const uint8_t*>(c.pShaderBytecode);
        const size_t head = std::min<size_t>(c.BytecodeLength, 24);
        std::memcpy(fp, b, head);
        if (c.BytecodeLength >= 8) std::memcpy(fp + 24, b + c.BytecodeLength - 8, 8);
        const size_t si = (reinterpret_cast<uintptr_t>(c.pShaderBytecode) >> 6) & (kShards - 1);
        Shard& sh = (*shards)[si];
        {
            std::lock_guard<std::mutex> g(sh.m);
            for (const Entry& e : sh.entries) {
                if (e.ptr == c.pShaderBytecode && e.len == c.BytecodeLength && std::memcmp(e.fp, fp, 32) == 0)
                    return e.hash;
            }
        }
        Hasher x;
        x.bytes(c.pShaderBytecode, c.BytecodeLength);
        const uint64_t hval = x.h;
        {
            std::lock_guard<std::mutex> g(sh.m);
            for (Entry& e : sh.entries) {
                if (e.ptr == c.pShaderBytecode && e.len == c.BytecodeLength) {
                    std::memcpy(e.fp, fp, 32);
                    e.hash = hval;
                    return hval;
                }
            }
            if (sh.entries.size() >= 64) sh.entries.erase(sh.entries.begin());
            Entry ne;
            ne.ptr = c.pShaderBytecode;
            ne.len = c.BytecodeLength;
            std::memcpy(ne.fp, fp, 32);
            ne.hash = hval;
            sh.entries.push_back(ne);
        }
        return hval;
    }
    void code(const D3D12_SHADER_BYTECODE& c) { mix(hash_bytecode(c)); }
    void flt(float f) { uint32_t v; std::memcpy(&v, &f, 4); mix(v); }
};
inline uint64_t hash_desc(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d, const char* site) {
    (void)site;   // logging only: never hash __FILE__:__LINE__ or code edits invalidate cached driver PSOs
    Hasher x;
    x.u(1u);
    x.code(d.VS); x.code(d.PS); x.code(d.DS); x.code(d.HS); x.code(d.GS);
    x.u(d.StreamOutput.NumEntries);
    x.u(d.BlendState.AlphaToCoverageEnable); x.u(d.BlendState.IndependentBlendEnable);
    for (const D3D12_RENDER_TARGET_BLEND_DESC& r : d.BlendState.RenderTarget) {
        x.u(r.BlendEnable); x.u(r.LogicOpEnable); x.u(r.SrcBlend); x.u(r.DestBlend); x.u(r.BlendOp);
        x.u(r.SrcBlendAlpha); x.u(r.DestBlendAlpha); x.u(r.BlendOpAlpha); x.u(r.LogicOp); x.u(r.RenderTargetWriteMask);
    }
    x.u(d.SampleMask);
    const D3D12_RASTERIZER_DESC& z = d.RasterizerState;
    x.u(z.FillMode); x.u(z.CullMode); x.u(z.FrontCounterClockwise); x.u(static_cast<uint32_t>(z.DepthBias)); x.flt(z.DepthBiasClamp);
    x.flt(z.SlopeScaledDepthBias); x.u(z.DepthClipEnable); x.u(z.MultisampleEnable); x.u(z.AntialiasedLineEnable);
    x.u(z.ForcedSampleCount); x.u(z.ConservativeRaster);
    const D3D12_DEPTH_STENCIL_DESC& s = d.DepthStencilState;
    x.u(s.DepthEnable); x.u(s.DepthWriteMask); x.u(s.DepthFunc); x.u(s.StencilEnable); x.u(s.StencilReadMask); x.u(s.StencilWriteMask);
    for (const D3D12_DEPTH_STENCILOP_DESC* o : {&s.FrontFace, &s.BackFace}) { x.u(o->StencilFailOp); x.u(o->StencilDepthFailOp); x.u(o->StencilPassOp); x.u(o->StencilFunc); }
    x.u(d.InputLayout.NumElements);
    for (UINT i = 0; i < d.InputLayout.NumElements; ++i) {
        const D3D12_INPUT_ELEMENT_DESC& e = d.InputLayout.pInputElementDescs[i];
        x.str(e.SemanticName); x.u(e.SemanticIndex); x.u(e.Format); x.u(e.InputSlot); x.u(e.AlignedByteOffset); x.u(e.InputSlotClass); x.u(e.InstanceDataStepRate);
    }
    x.u(d.IBStripCutValue); x.u(d.PrimitiveTopologyType); x.u(d.NumRenderTargets);
    for (DXGI_FORMAT f : d.RTVFormats) x.u(f);
    x.u(d.DSVFormat); x.u(d.SampleDesc.Count); x.u(d.SampleDesc.Quality); x.u(d.NodeMask); x.u(d.Flags);
    return x.h;
}
inline uint64_t hash_desc(const D3D12_COMPUTE_PIPELINE_STATE_DESC& d, const char* site) {
    (void)site;   // logging only: never hash __FILE__:__LINE__
    Hasher x;
    x.u(2u); x.code(d.CS); x.u(d.NodeMask); x.u(d.Flags);
    return x.h;
}

// ---- the library
class Library {
public:
    // Opens (or replaces) the library for this device. `dir` is the UTF-8 folder of the .cso cache; `stamp` identifies
    // the code that builds the descriptions (a new executable starts a new library file).
    void open(ID3D12Device* dev, const std::string& dir, const std::string& stamp) {
        if (!dev || dir.empty() || !library_enabled()) return;
        std::lock_guard<std::mutex> g(m_);
        if (dev_ == dev && lib_) return;
        save_locked();
        close_locked();
        prime_static_samplers(dev);       // (already done where the game makes its devices)
        SamplerProbe probe(dev, dir);
        if (!probe.ok()) return;          // no way to tell whether stored pipelines fit this run: plain creation
        dev_ = dev;
        ID3D12Device1* dev1 = nullptr;
        if (FAILED(dev->QueryInterface(__uuidof(ID3D12Device1), reinterpret_cast<void**>(&dev1))) || !dev1) return;
        dev1_ = dev1;
        file_ = dir + "/pipeline_lib_" + adapter_key(dev) + "_" + hex(Hasher_of(stamp)) + ".bin";
        seed_from_other_build(dir);
        std::string bytes;
        bool loaded = false;
        if (gdl::shader_cache_read_any(file_, bytes, size_t(1) << 30)) {
            blobs_.emplace_back(std::make_unique<std::string>(std::move(bytes)));
            const std::string& b = *blobs_.back();       // the library reads this memory for as long as it lives (kept in blobs_)
            loaded = SUCCEEDED(dev1_->CreatePipelineLibrary(b.data(), b.size(), __uuidof(ID3D12PipelineLibrary), reinterpret_cast<void**>(&lib_))) && lib_;
            if (!loaded) lib_ = nullptr;
            if (loaded && !probe.agrees(lib_)) {      // compiled with other sampler numbers: not one pipeline of it may be used
                std::fprintf(stderr, "scene renderer: stored pipelines are of another sampler order, filling the library again\n");
                lib_->Release(); lib_ = nullptr;
                blobs_.pop_back();
                loaded = false;
            }
            if (loaded) {
                // Extra read-only library handles are created lazily per worker thread on first Load, so open() never
                // pays 11 serial CreatePipelineLibrary calls and worker threads construct their own handles in parallel.
                auto src = std::make_unique<ReaderSource>(ReaderSource{dev1_, b.data(), b.size(), ++reader_gen_});
                const ReaderSource* raw = src.get();
                reader_sources_.push_back(std::move(src));
                reader_src_.store(raw, std::memory_order_release);
            }
        }
        if (!loaded) {
            if (FAILED(dev1_->CreatePipelineLibrary(nullptr, 0, __uuidof(ID3D12PipelineLibrary), reinterpret_cast<void**>(&lib_)))) lib_ = nullptr;
            if (lib_ && !probe.store(lib_)) { lib_->Release(); lib_ = nullptr; }
        }
        on_.store(lib_ != nullptr);
        prune_old(dir);
    }
    bool active() const { return on_.load(std::memory_order_relaxed); }
    HRESULT load_or_create(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d, uint64_t key, const char* site, void** out, bool& hit) {
        return go(key, site, out, hit, [&](ID3D12PipelineLibrary* l, const wchar_t* n, void** o) { return l->LoadGraphicsPipeline(n, d, __uuidof(ID3D12PipelineState), o); },
                  [&](void** o) { return dev_->CreateGraphicsPipelineState(d, __uuidof(ID3D12PipelineState), o); });
    }
    HRESULT load_or_create(const D3D12_COMPUTE_PIPELINE_STATE_DESC* d, uint64_t key, const char* site, void** out, bool& hit) {
        return go(key, site, out, hit, [&](ID3D12PipelineLibrary* l, const wchar_t* n, void** o) { return l->LoadComputePipeline(n, d, __uuidof(ID3D12PipelineState), o); },
                  [&](void** o) { return dev_->CreateComputePipelineState(d, __uuidof(ID3D12PipelineState), o); });
    }
    // Writes the library when something was stored since the last write (atomic temp + rename; failures are ignored).
    void save() { std::lock_guard<std::mutex> g(m_); save_locked(); }
    ID3D12Device* device() const { return dev_; }

private:
    static uint64_t Hasher_of(const std::string& s) { Hasher h; h.bytes(s.data(), s.size()); return h.h; }
    static std::string hex(uint64_t v) { char b[20]; std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v)); return b; }
    static std::string adapter_key(ID3D12Device* dev) {
        std::string k = "unknown";
        IDXGIFactory4* f = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&f))) && f) {
            IDXGIAdapter1* a = nullptr;
            if (SUCCEEDED(f->EnumAdapterByLuid(dev->GetAdapterLuid(), __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a))) && a) {
                DXGI_ADAPTER_DESC1 ad{};
                LARGE_INTEGER umd{};
                a->GetDesc1(&ad);
                if (FAILED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) umd.QuadPart = 0;
                char b[96];
                std::snprintf(b, sizeof b, "%04x_%04x_%02x_%016llx", ad.VendorId, ad.DeviceId, ad.Revision, static_cast<unsigned long long>(umd.QuadPart));
                k = b;
                a->Release();
            }
            f->Release();
        }
        return k;
    }
    // A new build's library starts as a copy of the newest library another build left for this adapter, instead of empty
    // (which made every update compile all pipelines again: about 30 s of start-up and first-scene work). Entries are named
    // by a hash of the whole pipeline description (shader bytecode and every state) and the driver compares the description
    // on each load, so pipelines the new build did not change load at once, changed ones miss and are compiled and stored
    // as before. What the driver does not compare are its numbers of the static samplers: open() checks those with a probe
    // (pso_samplers.h) and refuses the whole file. Copied under a temporary name, then renamed: never half a file.
    void seed_from_other_build(const std::string& dir) {
        const std::wstring mine_w = gdl::shader_cache_wide(file_), wdir = gdl::shader_cache_wide(dir);
        if (mine_w.empty() || wdir.empty() || GetFileAttributesW(mine_w.c_str()) != INVALID_FILE_ATTRIBUTES) return;
        const std::string mine = file_.substr(dir.size() + 1);
        const std::string prefix = mine.substr(0, mine.rfind('_') + 1);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((wdir + L"\\" + gdl::shader_cache_wide(prefix) + L"*.bin").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        std::wstring best;
        uint64_t best_t = 0;
        do {
            const uint64_t t = (uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
            const uint64_t size = (uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            if (size != 0 && size <= (uint64_t(512) << 20) && t >= best_t) { best_t = t; best = fd.cFileName; }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        if (best.empty()) return;
        const std::wstring tmp = mine_w + L".seed" + std::to_wstring(GetCurrentProcessId());
        if (CopyFileW((wdir + L"\\" + best).c_str(), tmp.c_str(), FALSE) && !MoveFileExW(tmp.c_str(), mine_w.c_str(), 0)) DeleteFileW(tmp.c_str());
    }
    // other builds' files of this adapter that have not been written for a day: the executables that made them are gone
    void prune_old(const std::string& dir) {
        const std::string mine = file_.substr(dir.size() + 1);
        const std::string prefix = mine.substr(0, mine.rfind('_') + 1);
        WIN32_FIND_DATAW fd;
        const std::wstring w = gdl::shader_cache_wide(dir) + L"\\" + gdl::shader_cache_wide(prefix) + L"*.bin";
        HANDLE h = FindFirstFileW(w.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const uint64_t n = (uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime;
        do {
            const uint64_t t = (uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
            std::string name;
            for (const wchar_t* c = fd.cFileName; *c; ++c) name.push_back(static_cast<char>(*c));
            if (name != mine && n > t && n - t > 864000000000ull) DeleteFileW((gdl::shader_cache_wide(dir) + L"\\" + fd.cFileName).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // The name of a pipeline does not cover its root signature (the API cannot read one back), and the same shaders are used
    // with several: the static samplers of the scene follow the anisotropic filtering option (1 to 16, and without mip levels:
    // six kinds), the sky's tables its cloud resolution. Such twins get numbered names: with one name for all of them only the
    // first kind could ever be stored, and after a change of the option no start found its scene pipelines here (1301 of 1413
    // were left to the driver's own cache, or compiled again without one).
    static constexpr unsigned kTwins = 8;
    static void pipeline_name(wchar_t (&out)[32], uint64_t key, unsigned twin) {
        if (twin == 0) std::swprintf(out, 32, L"p%016llx", static_cast<unsigned long long>(key));
        else std::swprintf(out, 32, L"p%016llx_%u", static_cast<unsigned long long>(key), twin);
    }
    // the driver compares the whole description, root signature included, so a twin's pipeline is never returned
    template <class Load>
    static HRESULT load_any(ID3D12PipelineLibrary* lib, uint64_t key, void** out, Load& load) {
        HRESULT hr = E_INVALIDARG;
        for (unsigned twin = 0; twin < kTwins && hr == E_INVALIDARG; ++twin) {     // E_INVALIDARG: no such name, or another description
            wchar_t name[32];
            pipeline_name(name, key, twin);
            hr = load(lib, name, out);
            if (SUCCEEDED(hr) && *out) return hr;
            *out = nullptr;
        }
        return hr;
    }
    template <class Load, class Make>
    HRESULT go(uint64_t key, const char* site, void** out, bool& hit, Load load, Make make) {
        hit = false;
        // one slot per thread, handed out in turn: the threads of one parallel_for pool (12 at most) get slots of their own, where
        // a hash of the thread id put several on one lock (the large ray-query pipelines take ~40 ms each to load)
        static std::atomic<unsigned> next_slot{0};
        thread_local const unsigned slot = next_slot.fetch_add(1, std::memory_order_relaxed);
        const unsigned reader = slot % (kReaders + 1);
        if (reader > 0) {         // a read-only object over the saved blob: created lazily per thread, its own lock, so threads load in parallel
            const ReaderSource* src = reader_src_.load(std::memory_order_acquire);
            if (src) {
                std::lock_guard<std::mutex> g(rm_[reader - 1]);
                if (rd_gen_[reader - 1] != src->gen) {
                    rd_[reader - 1] = nullptr;
                    rd_tried_[reader - 1] = false;
                    rd_gen_[reader - 1] = src->gen;
                }
                if (!rd_[reader - 1] && !rd_tried_[reader - 1]) {
                    rd_tried_[reader - 1] = true;
                    if (FAILED(src->dev1->CreatePipelineLibrary(src->data, src->size, __uuidof(ID3D12PipelineLibrary), reinterpret_cast<void**>(&rd_[reader - 1]))))
                        rd_[reader - 1] = nullptr;
                }
                if (rd_[reader - 1]) {
                    const HRESULT hr = load_any(rd_[reader - 1], key, out, load);
                    if (SUCCEEDED(hr) && *out) { hit = true; counters().lib_hits.fetch_add(1, std::memory_order_relaxed); return hr; }
                    *out = nullptr;
                }
            }
        }
        {
            const auto w0 = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> g(m_);
            counters().lock_wait_us.fetch_add(static_cast<uint64_t>(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - w0).count()), std::memory_order_relaxed);
            if (lib_) {
                const HRESULT hr = load_any(lib_, key, out, load);
                if (SUCCEEDED(hr) && *out) { hit = true; counters().lib_hits.fetch_add(1, std::memory_order_relaxed); return hr; }
                *out = nullptr;
                if (hr == D3D12_ERROR_DRIVER_VERSION_MISMATCH || hr == D3D12_ERROR_ADAPTER_NOT_FOUND) reset_locked();   // the blob is for another driver
            }
        }
        counters().lib_misses.fetch_add(1, std::memory_order_relaxed);
        const HRESULT hr = make(out);              // outside the lock: misses compile in parallel
        if (SUCCEEDED(hr) && *out) {
            std::lock_guard<std::mutex> g(m_);
            if (lib_) {
                ID3D12PipelineState* ps = static_cast<ID3D12PipelineState*>(*out);
                bool stored = false;
                for (unsigned twin = 0; twin < kTwins && !stored; ++twin) {
                    wchar_t name[32];
                    pipeline_name(name, key, twin);
                    if (SUCCEEDED(lib_->StorePipeline(name, ps))) { stored = dirty_ = true; break; }
                    void* same = nullptr;             // the name is taken: by this very pipeline (another thread was first), or by a twin
                    if (SUCCEEDED(load(lib_, name, &same)) && same) { static_cast<ID3D12PipelineState*>(same)->Release(); stored = true; }
                }
                if (!stored && log_on()) std::fprintf(stderr, "SCENE PSO not stored: %s key=%016llx\n", short_site(site), static_cast<unsigned long long>(key));
            }
        }
        return hr;
    }
    void drop_readers() {   // (only called with m_ held, before any pipeline is stored in the new library)
        reader_src_.store(nullptr, std::memory_order_release);
        for (unsigned i = 0; i < kReaders; ++i) {
            std::lock_guard<std::mutex> g(rm_[i]);
            rd_[i] = nullptr;
            rd_tried_[i] = false;
            rd_gen_[i] = 0;
        }
    }
    void reset_locked() {   // a library that cannot serve this driver: start an empty one (the old object and its blob stay alive, pipelines may reference them)
        lib_ = nullptr;
        drop_readers();
        if (dev1_ && SUCCEEDED(dev1_->CreatePipelineLibrary(nullptr, 0, __uuidof(ID3D12PipelineLibrary), reinterpret_cast<void**>(&lib_)))) dirty_ = true;
        else lib_ = nullptr;
        on_.store(lib_ != nullptr);
    }
    void save_locked() {
        if (!lib_ || !dirty_ || file_.empty()) return;
        const SIZE_T n = lib_->GetSerializedSize();
        if (n == 0) return;
        std::vector<uint8_t> buf(n);
        if (SUCCEEDED(lib_->Serialize(buf.data(), n)) && gdl::shader_cache_store(file_, buf.data(), n)) dirty_ = false;
    }
    void close_locked() {   // objects are kept (pipelines of a replaced device may still reference them); only the state is dropped
        lib_ = nullptr; on_.store(false); drop_readers(); dev1_ = nullptr; dev_ = nullptr; dirty_ = false; file_.clear();
    }
    std::mutex m_;
    ID3D12Device* dev_ = nullptr;
    ID3D12Device1* dev1_ = nullptr;
    ID3D12PipelineLibrary* lib_ = nullptr;
    struct ReaderSource {
        ID3D12Device1* dev1 = nullptr;
        const void* data = nullptr;
        size_t size = 0;
        uint64_t gen = 0;
    };
    static constexpr unsigned kReaders = 11;     // + the main object = the 12 threads parallel_for uses at most
    ID3D12PipelineLibrary* rd_[kReaders] = {};
    uint64_t rd_gen_[kReaders] = {};
    bool rd_tried_[kReaders] = {};
    std::mutex rm_[kReaders];
    uint64_t reader_gen_ = 0;
    std::atomic<const ReaderSource*> reader_src_{nullptr};
    std::vector<std::unique_ptr<ReaderSource>> reader_sources_;
    std::vector<std::unique_ptr<std::string>> blobs_;     // the memory a library was created from (kept alive for the process lifetime)
    std::string file_;
    bool dirty_ = false;
    std::atomic<bool> on_{false};
};
inline Library& library() { static Library* l = new Library; return *l; }    // never destroyed: pipelines may outlive static destruction

inline HRESULT create_graphics(ID3D12Device* dev, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d, const char* site, void** out, uint64_t key = 0) {
    const auto t0 = std::chrono::steady_clock::now();
    bool hit = false;
    const uint64_t k = key ? key : hash_desc(*d, site);
    counters().hash_us.fetch_add(static_cast<uint64_t>(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count()), std::memory_order_relaxed);
    HRESULT hr;
    Library& lib = library();
    if (lib.active() && lib.device() == dev) hr = lib.load_or_create(d, k, site, out, hit);
    else hr = dev->CreateGraphicsPipelineState(d, __uuidof(ID3D12PipelineState), out);
    note(site, k, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), hit);
    return hr;
}
inline HRESULT create_compute(ID3D12Device* dev, const D3D12_COMPUTE_PIPELINE_STATE_DESC* d, const char* site, void** out) {
    const auto t0 = std::chrono::steady_clock::now();
    bool hit = false;
    const uint64_t k = hash_desc(*d, site);
    HRESULT hr;
    Library& lib = library();
    if (lib.active() && lib.device() == dev) hr = lib.load_or_create(d, k, site, out, hit);
    else hr = dev->CreateComputePipelineState(d, __uuidof(ID3D12PipelineState), out);
    note(site, k, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), hit);
    return hr;
}

// Windows threads start at normal priority whatever their creator runs at. Pool workers call this with the priority of the thread
// that started the pool, so a builder that lowered itself (the select-screen renderer, background builds) does not put a dozen
// normal-priority compile and pipeline threads beside the simulation thread. Capped at normal: a raised caller (the presenter
// thread runs above normal and builds the D3D12 backend) must not lift a dozen workers to the simulation thread's priority.
inline int caller_thread_priority() {
    const int prio = GetThreadPriority(GetCurrentThread());
    return prio == THREAD_PRIORITY_ERROR_RETURN ? prio : std::min(prio, static_cast<int>(THREAD_PRIORITY_NORMAL));
}
inline void inherit_thread_priority(int prio) {
    if (prio != THREAD_PRIORITY_ERROR_RETURN && prio != GetThreadPriority(GetCurrentThread())) SetThreadPriority(GetCurrentThread(), prio);
}

// fn(i) for i in [0, n) on a pool of threads (the calling thread works too); the first exception is rethrown after all joined.
// The workers run at the caller's priority. GDL_SCENE_PSO_SERIAL=1 runs them one after the other on the calling thread (comparison runs).
template <class F>
void parallel_for(size_t n, F&& fn) {
    if (n == 0) return;
    static const bool serial = [] { const char* e = std::getenv("GDL_SCENE_PSO_SERIAL"); return e && std::atoi(e) != 0; }();
    const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    const size_t threads = serial ? 1 : std::min<size_t>(n, std::clamp(hw / 2u, 2u, 12u));
    std::atomic<size_t> next{0};
    std::exception_ptr first;
    std::mutex em;
    const auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < n;) {
            try { fn(i); } catch (...) { std::lock_guard<std::mutex> g(em); if (!first) first = std::current_exception(); }
        }
    };
    const int prio = caller_thread_priority();
    std::vector<std::thread> pool;
    for (size_t t = 1; t < threads; ++t) pool.emplace_back([&work, prio] { inherit_thread_priority(prio); work(); });
    work();
    for (std::thread& t : pool) t.join();
    if (first) std::rethrow_exception(first);
}

// A set of pipelines made side by side (the ray-traced lighting, its ReSTIR passes, the volume and the living fog collect theirs
// here: runtime/gpu/rt). Each job creates one pipeline into its own slot. When one throws, the on_fail steps clear the "made"
// markers of the sets in the batch, so a later call repeats the set instead of using half of it; the exception is rethrown.
struct Batch {
    std::vector<std::function<void()>> jobs, undo;
    void add(std::function<void()> f) { jobs.push_back(std::move(f)); }
    void on_fail(std::function<void()> f) { undo.push_back(std::move(f)); }
    void run() {
        if (jobs.empty()) return;
        try { parallel_for(jobs.size(), [&](size_t i) { jobs[i](); }); }
        catch (...) { for (auto& u : undo) u(); jobs.clear(); undo.clear(); throw; }
        jobs.clear(); undo.clear();
    }
};

// GDL_INIT_TIMING=1: wall time of each construction stage on stderr.
struct StageTimer {
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(), last = t0;
    bool on = [] { const char* e = std::getenv("GDL_INIT_TIMING"); return e && std::atoi(e) != 0; }() || log_on();
    void stage(const char* what) {
        if (!on) return;
        const auto n = std::chrono::steady_clock::now();
        std::fprintf(stderr, "SCENE INIT %-14s %8.1f ms (at %8.1f ms)\n", what, std::chrono::duration<double, std::milli>(n - last).count(), std::chrono::duration<double, std::milli>(n - t0).count());
        last = n;
    }
};

}  // namespace gdl::pso
