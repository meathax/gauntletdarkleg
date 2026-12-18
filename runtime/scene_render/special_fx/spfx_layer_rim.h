#pragma once
// special_fx L2 hero rim: select the active aura (invulnerability, rage, ...) for each player.
// Fitted heroes take the colour and gain directly into fitted_hero_light before the scene draws.
// Remaining arcade heroes use their node mask after the opaque scene (kStageAfterOpaque).
// One quad over each of those heroes lifts the silhouette pixels with a
// screen blend (dst + s x (1 - dst): never darker, never above white):
//   s = tint x g x mask x visible x (kBody + (1 - kBody) x silhouette)
// silhouette = how much the mask falls off within a few pixels.
// g = the W0 light peak (0.4) x hero_rim x (0.35 + 0.65 intensity) x the budget scale: it stays within W0 (at most 40 % of
// the way to white at the very rim, kBody of that on the rest of the body). The tint is the aura's colour at most 60 %
// saturated, like every effect light. Only the hero's visible pixels: where the scene stands in front of the hero (a wall)
// or far behind its mask (background through a mask edge) nothing is added. Layer id L2 (lights): off with the lights.
// (fxcore5) Two auras compose: the strongest POWER-UP aura (category powerup: shields, invulnerability, phoenix...) and the
// strongest other aura (the rage aura) of one hero no longer compete (the stronger used to win). The power-up aura keeps
// the silhouette / Fresnel edge in its own hue at its own gain (readable at any rage); the other aura tints the whole
// visible body: tint x min(g_other, kRimCap - g_power) x kSecondBody. The sum at any pixel stays within the W0 rim cap
// (kRimCap = the W0 light peak, the most one aura can reach). A single aura (or two of one kind: the strongest) draws
// exactly as before.

#include "spfx_post_common.h"

#include <cstdlib>
#include <memory>

namespace gdl::spfx {

inline const char* const kRimShader = R"HLSL(
// inst a: screen centre px, half extents px | b: rgb x g, hero view z | c: depth band, silhouette offset px, body share,
// composed (fxcore5: > 0.5 when d holds a second aura) | d: rgb x g of the second aura, on the whole visible body
struct RI { float4 a; float4 b; float4 c; float4 d; };
StructuredBuffer<RI> inst : register(t3);
struct Vs { float4 pos : SV_Position; nointerpolation uint id : TEXCOORD0; };
static const float2 quad[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};
Vs VSRim(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const RI r = inst[iid];
    Vs o;
    o.id = iid;
    o.pos = pixel_clip(r.a.xy + quad[vid] * r.a.zw);
    return o;
}
float3 view_point(float2 px, float z) {
    float2 ndc = float2(px.x * tgt.z * 2.0 - 1.0, 1.0 - px.y * tgt.w * 2.0) - tm.xy;
    float sx = (ndc.x + 1.0) * scr.x * 0.5, sy = (ndc.y + 1.0) * scr.y * 0.5;
    return float3((sx - vproj.z) / vproj.x * z, (sy - vproj.w) / vproj.y * z, z);
}
float mask_at(int2 p) { return tex1.Load(int3(p, 0)).r; }
float4 PSRim(Vs i) : SV_Target {
    const RI r = inst[i.id];
    const int2 p = int2(i.pos.xy);
    const float zs = scene_z(p);
    const float m = mask_at(p);
    if (m < 0.01) return 0;
    const float band = max(r.c.x, 1e-3);
    const float front = smoothstep(0.6, 1.0, (r.b.w - zs) / (3.0 * band));   // a wall in front of the hero
    const float behind = 1.0 - smoothstep(1.0, 2.0, (zs - r.b.w) / band);   // background seen through a mask edge
    // Silhouette only (2026-12-05): the Fresnel term from depth-rebuilt normals was per-pixel noise on a small low-poly
    // hero (16-bit depth, 4K), so the rage aura painted a pale mottled "mist" over the whole body. The edge comes from the
    // mask alone now and the body interior is never lifted.
    const int e = int(r.c.y);
    const float mn = min(min(mask_at(p + int2(e, 0)), mask_at(p - int2(e, 0))), min(mask_at(p + int2(0, e)), mask_at(p - int2(0, e))));
    const float sil = saturate(1.0 - mn / max(m, 1e-3));
    if (r.c.w > 0.5) {
        const float k0 = m * (1.0 - front) * behind;
        return float4((r.b.rgb * (r.c.z + (1.0 - r.c.z) * sil) + r.d.rgb) * k0, 0.0);
    }
    const float k = m * (1.0 - front) * behind * (r.c.z + (1.0 - r.c.z) * sil);
    return float4(r.b.rgb * k, 0.0);
}
)HLSL";

