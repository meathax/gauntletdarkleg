// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// The detail file of a fitted hero, <colour>.gdd beside its pack (docs/hero_detail.md, "The dress"): what the skin of the pack
// is made of, which of its triangles are still drawn, and new geometry (hair and fur cards, trims, whole bodies) that hangs
// on the pack's vertices. The solver knows nothing of it. A compute pass places the new vertices after the pack's own.
#include "hero_carry.h"
#include "hero_support.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace gdl::hero {
struct DressLook {                 // vertex stream 2
    int16_t rest[3];               // bind pose / 8 units
    uint16_t extra;                // cards: root to tip
    uint8_t material, open, edge, grime;
    uint8_t tint[3], gloss;
};
static_assert(sizeof(DressLook) == 16);
struct DressBind {
    uint32_t cage[4];
    uint8_t weight[4];
    float offset[3];
    int16_t normal[4], anchor[4];  // anchor w: flutter
    float uv[2];
    uint32_t reserved[2];
};
static_assert(sizeof(DressBind) == 64);
// A point of a figure of its own (header flag 1): it follows joints (nodes below 40) and particles (from 40 on), not the pack.
struct DressFigure {
    float place[3];                // in the figure's own pose
    int16_t normal[2];             // on an octahedron
    float middle[3];               // it turns about this
    uint16_t uv[2], node[4];
    uint8_t weight[4];
    uint32_t reserved;             // file padding, ignored
};
static_assert(sizeof(DressFigure) == 48);
struct DressPart {
    enum : uint8_t { kNone = 3, kFile = 4, kStrands = 5 };       // texture past the pack's maps
    enum : uint8_t { kCutout = 1, kHeld = 2, kCards = 4 };       // flags
    uint32_t first, count;
    uint8_t stream, texture, flags, shade;
    uint32_t reserved[5];
};
static_assert(sizeof(DressPart) == 32);

// A texture in the files of the heroes: "GDLGTEX1" (one picture) or "GDLGTEX2" (an array), see docs/hero_detail.md.
struct HeroTexture {
    uint32_t width = 0, height = 0, mips = 0, format = 0, layers = 1;
    std::vector<uint8_t> texels;                                 // layer after layer, each with all its mips, the largest first

    static uint32_t block(uint32_t format) { return format == DXGI_FORMAT_BC7_UNORM || format == DXGI_FORMAT_BC5_UNORM ? 4u : 1u; }
    static uint64_t row_bytes(uint32_t format, uint32_t w) { return block(format) == 4 ? uint64_t(std::max(1u, (w + 3) / 4)) * 16 : uint64_t(w) * 8; }
    static uint64_t rows(uint32_t format, uint32_t h) { return block(format) == 4 ? std::max(1u, (h + 3) / 4) : h; }
    bool parse(const uint8_t* d, size_t n) {
        uint32_t h[8]{};
        if (n < 24) return false;
        const bool one = !std::memcmp(d, "GDLGTEX1", 8);
        const size_t head = one ? 24 : 40;
        if ((!one && std::memcmp(d, "GDLGTEX2", 8)) || n < head) return false;
        std::memcpy(h, d + 8, head - 8);
        width = h[0]; height = h[1]; mips = h[2]; format = h[3]; layers = one ? 1 : h[4];
        if (format != DXGI_FORMAT_BC7_UNORM && format != DXGI_FORMAT_BC5_UNORM && format != DXGI_FORMAT_R16G16B16A16_FLOAT) return false;
        if (!width || !height || width > 8192 || height > 8192 || !mips || mips > 14 || !layers || layers > 64) return false;
        if (block(format) == 4 && ((width | height) & 3)) return false;
        uint64_t need = 0;
        for (uint32_t m = 0; m < mips; ++m) need += row_bytes(format, std::max(1u, width >> m)) * rows(format, std::max(1u, height >> m));
        need *= layers;
        if (n - head < need) return false;
        texels.assign(d + head, d + head + need);
        return true;
    }
};

