#pragma once
// special_fx layer L6: element decals (docs/EFFECTS_OVERHAUL_PLAN.md §3 decal column, §5, §6.3; owned by fxlayers_a).
//
// An owned impact / attack effect of weight W2..W4 lays one decal on the floor under it when it is born: scorch (fire),
// frost crystals (ice), glyph ring (arcane), flattened grass (nature), glowing cracks (earth), gouges (steel), acid stain
// (acid, venom), the cartoon BAM star (Jester), an impact chip (the rest) and the element magic rings for magic blasts.
// Size and life come from the weight (small 4 s, medium 6 s, large 10 s); the emissive part cools first, the decal fades
// out over the last 40 % of its life. At most 32 / 64 live decals: past the cap the oldest fade out quickly (no pops).
// Drawn like the gpu_fx projected decals (a box per decal, the surface found from the scene depth), after the opaque
// scene; only upward-facing surfaces take one. Palette colours come from the effect's own art (§2.2).

#include "spfx_api.h"
#include "../scene_pso.h"
#include "spfx_decals_shaders.h"
#include "spfx_particles_util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace gdl::spfx {

namespace fxa {

struct DecalGpu { float c[4], ax[4], ay[4], az[4], col[4], prm[4], gc[4]; };   // HLSL Decal, 112 bytes
static_assert(sizeof(DecalGpu) == 112);
struct DecalCB { float vproj[4], scr[4], tgt[4], tm[4], upv[4]; };

enum DecalCell : uint8_t {
    kScorch = 0, kScorchHot = 1, kFrost = 2, kGlyphRing = 3, kGrass = 4, kCracks = 5, kCracksHot = 6, kGouges = 7,
    kAcidStain = 8, kBam = 9, kChip = 10, kChip2 = 11, kRingFire = 12, kRingElec = 13, kRingLight = 14, kRingAcid = 15
};
// per cell: tint source (0 core, 1 rim, 2 smoke), glow strength, shade strength
struct CellLook { uint8_t tint; float glow, shade; };
inline constexpr CellLook kCellLook[16] = {
    {2, 0.0f, 0.85f}, {2, 1.1f, 0.85f}, {1, 0.45f, 0.55f}, {0, 0.9f, 0.35f}, {1, 0.0f, 0.6f}, {0, 0.9f, 0.8f}, {0, 1.2f, 0.8f}, {0, 0.6f, 0.75f},
    {1, 0.5f, 0.7f}, {1, 0.0f, 0.9f}, {2, 0.0f, 0.75f}, {2, 0.0f, 0.75f}, {0, 0.9f, 0.6f}, {0, 0.9f, 0.4f}, {0, 0.8f, 0.4f}, {0, 0.8f, 0.6f},
};

// Decal kind by recipe name (docs/spfx_recipes.md): the atlas cell names of assets/fx/atlas.json plus "_hot" variants and
// short aliases.
inline int decal_by_name(const char* n) {
    static const struct { const char* name; uint8_t cell; } kNames[] = {
        {"scorch", kScorch}, {"scorch_hot", kScorchHot}, {"frost_crystals", kFrost}, {"frost", kFrost}, {"glyph_ring", kGlyphRing},
        {"flattened_grass", kGrass}, {"grass", kGrass}, {"glowing_cracks", kCracks}, {"cracks", kCracks}, {"glowing_cracks_hot", kCracksHot},
        {"metal_gouges", kGouges}, {"gouges", kGouges}, {"acid_stain", kAcidStain}, {"bam_star", kBam}, {"bam", kBam},
        {"impact_chip", kChip}, {"magic_ring_fire", kRingFire}, {"magic_ring_electric", kRingElec}, {"magic_ring_light", kRingLight},
        {"magic_ring_acid", kRingAcid}};
    for (const auto& k : kNames) if (!std::strcmp(n, k.name)) return k.cell;
    return -1;
}

inline uint8_t decal_cell(const SpfxEmitter& e, uint32_t seed) {
    const bool heavy = e.weight >= kW3;
    if (e.cls == kJester || e.element == Element::kCartoon) return kBam;
    if (e.category == Category::kMagic && heavy) {
        switch (e.element) {
        case Element::kFire: return kRingFire;
        case Element::kElectric: return kRingElec;
        case Element::kLight: return kRingLight;
        case Element::kAcid: case Element::kVenom: return kRingAcid;
        default: break;
        }
    }
    switch (e.element) {
    case Element::kFire: return heavy ? kScorchHot : kScorch;
    case Element::kEarth: return heavy ? kCracksHot : kCracks;
    case Element::kIce: return kFrost;
    case Element::kLight: return kRingLight;
    case Element::kArcane: return kGlyphRing;
    case Element::kNature: return kGrass;
    case Element::kSteel: return kGouges;
    case Element::kAcid: case Element::kVenom: return kAcidStain;
    case Element::kElectric: return kScorch;
    default: return (seed & 1u) ? kChip2 : kChip;
    }
}

class DecalLayer final : public SpfxLayer {
public:
    const char* name() const override { return "decals"; }
    SpfxLayerId id() const override { return kLayerDecals; }
    uint32_t stages() const override { return kStageAfterOpaque; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device;
        dev_->AddRef();
        quality_ = ic.quality;
        cap_ = kCaps[quality_ ? 1 : 0].decals;
        log_ = std::getenv("GDL_SPFX_LOG") ? std::atoi(std::getenv("GDL_SPFX_LOG")) : 0;
        try {
            if (!atlas_.load(dev_, "decals.png", 1024)) { std::fprintf(stderr, "special_fx decals: assets/fx/decals.png not found\n"); release(); return false; }
            D3D12_DESCRIPTOR_RANGE r[2]{};
            r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[0].NumDescriptors = 1; r[0].BaseShaderRegister = 1;
            r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[1].NumDescriptors = 1; r[1].BaseShaderRegister = 2;
            D3D12_ROOT_PARAMETER p[4]{};
            p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
            p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[1].Descriptor.ShaderRegister = 0;
            for (int k = 0; k < 2; ++k) {
                p[2 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                p[2 + k].DescriptorTable.NumDescriptorRanges = 1; p[2 + k].DescriptorTable.pDescriptorRanges = &r[k];
                p[2 + k].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }
            D3D12_STATIC_SAMPLER_DESC s{};
            s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = 0; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            D3D12_ROOT_SIGNATURE_DESC rd{};
            rd.NumParameters = 4; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &s;
            root_ = serialize_root(dev_, rd, "special fx decals root signature");
            const std::string cache = ic.shader_cache_dir ? ic.shader_cache_dir : "";
            ID3DBlob* vs = compile(kSpfxDecalShader, "spfx_decal", "VSDecal", "vs_5_0", ic.msaa, cache);
            ID3DBlob* ps = compile(kSpfxDecalShader, "spfx_decal", "PSDecal", "ps_5_0", ic.msaa, cache);
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
            d.pRootSignature = root_;
            d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
            b.BlendEnable = TRUE;
            b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_SRC1_COLOR;      // glow + dst * mult
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
            b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            d.SampleMask = ~0u;
            d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            d.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT;     // back faces: the camera may be inside a box
            d.RasterizerState.DepthClipEnable = FALSE;
            d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            d.NumRenderTargets = 1;
            d.RTVFormats[0] = ic.colour_format;
            d.SampleDesc.Count = ic.msaa;
            const HRESULT hr = gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_));
            vs->Release(); ps->Release();
            check(hr, "decal pipeline");
            timer_.init(dev_);
        } catch (...) { release(); throw; }
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        float dt = f.dt;
        if (!(dt > 0.0f) && test_dt() > 0.0f) dt = test_dt();
        // game time jumped (level load, restart): the old marks do not belong to this floor (as the magic and turbo layers)
        if (last_gtime_ > -1e8f && (f.game_time < last_gtime_ - 0.5f || f.game_time - last_gtime_ > 2.0f)) { live_.clear(); born_.clear(); }
        last_gtime_ = f.game_time;
        time_ += dt;
        ++frames_;
        // GDL_SPFX_TEST_REBURST=s (stress benches): every s seconds the frame's effects count as newly born again
        static const float reburst = [] { const char* r = std::getenv("GDL_SPFX_TEST_REBURST"); return r ? static_cast<float>(std::atof(r)) : 0.0f; }();
        if (reburst > 0.0f && time_ - rearmed_ >= reburst) { born_.clear(); rearmed_ = time_; }
        const bool test_age = reburst > 0.0f;
        // ---- births: one decal per owned W2+ impact / attack effect, laid when it appears
        for (uint32_t i = 0; i < f.emitter_count; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            const uint8_t w = std::min<uint8_t>(e.weight, kW4);
            const WeightBudget& b = kBudget[w];
            if (b.decal_size <= 0.0f || (e.age > 0.35f && !test_age) || e.category == Category::kNone || e.category == Category::kPowerUp) continue;
            if (e.element == Element::kBlood) continue;          // gore is the game's own
            if (e.flags & kEmitterPickupHidden) continue;        // its pick-up art is hidden by the 3D pick-up work
            static const SpfxRecipe kDefault{};
            const SpfxRecipe& rc = e.recipe ? *e.recipe : kDefault;
            if (!(rc.layers & kLayerDecals) || !(rc.decal_size > 0.0f)) continue;
            char rname[sizeof(rc.decal) + 1] = {};
            std::memcpy(rname, rc.decal, sizeof(rc.decal));
            int forced = -1;
            if (rname[0]) {
                if (!std::strcmp(rname, "none")) continue;
                forced = decal_by_name(rname);
                if (forced < 0 && warned_.size() < 64 && warned_.insert(rname).second)
                    std::fprintf(stderr, "special_fx decals: recipe decal \"%s\" unknown, element default used\n", rname);
            }
            auto it = born_.find(e.id);
            if (it != born_.end()) { it->second = frames_; continue; }
            born_.emplace(e.id, frames_);
            const uint32_t seed = hash32(e.id * 0x9E3779B97F4A7C15ull + frames_);
            const uint8_t cell = forced >= 0 ? static_cast<uint8_t>(forced) : decal_cell(e, seed);
            const float u = f.unit;
            float half = 0.75f * b.decal_size * rc.decal_size * u * (0.7f + 0.3f * std::clamp(e.scale, 0.0f, 1.0f));
            if (f.adapt.decals < 1.0f) half *= f.adapt.decals;   // (fxperf) adaptive_quality, §7.6 step 4
            // no stacking: a decal of the same kind just laid close by stands for this one
            bool close_by = false;
            for (const Live& d : live_)
                if (d.cell == cell && time_ - d.born < 0.6f && !test_age) {
                    const float dx = d.pos[0] - e.centre[0], dz = d.pos[2] - e.centre[2];
                    if (dx * dx + dz * dz < (0.6f * half) * (0.6f * half)) { close_by = true; break; }
                }
            if (close_by) continue;
            Live d;
            std::memcpy(d.pos, e.centre, 12);
            d.pos[1] -= 0.6f * u;
            d.half = half; d.height = 1.2f * u + 0.5f * e.radius;
            d.cell = cell; d.born = time_; d.life = b.decal_life; d.rot = static_cast<float>(seed % 6283u) * 0.001f;
            d.strength = 0.75f + 0.25f * std::clamp(e.scale, 0.0f, 1.0f);
            const CellLook& look = kCellLook[cell];
            const float* tint = look.tint == 0 ? e.palette.core : look.tint == 1 ? e.palette.rim : e.palette.smoke;
            std::memcpy(d.tint, tint, 12);
            for (int c = 0; c < 3; ++c) d.glow[c] = std::clamp(0.6f * e.palette.core[c] + 0.4f * e.palette.rim[c], 0.0f, 1.0f);
            live_.push_back(d);
            if (log_ >= 2) std::fprintf(stderr, "spfx decal: cell %u W%u %s at %.1f %.1f %.1f half %.2f life %.1f\n", cell, w, element_name(e.element), d.pos[0], d.pos[1], d.pos[2], half, d.life);
        }
        if ((frames_ & 63u) == 0)
            for (auto it = born_.begin(); it != born_.end();) it = (frames_ - it->second > 120u) ? born_.erase(it) : std::next(it);
        // ---- ageing, the live cap (oldest fade out quickly), the GPU list
        live_.erase(std::remove_if(live_.begin(), live_.end(), [&](const Live& d) { return time_ - d.born > d.life || (d.dying >= 0.0f && time_ - d.dying > 0.4f); }), live_.end());
        uint32_t alive = 0;
        for (const Live& d : live_) alive += d.dying < 0.0f;
        for (Live& d : live_) {
            if (alive <= cap_) break;
            if (d.dying < 0.0f) { d.dying = time_; --alive; }
        }
        gpu_.clear();
        for (const Live& d : live_) {
            const float age = time_ - d.born;
            float op = std::clamp(age / 0.12f, 0.0f, 1.0f);
            const float out0 = 0.6f * d.life;
            if (age > out0) op *= 1.0f - std::clamp((age - out0) / (d.life - out0), 0.0f, 1.0f);
            if (d.dying >= 0.0f) op *= 1.0f - std::clamp((time_ - d.dying) / 0.4f, 0.0f, 1.0f);
            op = op * op * (3.0f - 2.0f * op) * d.strength;
            if (op <= 0.003f) continue;
            DecalGpu g{};
            const float wc[3] = {d.pos[0], d.pos[1], d.pos[2]};
            for (int r = 0; r < 3; ++r) g.c[r] = v.view[r][0] * wc[0] + v.view[r][1] * wc[1] + v.view[r][2] * wc[2] + v.view[r][3];
            g.c[3] = d.cell;
            // world X / Y (up) / Z axes in view space (the view rows' columns)
            for (int r = 0; r < 3; ++r) { g.ax[r] = v.view[r][0]; g.ay[r] = v.view[r][1]; g.az[r] = v.view[r][2]; }
            normalise(g.ax); normalise(g.ay); normalise(g.az);
            g.ax[3] = d.half; g.ay[3] = d.height; g.az[3] = d.half;
            std::memcpy(g.col, d.tint, 12); g.col[3] = op;
            const CellLook& look = kCellLook[d.cell];
            const float cool = std::exp(-age / std::max(0.18f * d.life, 0.2f));
            g.prm[0] = look.glow * (0.25f + 0.75f * cool) * (quality_ ? 1.1f : 1.0f);
            g.prm[1] = d.rot + (d.cell == kGlyphRing ? age * 0.6f : 0.0f);
            g.prm[2] = look.shade;
            std::memcpy(g.gc, d.glow, 12);
            gpu_.push_back(g);
        }
        cb_ = DecalCB{};
        std::memcpy(cb_.vproj, v.vproj, 16);
        cb_.scr[0] = v.game_w; cb_.scr[1] = v.game_h; cb_.scr[2] = v.near_z; cb_.scr[3] = static_cast<float>(gpu_.size());
        cb_.tgt[0] = static_cast<float>(v.width); cb_.tgt[1] = static_cast<float>(v.height);
        cb_.tgt[2] = 1.0f / std::max(1u, v.width); cb_.tgt[3] = 1.0f / std::max(1u, v.height);
        cb_.tm[0] = v.jitter[0]; cb_.tm[1] = v.jitter[1]; cb_.tm[2] = time_;
        for (int r = 0; r < 3; ++r) cb_.upv[r] = v.view[r][1];
        normalise(cb_.upv);
        if (log_ >= 1 && (frames_ % 60u) == 0) std::fprintf(stderr, "spfx decals: live %zu (cap %u) drawn %zu\n", live_.size(), cap_, gpu_.size());
    }