class SpfxRimLayer final : public SpfxLayer {
public:
    const char* name() const override { return "rim"; }
    SpfxLayerId id() const override { return kLayerLights; }
    uint32_t stages() const override { return kStageAfterOpaque; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device; dev_->AddRef();
        try {
            root_ = post::make_root(dev_);
            ID3DBlob* vs = post::compile(kRimShader, "rim", "VSRim", "vs_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* ps = post::compile(kRimShader, "rim", "PSRim", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            pso_ = post::make_pso(dev_, root_, vs, ps, post::Blend::kScreen, ic.colour_format, ic.msaa);
            vs->Release(); ps->Release();
            D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 1;
            post::check(dev_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtv_heap_)), "rim rtv heap");
            timer_.init(dev_);
        } catch (...) { shutdown(); throw; }
        if (const char* l = std::getenv("GDL_SPFX_LOG")) log_ = std::atoi(l);
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        n_ = 0;
        const std::array<SpfxHero, 4>& heroes = hold_.get(f);
        // per hero and kind (0 power-up aura, 1 any other aura: rage): the strongest of each
        float gk[4][2] = {}, tk[4][2][3] = {};
        for (uint32_t i = 0; i < f.emitter_count; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            if (!(e.flags & kEmitterVirtual) || !e.recipe || !(e.recipe->hero_rim > 0.0f) || !(e.recipe->layers & kLayerLights)) continue;
            if (e.owner < 0 || e.owner > 3 || !heroes[e.owner].present || !heroes[e.owner].node) continue;
            const float s = kBudget[kW0].light_peak * e.recipe->hero_rim * (0.35f + 0.65f * std::clamp(e.intensity, 0.0f, 1.0f)) * std::clamp(e.scale, 0.0f, 1.0f);
            const int kd = e.category == Category::kPowerUp ? 0 : 1;
            if (s <= gk[e.owner][kd]) continue;
            gk[e.owner][kd] = s;
            const float* c = e.palette.rim;
            const float mx = std::max({c[0], c[1], c[2], 1e-3f});
            for (int k = 0; k < 3; ++k) tk[e.owner][kd][k] = 0.4f + 0.6f * std::clamp(c[k] / mx, 0.0f, 1.0f);   // <= 60 % saturated
        }
        float g[4] = {}, tint[4][3] = {}, g2[4] = {}, tint2[4][3] = {};
        for (int p = 0; p < 4; ++p) {
            if (gk[p][0] >= 0.01f && gk[p][1] >= 0.01f) {
                // composed: the power-up aura on the edge, the other on the body within the cap left
                g[p] = gk[p][0]; std::memcpy(tint[p], tk[p][0], 12);
                g2[p] = std::max(0.0f, std::min(gk[p][1], kRimCap - g[p])) * kSecondBody; std::memcpy(tint2[p], tk[p][1], 12);
            } else {
                // one aura (as before: the strongest, in emitter order on a tie)
                const int kd = gk[p][0] > gk[p][1] || (gk[p][0] == gk[p][1] && first_power(f, heroes, p)) ? 0 : 1;
                g[p] = gk[p][kd]; std::memcpy(tint[p], tk[p][kd], 12);
            }
        }
        for (int p = 0; p < 4; ++p) {
            if (g[p] < 0.01f) continue;
            const SpfxHero& h = heroes[p];
            const float hh = h.height > 0.1f && h.height < 100.0f ? h.height : 2.0f * f.unit;
            const float c3[3] = {h.feet[0], h.feet[1] + 0.5f * hh, h.feet[2]};
            float vc[3], px, py;
            post::to_view(v, c3, vc);
            if (!spfx_project(v, vc, px, py)) continue;
            const float sy = post::px_per_world(v, vc[2]), sx = post::px_per_world_x(v, vc[2]);
            RI& r = inst_[n_];
            r = RI{};
            r.a[0] = px; r.a[1] = py; r.a[2] = 0.75f * hh * sx + 4.0f; r.a[3] = 0.85f * hh * sy + 4.0f;
            if (r.a[2] < 2.0f || r.a[3] < 2.0f || r.a[2] > 2.0f * v.width || r.a[3] > 2.0f * v.height) continue;
            for (int k = 0; k < 3; ++k) r.b[k] = tint[p][k] * g[p];
            r.b[3] = vc[2];
            r.c[0] = 0.6f * hh; r.c[1] = std::clamp(0.04f * hh * sy, 1.5f, 6.0f); r.c[2] = kBody;
            if (g2[p] > 0.0f) { r.c[3] = 1.0f; for (int k = 0; k < 3; ++k) r.d[k] = tint2[p][k] * g2[p]; }
            node_[n_] = h.node;
            if (log_ >= 2) std::fprintf(stderr, "spfx rim: hero %d gain %.3f tint %.2f %.2f %.2f at %.0f,%.0f half %.0fx%.0f px%s\n", p, g[p], tint[p][0], tint[p][1], tint[p][2], px, py, r.a[2], r.a[3],
                                        g2[p] > 0.0f ? " composed" : "");
            if (log_ >= 2 && g2[p] > 0.0f) std::fprintf(stderr, "spfx rim: hero %d body gain %.3f tint %.2f %.2f %.2f (second aura)\n", p, g2[p], tint2[p][0], tint2[p][1], tint2[p][2]);
            ++n_;
        }
    }

    bool take_hero_rim(uint32_t node, float rgb[3]) override {
        for (uint32_t i = 0; i < n_; ++i) {
            if (node_[i] != node) continue;
            // The recipe already selected the power-up or rage colour and
            // applied its intensity and budget. Keep other players queued.
            std::copy_n(inst_[i].b, 3, rgb);
            for (uint32_t j = i + 1; j < n_; ++j) {
                inst_[j - 1] = inst_[j];
                node_[j - 1] = node_[j];
            }
            --n_;
            return true;
        }
        return false;
    }

    void record(const SpfxRecordContext& c) override {
        timer_.stamp(c.cmd, c.ctx_index, 0);
        if (n_ && c.draw_node_mask && ensure_mask(c)) {
            post::PreludeCB cb{};
            post::fill_prelude(cb, *c.view, 0, static_cast<float>(n_));
            const D3D12_GPU_VIRTUAL_ADDRESS cba = post::upload_cb(c, cb);
            const D3D12_GPU_VIRTUAL_ADDRESS sb = post::upload_data(c, inst_, n_ * static_cast<uint32_t>(sizeof(RI)));
            if (cba && sb) {
                const D3D12_CPU_DESCRIPTOR_HANDLE mrtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
                for (uint32_t i = 0; i < n_; ++i) {
                    transition(c, mask_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    const float zero[4] = {0, 0, 0, 0};
                    c.cmd->ClearRenderTargetView(mrtv, zero, 0, nullptr);
                    post::restore_view_state(c);
                    c.draw_node_mask(c.user, &node_[i], 1, mrtv);
                    transition(c, mask_, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                    post::restore_view_state(c);
                    // SV_InstanceID does not include StartInstanceLocation: point the instance buffer at hero i instead
                    post::bind_common(c, root_, cba, sb + static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(i) * sizeof(RI));
                    c.cmd->SetGraphicsRootDescriptorTable(2, c.srv_gpu(c.user, c.layer_slot, 0));
                    c.cmd->SetPipelineState(pso_);
                    c.cmd->DrawInstanced(6, 1, 0, 0);
                }
                post::restore_view_state(c);
            }
        }
        timer_.stamp(c.cmd, c.ctx_index, 1);
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override { timer_.resolve(cmd, ctx); }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override { return timer_.read_ms(q, ctx); }
    void shutdown() override {
        post::rel(pso_); post::rel(root_); post::rel(rtv_heap_); post::rel(mask_); post::rel(mask_old_);
        timer_.release(); post::rel(dev_);
    }
    ~SpfxRimLayer() override { shutdown(); }

private:
    struct RI { float a[4]; float b[4]; float c[4]; float d[4]; };
    static_assert(sizeof(RI) == 64);
    static constexpr float kBody = 0.0f;    // share of the rim gain on the body interior (0 since 2026-12-05: only the silhouette edge lights)
    static constexpr float kRimCap = kBudget[kW0].light_peak;   // (fxcore5) the most one aura reaches (hero_rim 1, full intensity)
    static constexpr float kSecondBody = 0.0f;    // (fxcore5) share of the second aura gain on the whole body (0 since 2026-12-05: no whole-body wash)
    // on a gain tie between a power-up and another aura, the old single-aura choice kept the first in emitter order
    static bool first_power(const SpfxFrame& f, const std::array<SpfxHero, 4>& heroes, int p) {
        for (uint32_t i = 0; i < f.emitter_count; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            if (!(e.flags & kEmitterVirtual) || !e.recipe || !(e.recipe->hero_rim > 0.0f) || !(e.recipe->layers & kLayerLights)) continue;
            if (e.owner != p || !heroes[p].present || !heroes[p].node) continue;
            return e.category == Category::kPowerUp;
        }
        return true;
    }
    static void transition(const SpfxRecordContext& c, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER t{};
        t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; t.Transition.pResource = r;
        t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        t.Transition.StateBefore = a; t.Transition.StateAfter = b;
        c.cmd->ResourceBarrier(1, &t);
    }
    // R8 node mask at render size (as the echo layer's; recreated on a size change, the old one kept one frame)
    bool ensure_mask(const SpfxRecordContext& c) {
        const uint32_t w = c.view->width, h = c.view->height;
        if (!w || !h) return false;
        if (mask_ && mask_w_ == w && mask_h_ == h) return true;
        post::rel(mask_old_); mask_old_ = mask_; mask_ = nullptr;
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = w; td.Height = h; td.DepthOrArraySize = 1; td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R8_UNORM; td.SampleDesc.Count = 1; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{}; cv.Format = DXGI_FORMAT_R8_UNORM;
        if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv,
                                                 __uuidof(ID3D12Resource), reinterpret_cast<void**>(&mask_)))) { mask_ = nullptr; return false; }
        mask_->SetName(L"special fx rim node mask");
        dev_->CreateRenderTargetView(mask_, nullptr, rtv_heap_->GetCPUDescriptorHandleForHeapStart());
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R8_UNORM; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        c.device->CreateShaderResourceView(mask_, &sd, c.srv_cpu(c.user, c.layer_slot, 0));
        mask_w_ = w; mask_h_ = h;
        return true;
    }
    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    ID3D12DescriptorHeap* rtv_heap_ = nullptr;
    ID3D12Resource* mask_ = nullptr;
    ID3D12Resource* mask_old_ = nullptr;
    uint32_t mask_w_ = 0, mask_h_ = 0;
    post::Timer timer_;
    post::HeroHold hold_;
    RI inst_[4] = {};
    uint32_t node_[4] = {};
    uint32_t n_ = 0;
    int log_ = 0;
};

inline std::unique_ptr<SpfxLayer> make_spfx_layer_rim() { return std::make_unique<SpfxRimLayer>(); }

} // namespace gdl::spfx