inline bool read_bytes(const std::filesystem::path& file, std::vector<uint8_t>& out) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto n = in.tellg();
    if (n <= 0) return false;
    out.resize(size_t(n));
    in.seekg(0);
    return bool(in.read(reinterpret_cast<char*>(out.data()), n));
}

struct Dress {
    std::vector<DressPart> parts;
    std::vector<DressLook> cage_look, look;
    std::vector<uint32_t> kept, index;
    std::vector<DressBind> bind;
    std::vector<DressFigure> figure;           // instead of `bind`
    DrapeData drape;                           // its movers
    bool own = false;
    uint32_t tip_joint = ~0u, fuse_joint = ~0u;  // of a figure of its own: what carries the light of its staff and of its bomb
    float tip[3] = {}, fuse[3] = {};           // and where, in the figure's own pose
    std::vector<HeroTexture> maps;             // none, or albedo, normal, surface

    // `vertices`, `indices`: of the pack it was made for.
    bool read(const std::filesystem::path& file, size_t vertices, size_t indices) {
        std::vector<uint8_t> d;
        if (!read_bytes(file, d)) return false;
        uint32_t h[14];
        if (d.size() < 64 || std::memcmp(d.data(), "GDLDRES1", 8)) return damaged(file);
        std::memcpy(h, d.data() + 8, sizeof h);
        if (h[0] != vertices || h[1] != indices) {
            std::fprintf(stderr, "scene renderer: %s belongs to another model\n", file.string().c_str());
            return false;
        }
        if (h[2] > 1u << 20 || h[3] > 1u << 23 || h[4] > indices || !h[5] || h[5] > 64 || (h[6] != 0 && h[6] != 3) || h[3] % 3 || h[4] % 3 || h[7] > 1) return damaged(file);
        own = h[7] == 1;
        if (own && h[8]) {                                          // where its light sits: tip of the staff, fuse of the bomb
            int16_t at[6];
            std::memcpy(at, h + 9, sizeof at);
            tip_joint = (h[8] & 255u) - 1u;
            fuse_joint = (h[8] >> 8 & 255u) - 1u;
            for (int k = 0; k < 3; ++k) { tip[k] = at[k] / 2048.f; fuse[k] = at[3 + k] / 2048.f; }
        }
        size_t at = 64;
        const auto take = [&](auto& out, size_t n) {
            using T = typename std::remove_reference_t<decltype(out)>::value_type;
            if ((d.size() - at) / sizeof(T) < n) return false;
            out.resize(n);
            if (n) std::memcpy(out.data(), d.data() + at, n * sizeof(T));
            at += n * sizeof(T);
            return true;
        };
        if (!take(parts, h[5]) || !take(cage_look, vertices) || !take(kept, h[4]) || (own ? !take(figure, h[2]) : !take(bind, h[2])) || !take(look, h[2]) || !take(index, h[3])) return damaged(file);
        for (uint32_t k = 0; k < h[6]; ++k) {
            uint32_t n = 0;
            if (d.size() - at < 4) return damaged(file);
            std::memcpy(&n, d.data() + at, 4);
            at += 4;
            maps.emplace_back();
            if (d.size() - at < n || !maps.back().parse(d.data() + at, n) || maps.back().layers != 1) return damaged(file);
            at += n;
        }
        if (own) {
            uint32_t n[5];
            float more[7];
            if (d.size() - at < sizeof(float) * 480 + sizeof n + sizeof more) return damaged(file);
            for (auto& m : drape.back) {
                float r[3][4];
                std::memcpy(r, d.data() + at, sizeof r);
                at += sizeof r;
                for (int c = 0; c < 4; ++c) for (int k = 0; k < 3; ++k) m[3 * c + k] = r[k][c];
            }
            std::memcpy(n, d.data() + at, sizeof n);
            std::memcpy(more, d.data() + at + sizeof n, sizeof more);
            at += sizeof n + sizeof more;
            drape.gravity = more[0];
            drape.carrier = n[4];
            drape.hips = {more[1], more[2], more[3]};
            if (!(more[0] >= 0 && more[0] < 200) || n[4] >= ensemble::joints || !take(drape.particles, n[0]) || !take(drape.links, n[1]) || !take(drape.folds, n[2]) || !take(drape.capsules, n[3]) || !drape.valid()) return damaged(file);
            drape.prepare_panels();
            for (const DressFigure& f : figure)
                for (int k = 0; k < 4; ++k)
                    if (f.weight[k] && f.node[k] >= ensemble::joints + drape.particles.size()) return damaged(file);
        }
        for (const DressPart& p : parts) {
            const size_t n = p.stream ? index.size() : kept.size();
            if (p.stream > 1 || p.count % 3 || p.first > n || p.count > n - p.first || p.texture > DressPart::kStrands ||
                (p.texture == DressPart::kFile && maps.empty())) return damaged(file);
        }
        for (uint32_t i : kept) if (i >= vertices) return damaged(file);
        for (uint32_t i : index) if (i >= look.size()) return damaged(file);
        for (const DressBind& b : bind) for (uint32_t c : b.cage) if (c >= vertices) return damaged(file);
        return true;
    }
private:
    static bool damaged(const std::filesystem::path& file) {
        std::fprintf(stderr, "scene renderer: %s is damaged\n", file.string().c_str());
        return false;
    }
};