    void record(const SpfxRecordContext& x) override {
        if (x.stage != kStageAfterOpaque) return;
        atlas_.ready(x.cmd, x.device, x.srv_cpu(x.user, x.layer_slot, 0));
        if (gpu_.empty()) return;
        D3D12_GPU_VIRTUAL_ADDRESS cb_gpu = 0, d_gpu = 0;
        void* cbp = x.upload(x.user, sizeof(DecalCB), &cb_gpu);
        void* dp = x.upload(x.user, static_cast<uint32_t>(gpu_.size() * sizeof(DecalGpu)), &d_gpu);
        if (!cbp || !dp) return;
        std::memcpy(cbp, &cb_, sizeof cb_);
        std::memcpy(dp, gpu_.data(), gpu_.size() * sizeof(DecalGpu));
        timer_.stamp(x.cmd, x.ctx_index, 0);
        x.cmd->SetGraphicsRootSignature(root_);
        x.cmd->SetGraphicsRootConstantBufferView(0, cb_gpu);
        x.cmd->SetGraphicsRootShaderResourceView(1, d_gpu);
        x.cmd->SetGraphicsRootDescriptorTable(2, x.srv_gpu(x.user, x.layer_slot, 0));
        x.cmd->SetGraphicsRootDescriptorTable(3, x.depth_srv);
        x.cmd->SetPipelineState(pso_);
        x.cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        x.cmd->DrawInstanced(36, static_cast<UINT>(gpu_.size()), 0, 0);
        timer_.stamp(x.cmd, x.ctx_index, 1);
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override { timer_.resolve(cmd, ctx); }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override { return timer_.read_ms(q, ctx); }
    void shutdown() override { release(); }
    ~DecalLayer() override { release(); }

private:
    struct Live {
        float pos[3] = {}, half = 1, height = 1, born = 0, life = 4, rot = 0, strength = 1, dying = -1.0f;
        float tint[3] = {1, 1, 1}, glow[3] = {1, 1, 1};
        uint8_t cell = 0;
    };
    static void normalise(float* a) { const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); if (l > 1e-6f) for (int k = 0; k < 3; ++k) a[k] /= l; }
    void release() { atlas_.release(); timer_.release(); rel(pso_); rel(root_); rel(dev_); }

    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    Atlas atlas_;
    Timer timer_;
    uint8_t quality_ = 0;
    uint32_t cap_ = 32;
    int log_ = 0;
    float time_ = 0.0f, rearmed_ = 0.0f;
    uint64_t frames_ = 0;
    DecalCB cb_{};
    std::vector<Live> live_;
    float last_gtime_ = -1e9f;
    std::vector<DecalGpu> gpu_;
    std::unordered_map<uint64_t, uint64_t> born_;
    std::set<std::string> warned_;
};

} // namespace fxa

inline std::unique_ptr<SpfxLayer> make_spfx_layer_decals() { return std::make_unique<fxa::DecalLayer>(); }

} // namespace gdl::spfx