struct DressConstants {
    float bone[ensemble::joints * 3][4];       // bind pose to the picture, for the turn of the offsets
    uint32_t count, spell;
    float clock, wind;                         // seconds, strength of the flutter
    float gust[3], unit;                       // direction in the world; size of a unit there
    float ground, contactDepth, lift; uint32_t held;
};

// Writes the new vertices (scene_renderer.cpp Vertex, 44 bytes) from DressBind, CarryFixed and the pack's finished vertices.
class HeroDressGpu {
public:
    static constexpr uint32_t kCbStride = 4096;
    static_assert(sizeof(DressConstants) <= kCbStride);
    static_assert(ensemble::joints == 40);

    HeroDressGpu(ID3D12Device* device, const std::string& cache_dir) {
        D3D12_ROOT_PARAMETER p[5]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        for (UINT k = 1; k < 4; ++k) { p[k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[k].Descriptor.ShaderRegister = k - 1; }
        p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 5; rd.pParameters = p;
        ID3DBlob *blob = nullptr, *error = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
        if (error) error->Release();
        if (SUCCEEDED(hr)) hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        if (blob) blob->Release();
        if (FAILED(hr)) return;
        for (int k = 0; k < 2; ++k) {
            ID3DBlob* code = compile(cache_dir, k ? "CSFigure" : "CSDress");
            if (!code) return;
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature = root_;
            d.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            if (FAILED(gdl::pso::create_compute(device, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&state_[k])))) state_[k] = nullptr;
            code->Release();
        }
    }
    ~HeroDressGpu() { for (auto* s : state_) if (s) s->Release(); if (root_) root_->Release(); }
    HeroDressGpu(const HeroDressGpu&) = delete;
    HeroDressGpu& operator=(const HeroDressGpu&) = delete;
    bool ok() const { return state_[0] && state_[1]; }

    // `cage`: the pack's vertices of this picture, readable by compute shaders; `out` is in the UAV state.
    // For a figure of its own `bind` holds DressFigure and `fixed` its movers (Mover); `cage` is not read.
    void run(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS cb, D3D12_GPU_VIRTUAL_ADDRESS bind, D3D12_GPU_VIRTUAL_ADDRESS fixed,
             D3D12_GPU_VIRTUAL_ADDRESS cage, D3D12_GPU_VIRTUAL_ADDRESS out, uint32_t count, bool own) const {
        cmd->SetComputeRootSignature(root_);
        cmd->SetPipelineState(state_[own]);
        cmd->SetComputeRootConstantBufferView(0, cb);
        cmd->SetComputeRootShaderResourceView(1, bind);
        cmd->SetComputeRootShaderResourceView(2, fixed);
        cmd->SetComputeRootShaderResourceView(3, cage);
        cmd->SetComputeRootUnorderedAccessView(4, out);
        cmd->Dispatch((count + 63u) / 64u, 1, 1);
    }
private:
    static constexpr const char* kShader = R"hlsl(
cbuffer Dress : register(b0) {
    float4 bone[120];
    uint count, spell; float clock, wind;
    float3 gust; float unit;
    float ground, contactDepth, lift; uint held;
};
ByteAddressBuffer binds : register(t0);
ByteAddressBuffer model : register(t1);
ByteAddressBuffer cage : register(t2);
RWByteAddressBuffer result : register(u0);
float2 snorm2(uint v) { return float2(int2(int(v << 16) >> 16, int(v) >> 16)) / 32767.0; }
float3 spin(uint b, float3 v) { b *= 3u; return float3(dot(bone[b].xyz, v), dot(bone[b + 1u].xyz, v), dot(bone[b + 2u].xyz, v)); }
[numthreads(64, 1, 1)]
void CSDress(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= count) return;
    const uint4 c = binds.Load4(i * 64u), h = binds.Load4(i * 64u + 16u), k = binds.Load4(i * 64u + 32u);
    const uint2 uv = binds.Load2(i * 64u + 48u);
    const float4 w = float4((h.xxxx >> uint4(0, 8, 16, 24)) & 255u) / 255.0;
    const float3 offset = asfloat(h.yzw), normal = float3(snorm2(k.x), snorm2(k.y).x), anchor = float3(snorm2(k.z), snorm2(k.w).x);
    const float loose = snorm2(k.w).y;
    float3 p = 0.0, n = 0.0, t = 0.0, o = 0.0, a = 0.0;
    [unroll] for (uint s = 0u; s < 4u; ++s) {
        if (w[s] <= 0.0) continue;
        p += asfloat(cage.Load3(c[s] * 44u)) * w[s];
        n += asfloat(cage.Load3(c[s] * 44u + 28u)) * w[s];
        // the bones of this cage vertex turn the offset
        const uint3 f = model.Load3(c[s] * 32u);
        const uint4 j = (f.xxxx >> uint4(0, 8, 16, 24)) & 255u;
        const float3 r = float3(f.y & 65535u, f.y >> 16, f.z & 65535u) / 65535.0;
        const float4 b = float4(1.0 - r.x - r.y - r.z, r) * w[s];
        [unroll] for (uint q = 0u; q < 4u; ++q) if (b[q] > 0.001) { t += spin(j[q], normal) * b[q]; o += spin(j[q], offset) * b[q]; a += spin(j[q], anchor) * b[q]; }
    }
    // cloth and hair turn by themselves: from where the bones have the surface to where it is
    const float size = length(offset);
    float3 from = normalize(a + 1e-9), to = normalize(n + 1e-9);
    const float d = dot(from, to);
    if (d > -0.98 && d < 0.99999) {
        const float3 x = cross(from, to);
        const float e = 1.0 / (1.0 + d);
        t = t * d + cross(x, t) + x * (dot(x, t) * e);
        o = o * d + cross(x, o) + x * (dot(x, o) * e);
    }
    p += o;
    if (loose > 0.0 && wind > 0.0) {
        // Loose ends flutter: neighbours nearly together, everything stronger in a gust.
        const float g = dot(p, float3(3.1, 1.7, 2.3) / max(unit, 1e-6));
        const float2 wave = float2(sin(clock * 5.3 + g) + 0.5 * sin(clock * 11.7 + g * 2.3), sin(clock * 4.1 - g * 1.3) + 0.4 * sin(clock * 9.1 + g * 1.9));
        const float3 side = normalize(cross(gust + float3(1e-4, 0.0, 0.0), float3(0.0, 1.0, 0.0)) + 1e-6);
        p += (gust * (0.6 + 0.4 * wave.x) + side * (wave.y * 0.55) + float3(0.0, wave.x * 0.25, 0.0)) * (loose * loose * wind * unit);
    }
    const uint at = i * 44u;
    n = normalize(t + 1e-9);
    result.Store4(at, uint4(asuint(p), uv.x));
    result.Store4(at + 16u, uint4(uv.y, 0u, 0u, asuint(n.x)));
    result.Store3(at + 32u, uint3(asuint(n.yz), 0u));
}
// Dwarf loose-surface contacts. The CPU seats the rigid weapon first.
// Resolve only the residual skin/cloth overlap after simulation, using the
// same direction for a whole patch so adjacent points don't split around
// the shaft. Keep in sync with the native replay in dwf_contact.py.
float3 rotateDress(float4 q, float3 v) {
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}
float3 dressOrigin(uint off) {
    return asfloat(uint3(model.Load(off+12u),model.Load(off+28u),model.Load(off+44u)));
}
float3 fromHaft(float3 p) {
    float z = clamp(p.z,-.11,1.12);
    return p - float3(1.291-.128*z,1.32+.017*z,z);
}
float3 seatDwarf(float3 p, uint j, float bindY) {
    float weight = j == 27u ? smoothstep(1.45,1.53,bindY) : 1.0;
    if (j == 27u && weight > 0.0) j = 25u;
    if (j != 10u && j != 25u && j != 30u && j < 40u) return p;
    const uint off = 33u * 64u;
    float4 tool = asfloat(model.Load4(off+48u));
    float4 inv = float4(-tool.xyz,tool.w);
    float3 origin = dressOrigin(off);
    float3 local = rotateDress(inv,(p-origin)/unit);
    float3 d = fromHaft(local), delta = 0.0;
    bool skirt = j >= 40u && j < 256u;
    bool cuff = j == 25u;
    float reach = cuff ? .51 : (skirt ? .46 : .39);
    if (dot(d,d) < reach*reach) {
        // Rows 40..255 are the skirt. The beard starts at 256.
        uint joint = j >= 256u ? 31u : (j >= 40u ? 30u : j);
        float3 hint = joint == 25u ? float3(1.23,1.76,.15) :
                      joint == 10u ? float3(-1.23,1.76,.15) :
                      joint == 31u ? float3(0,2.53,.64) :
                      skirt ? float3(.35,1.21,.705) : float3(0,1.46,.05);
        float3 centre = rotateDress(asfloat(model.Load4(joint*64u+48u)),hint)
                      + (dressOrigin(joint*64u)-origin)/unit;
        float3 side = fromHaft(rotateDress(inv,centre));
        side /= max(length(side),1e-7);
        float t = 1.0-smoothstep(cuff ? .28 : (skirt ? .23 : .21),reach,length(d));
        float radius = cuff ? .236 : (skirt ? .24 : .226);
        float cap = cuff ? .32 : (skirt ? .285 : .225);
        delta = side * (clamp(radius-dot(d,side),0.0,cap)*t);
    }
    float3 q = local + delta;
    float3 gap = q - clamp(q,float3(.82,.99,1.21),float3(1.36,1.71,2.01));
    delta += gap * (max(0.0,.17-length(gap))/max(length(gap),1e-7));
    return p + rotateDress(tool,delta)*(unit*weight);
}
// A figure of its own: `binds` holds DressFigure, `model` its movers. The middle goes with the movers, the rest turns about it.
[numthreads(64, 1, 1)]
void CSFigure(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= count) return;
    const uint4 a = binds.Load4(i * 48u), b = binds.Load4(i * 48u + 16u);
    const uint4 c = binds.Load4(i * 48u + 32u);
    const float2 f = snorm2(a.w);
    float3 n = float3(f, 1.0 - abs(f.x) - abs(f.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(f.yx)) * float2(f.x >= 0.0 ? 1.0 : -1.0, f.y >= 0.0 ? 1.0 : -1.0);
    n = normalize(n);
    const float4 middle = float4(asfloat(b.xyz), 1.0);
    const uint4 node = uint4(c.x & 65535u, c.x >> 16, c.y & 65535u, c.y >> 16);
    const float4 w = float4((c.zzzz >> uint4(0, 8, 16, 24)) & 255u) / 255.0;
    float3 p = 0.0;
    float4 q = 0.0;
    const float4 first = asfloat(model.Load4(node.x * 64u + 48u));
    [unroll] for (uint s = 0u; s < 4u; ++s) {
        if (w[s] <= 0.0) continue;
        const uint at = node[s] * 64u;
        p += w[s] * float3(dot(asfloat(model.Load4(at)), middle), dot(asfloat(model.Load4(at + 16u)), middle), dot(asfloat(model.Load4(at + 32u)), middle));
        const float4 t = asfloat(model.Load4(at + 48u));
        q += w[s] * (dot(t, first) < 0.0 ? -t : t);
    }
    q = normalize(q + 1e-12);
    float3 o = (asfloat(a.xyz) - middle.xyz) * unit;
    o += 2.0 * cross(q.xyz, cross(q.xyz, o) + q.w * o);
    n += 2.0 * cross(q.xyz, cross(q.xyz, n) + q.w * n);
    p += o;
    // Only the third-person Dwarf uses held joint 33.
    if (held == 33u && unit > 0.0) p = seatDwarf(p, node.x, asfloat(a.y));
    // A common lift preserves the silhouette and the grip. Ease the last
    // thickness of soft geometry into the floor after skinning. Never
    // flatten the striking end of a weapon or a planted staff.
    p.y += lift;
    if (contactDepth > 0.0 && node.x != held) {
        const float h = p.y - ground;
        if (h < contactDepth)
            p.y = ground + contactDepth * contactDepth / (2.0 * contactDepth - h);
    }
    const uint at = i * 44u;
    result.Store4(at, uint4(asuint(p), asuint(float(b.w & 65535u) / 65535.0)));
    result.Store4(at + 16u, uint4(asuint(float(b.w >> 16) / 65535.0), 0u, 0u, asuint(n.x)));
    result.Store3(at + 32u, uint3(asuint(n.yz), 0u));
}
)hlsl";
    static ID3DBlob* compile(const std::string& cache_dir, const char* entry) {
        std::string cache;
        if (!cache_dir.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (const char* p = kShader; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char name[64];
            std::snprintf(name, sizeof name, "/hero_%s_%016llx.cso", entry, static_cast<unsigned long long>(h));
            cache = cache_dir + name;
            std::string bytes;
            ID3DBlob* blob = nullptr;
            if (gdl::shader_cache_read(cache, bytes) && gdl::shader_cache_valid_dxbc(bytes) && SUCCEEDED(D3DCreateBlob(bytes.size(), &blob))) {
                std::memcpy(blob->GetBufferPointer(), bytes.data(), bytes.size());
                return blob;
            }
        }
        ID3DBlob *code = nullptr, *error = nullptr;
        const HRESULT hr = D3DCompile(kShader, std::strlen(kShader), "hero_dress", nullptr, nullptr, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
        if (FAILED(hr)) {
            std::fprintf(stderr, "hero dress shader %s: %.*s\n", entry, error ? int(error->GetBufferSize()) : 0, error ? static_cast<const char*>(error->GetBufferPointer()) : "");
            code = nullptr;
        }
        if (error) error->Release();
        if (code && !cache.empty()) gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* state_[2] = {};
};
} // namespace gdl::hero
