#pragma once
// special_fx layer L5: screen-space distortion (docs/EFFECTS_OVERHAUL_PLAN.md §3, §6.3). One instanced pass over the
// copy of the finished 3D picture (copy_scene_colour, kStagePostScene: before bloom and the HUD, so the HUD is never
// distorted; samples are also clamped to the 3D window):
//   ring        W2..W4 births: a refraction shockwave that expands over the budget's frame count (4 / 6 / 10 frames),
//               W2 small, W3 ring, W4 ring + haze; at most kCaps.rings at once (strongest, youngest first)
//   pressure    explosions: a thin fast front that bends the picture by a few pixels for a tenth of a second
//   haze        fire breath and the first 10 frames of a W4 finisher: rising heat shimmer over the source
//   silhouette  invisibility (player +0xFC & 4, PlayerPowersUpdate): a refraction shimmer masked to the character by the
//               scene depth, so the player stays placeable
// Each instance is a screen quad; it writes the displaced picture with alpha = displacement, so pixels it does not move
// keep what is there and overlapping instances do not erase each other. A chromatic fringe of at most 1.5 px at ring
// edges. Standard evaluates the displacement field once per 2x2 pixel block (half resolution), High per pixel.
// Off with special_fx_distortion off or reduced motion (SpfxFrame::distortion_enabled).

#include "spfx_post_common.h"

#include <cstdlib>
#include <memory>
#include <vector>

namespace gdl::spfx {

inline const char* const kDistortShader = R"HLSL(
struct DI { float4 a; float4 b; float4 c; };   // a: centre px, radius px, kind | b: progress, amplitude px, view z, depth band | c: half height px, seed, strength, -
StructuredBuffer<DI> inst : register(t3);
struct Vs { float4 pos : SV_Position; nointerpolation uint id : TEXCOORD0; };
static const float2 quad[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};
Vs VSDistort(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const DI d = inst[iid];
    Vs o;
    o.id = iid;
    const float ext = d.a.z * 1.25 + d.b.y + 2.0;
    const float exty = (d.a.w > 1.5 ? d.c.x : d.a.z) * 1.25 + d.b.y + 2.0;
    o.pos = pixel_clip(d.a.xy + quad[vid] * float2(ext, exty));
    return o;
}
float4 PSDistort(Vs i) : SV_Target {
    const DI d = inst[i.id];
    const float2 px = i.pos.xy;
    // standard: the field at half resolution; tm.z < 0 (adaptive_quality, standard one step down): quarter resolution
    const float2 q = tm.z > 0.5 ? px : (tm.z < -0.5 ? floor(px * 0.25) * 4.0 + 2.0 : floor(px * 0.5) * 2.0 + 1.0);
    const float2 rel = q - d.a.xy;
    const float R = max(d.a.z, 1.0);
    const float kind = d.a.w;
    const float zs = scene_z(int2(q));
    float2 off = 0;
    float edge = 0;
    float occ = 1;
    if (kind < 0.5) {
        // ring: a lens-shaped radial push around the expanding front
        const float r = length(rel);
        const float2 dir = rel / max(r, 1e-3);
        const float t = d.b.x;
        const float front = R * (0.15 + 0.85 * (1.0 - (1.0 - t) * (1.0 - t)));
        const float w = R * (0.10 + 0.12 * t);
        const float x = (r - front) / w;
        const float g = exp(-x * x);
        const float fade = pow(1.0 - t, 1.3) * d.c.z;
        off = dir * (d.b.y * fade * x * g * 1.7);
        edge = g * fade;
        occ = smoothstep(d.b.z - 1.5 * d.b.w, d.b.z - 0.5 * d.b.w, zs);      // an occluder in front hides it
    } else if (kind > 2.5) {
        // pressure wave of an explosion: compressed air in front, thinned air right behind it
        const float r = length(rel), w = max(R * 0.035, 2.5), x = (r - R * d.b.x) / w;
        off = rel / max(r, 1e-3) * (d.b.y * d.c.z * (exp(-x * x) - 0.45 * exp(-(x + 2.2) * (x + 2.2) * 0.5)));
        edge = 0.0;
        occ = smoothstep(d.b.z - 1.5 * d.b.w, d.b.z - 0.5 * d.b.w, zs);
    } else if (kind < 1.5) {
        // haze: rising shimmer, stronger above the source
        const float2 n = rel / R;
        const float m = saturate(1.0 - dot(n, n));
        const float up = saturate(0.7 - n.y);
        const float2 uvn = n * 3.0 + float2(d.c.y, scr.w * 1.6);
        const float2 shake = float2(vnoise(uvn), vnoise(uvn + 17.3)) - 0.5;
        off = shake * (2.0 * d.b.y * m * m * up * d.c.z);
        occ = smoothstep(d.b.z - 1.5 * d.b.w, d.b.z - 0.5 * d.b.w, zs);
    } else {
        // silhouette: shimmer only where the scene depth is the character's
        const float2 n = rel / float2(R, max(d.c.x, 1.0));
        const float m = saturate(1.0 - dot(n, n));
        const float band = 1.0 - smoothstep(0.6, 1.0, abs(zs - d.b.z) / max(d.b.w, 1e-3));
        const float2 uvn = n * float2(5.0, 9.0) + float2(d.c.y, scr.w * 2.2);
        const float2 shake = float2(vnoise(uvn), vnoise(uvn + 9.1)) - 0.5;
        off = shake * (2.0 * d.b.y * m * band * d.c.z);
        edge = 0.4 * m * band * d.c.z;
    }
    off *= occ;
    const float mag = length(off);
    const float fr = min(1.5, mag * 0.3) * saturate(edge * occ * 3.0);
    const float a = saturate(mag * 2.0 + fr);
    if (a < 0.004) discard;
    const float2 dir = mag > 1e-4 ? off / mag : float2(1, 0);
    const float2 p = clamp_window(px + off);
    float3 c;
    c.g = tex1.SampleLevel(lin, p * tgt.zw, 0).g;
    c.r = tex1.SampleLevel(lin, clamp_window(p + dir * fr) * tgt.zw, 0).r;
    c.b = tex1.SampleLevel(lin, clamp_window(p - dir * fr) * tgt.zw, 0).b;
    return float4(c, a);
}
)HLSL";

class SpfxDistortionLayer final : public SpfxLayer {
public:
    const char* name() const override { return "distortion"; }
    SpfxLayerId id() const override { return kLayerDistortion; }
    uint32_t stages() const override { return kStagePostScene; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device; dev_->AddRef();
        quality_ = ic.quality;
        try {
            root_ = post::make_root(dev_);
            ID3DBlob* vs = post::compile(kDistortShader, "distort", "VSDistort", "vs_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* ps = post::compile(kDistortShader, "distort", "PSDistort", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            pso_ = post::make_pso(dev_, root_, vs, ps, post::Blend::kAlpha, ic.colour_format, ic.msaa);
            vs->Release(); ps->Release();
            timer_.init(dev_);
        } catch (...) { shutdown(); throw; }
        if (const char* l = std::getenv("GDL_SPFX_LOG")) log_ = std::atoi(l);
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        adapt_step_ = f.adapt.distortion_step;
        n_ = 0;
        if (!f.distortion_enabled || !v.height) return;
        const float u = f.unit, H = static_cast<float>(v.height);
        // ---- rings: the strongest, youngest births inside the cap; one per place
        struct Cand { float score; uint32_t i; };
        Cand cand[kMaxEmitters];
        uint32_t nc = 0;
        for (uint32_t i = 0; i < f.emitter_count; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            const uint8_t w = std::min<uint8_t>(e.weight, kW4);
            if (w < kW2 || !kBudget[w].distortion || e.category == Category::kNone || (e.flags & kEmitterMoving)) continue;
            if (!distorts(e) || ring_of(e) <= 0.0f) continue;
            if (e.age >= kBudget[w].distortion_frames / 60.0f) continue;
            cand[nc++] = {w * 10.0f - e.age * 60.0f, i};
        }
        std::sort(cand, cand + nc, [](const Cand& a, const Cand& b) { return a.score > b.score; });
        const uint32_t rings = kCaps[f.quality ? 1 : 0].rings;
        float placed[8][3];
        uint32_t np = 0;
        for (uint32_t k = 0; k < nc && np < rings && np < 8; ++k) {
            const SpfxEmitter& e = f.emitters[cand[k].i];
            bool close_by = false;
            for (uint32_t j = 0; j < np; ++j) {
                float d2 = 0; for (int c = 0; c < 3; ++c) { const float d = placed[j][c] - e.centre[c]; d2 += d * d; }
                if (d2 < (1.5f * u) * (1.5f * u)) close_by = true;
            }
            if (close_by) continue;
            const uint8_t w = std::min<uint8_t>(e.weight, kW4);
            static constexpr float kRadius[kWeightCount] = {0, 0, 1.6f, 3.0f, 4.5f};   // u
            static constexpr float kAmp[kWeightCount] = {0, 0, 0.045f, 0.06f, 0.075f};  // of the ring radius
            const float rw = kRadius[w] * u * (0.7f + 0.3f * e.scale);
            float px, py;
            if (!spfx_project(v, e.view_centre, px, py)) continue;
            const float rpx = rw * post::px_per_world(v, e.view_centre[2]);
            if (rpx < 4.0f) continue;
            std::memcpy(placed[np++], e.centre, 12);   // only a ring that is drawn takes a place and a slot of the cap
            DI& d = inst_[n_++];
            d = DI{};
            d.a[0] = px; d.a[1] = py; d.a[2] = std::min(rpx, 0.6f * H); d.a[3] = 0.0f;
            d.b[0] = std::clamp(e.age / (kBudget[w].distortion_frames / 60.0f), 0.0f, 1.0f);
            d.b[1] = std::min(d.a[2] * kAmp[w] * e.scale, 0.03f * H) * ring_of(e);
            d.b[2] = e.view_centre[2]; d.b[3] = rw;
            d.c[2] = 1.0f;
            if (n_ >= kMaxInst) return;
        }
        // ---- haze: fire breath, W4 finishers (first 10 frames)
        uint32_t haze = 0;
        for (uint32_t i = 0; i < f.emitter_count && haze < 3 && n_ < kMaxInst; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            const bool breath = e.category == Category::kShot && e.element == Element::kFire && e.weight == kW2 && !(e.flags & kEmitterMoving);
            const bool finisher = e.weight >= kW4 && e.age < kBudget[kW4].distortion_frames / 60.0f;
            if (!breath && !finisher) continue;
            // recipe: W4 haze strength is `haze`; the W2 breath shimmer is that weight's distortion, so it follows `ring`
            const float rk = !distorts(e) ? 0.0f : finisher ? (e.recipe ? e.recipe->haze : 1.0f) : ring_of(e);
            if (rk <= 0.0f) continue;
            float px, py;
            if (!spfx_project(v, e.view_centre, px, py)) continue;
            const float rw = std::max(e.radius * 1.3f, (finisher ? 2.0f : 1.0f) * u);
            const float rpx = rw * post::px_per_world(v, e.view_centre[2]);
            if (rpx < 6.0f) continue;
            DI& d = inst_[n_++];
            d = DI{};
            d.a[0] = px; d.a[1] = py - 0.25f * rpx; d.a[2] = std::min(rpx, 0.6f * H); d.a[3] = 1.0f;
            d.b[1] = (finisher ? 0.0045f : 0.0035f) * H;
            d.b[2] = e.view_centre[2]; d.b[3] = rw;
            d.c[1] = static_cast<float>(e.id & 1023u) * 0.37f;
            d.c[2] = (finisher ? 1.0f - e.age / (kBudget[kW4].distortion_frames / 60.0f) : 1.0f) * std::max(0.3f, e.scale) * (0.5f + 0.5f * e.intensity) * rk;
            ++haze;
        }
        // ---- explosions: the pressure wave runs out to 2.6 fireball radii in 0.13 s and is hardly more than a shiver
        for (uint32_t m = 0; m < f.blast_count && n_ < kMaxInst; ++m) {
            const auto& bs = f.blasts[m];
            const float t = bs.age / 0.13f;
            float vc[3], px, py;
            post::to_view(v, bs.pos, vc);
            if (t >= 1.0f || !spfx_project(v, vc, px, py)) continue;
            const float rpx = bs.radius * 2.6f * post::px_per_world(v, vc[2]);
            if (rpx < 12.0f) continue;
            DI& d = inst_[n_++];
            d = DI{};
            d.a[0] = px; d.a[1] = py; d.a[2] = std::min(rpx, 1.2f * H); d.a[3] = 3.0f;
            d.b[0] = 0.18f + 0.82f * t * (1.6f - 0.6f * t);
            d.b[1] = std::min(rpx * 0.03f, 0.006f * H);
            d.b[2] = vc[2]; d.b[3] = bs.radius * 1.5f;
            d.c[2] = (1.0f - t) * (1.0f - t);
        }
        // ---- magic potion blasts: crisp refractive shockwave ring + rising elemental heat/plasma shimmer haze
        for (uint32_t m = 0; m < f.magic_site_count && n_ < kMaxInst; ++m) {
            const auto& ms = f.magic_sites[m];
            if (ms.mode != 0u) continue;
            const float wp[3] = {ms.pos[0], std::max(ms.pos[1], ms.feet[1] + 2.0f), ms.pos[2]};
            float vc[3], px, py;
            post::to_view(v, wp, vc);
            if (!spfx_project(v, vc, px, py)) continue;
            const float ppw = post::px_per_world(v, vc[2]);
            if (ms.age < 0.45f) {
                const float rw = std::clamp(ms.area_radius * 0.65f, 8.0f, 18.0f);
                const float rpx = std::min(rw * ppw, 0.58f * H);
                if (rpx >= 8.0f) {
                    DI& d = inst_[n_++];
                    d = DI{};
                    d.a[0] = px; d.a[1] = py; d.a[2] = rpx; d.a[3] = 0.0f;
                    d.b[0] = std::clamp(ms.age / 0.45f, 0.0f, 1.0f);
                    d.b[1] = std::min(rpx * 0.068f, 0.028f * H);
                    d.b[2] = vc[2]; d.b[3] = rw;
                    d.c[2] = 1.0f;
                }
            }
            if (n_ < kMaxInst && ms.age < 1.05f) {
                const float rw = std::clamp(ms.area_radius * 0.36f, 5.0f, 11.0f);
                const float rpx = std::min(rw * ppw, 0.42f * H);
                if (rpx >= 8.0f) {
                    DI& d = inst_[n_++];
                    d = DI{};
                    d.a[0] = px; d.a[1] = py - 0.22f * rpx; d.a[2] = rpx; d.a[3] = 1.0f;
                    d.b[1] = 0.0048f * H;
                    d.b[2] = vc[2]; d.b[3] = rw;
                    d.c[1] = static_cast<float>(ms.key & 1023u) * 0.43f;
                    d.c[2] = (1.0f - ms.age / 1.05f) * 0.92f;
                }
            }
        }
        // ---- turbo B/C, combo finishers, hammer chop, breaths & revive: crisp refractive shockwaves & heat shimmer
        for (uint32_t t = 0; t < f.turbo_site_count && n_ < kMaxInst; ++t) {
            const auto& ts = f.turbo_sites[t];
            const bool is_major = (ts.kind == 3u || ts.kind == 6u || ts.kind == 10u || ts.kind == 19u);
            const bool is_med = (ts.kind == 2u || ts.kind == 11u || ts.kind == 12u || ts.kind == 13u);
            const bool is_breath = (ts.kind == 7u || ts.kind == 8u || ts.kind == 9u);
            if (!is_major && !is_med && !is_breath) continue;
            const float fwd_x = std::sin(ts.heading), fwd_z = std::cos(ts.heading);
            const float push = is_breath ? 4.5f : (ts.kind == 10u ? 2.5f : 0.0f);
            const float wp[3] = {ts.pos[0] + fwd_x * push, std::max(ts.pos[1], ts.feet[1] + 2.0f), ts.pos[2] + fwd_z * push};
            float vc[3], px, py;
            post::to_view(v, wp, vc);
            if (!spfx_project(v, vc, px, py)) continue;
            const float ppw = post::px_per_world(v, vc[2]);
            if (!is_breath) {
                const float rlife = is_major ? 0.42f : 0.28f;
                if (ts.age < rlife) {
                    const float rw = std::clamp(ts.radius * (is_major ? 1.10f : 0.80f), 6.0f, 16.0f);
                    const float rpx = std::min(rw * ppw, (is_major ? 0.48f : 0.34f) * H);
                    if (rpx >= 8.0f) {
                        DI& d = inst_[n_++];
                        d = DI{};
                        d.a[0] = px; d.a[1] = py; d.a[2] = rpx; d.a[3] = 0.0f;
                        d.b[0] = std::clamp(ts.age / rlife, 0.0f, 1.0f);
                        d.b[1] = std::min(rpx * (is_major ? 0.062f : 0.044f), (is_major ? 0.024f : 0.016f) * H);
                        d.b[2] = vc[2]; d.b[3] = rw;
                        d.c[2] = is_major ? 0.95f : 0.72f;
                    }
                }
            }
            if (n_ < kMaxInst && (is_major || is_breath) && ts.age < 0.95f) {
                const float rw = std::clamp(ts.radius * 0.55f, 4.5f, 9.5f);
                const float rpx = std::min(rw * ppw, 0.34f * H);
                if (rpx >= 8.0f) {
                    DI& d = inst_[n_++];
                    d = DI{};
                    d.a[0] = px; d.a[1] = py - 0.18f * rpx; d.a[2] = rpx; d.a[3] = 1.0f;
                    d.b[1] = (is_breath ? 0.0052f : 0.0042f) * H;
                    d.b[2] = vc[2]; d.b[3] = rw;
                    d.c[1] = static_cast<float>(ts.key & 1023u) * 0.51f;
                    d.c[2] = (is_breath ? 0.85f : (1.0f - ts.age / 0.95f) * 0.82f);
                }
            }
        }
        // ---- invisibility: the character's silhouette shimmers
        const std::array<SpfxHero, 4>& heroes = hold_.get(f);
        for (int p = 0; p < 4 && n_ < kMaxInst; ++p) {
            const SpfxHero& h = heroes[p];
            if (!h.present || !(h.weapon_flags & 4u)) continue;
            const float hh = h.height > 0.1f && h.height < 100.0f ? h.height : 2.0f * u;
            float c[3] = {h.centre[0], h.centre[1] + 0.35f * hh, h.centre[2]}, vc[3];
            post::to_view(v, c, vc);
            float px, py;
            if (!spfx_project(v, vc, px, py)) continue;
            DI& d = inst_[n_++];
            d = DI{};
            d.a[0] = px; d.a[1] = py;
            d.a[2] = 0.45f * hh * post::px_per_world_x(v, vc[2]); d.a[3] = 2.0f;
            d.c[0] = 0.65f * hh * post::px_per_world(v, vc[2]);
            d.b[1] = 0.003f * H;
            d.b[2] = vc[2]; d.b[3] = 0.6f * hh;
            d.c[1] = static_cast<float>(p) * 3.1f;
            d.c[2] = 1.0f;
        }
        if (log_ >= 2 && n_) std::fprintf(stderr, "spfx distortion: %u instances\n", n_);
    }

    void record(const SpfxRecordContext& c) override {
        timer_.stamp(c.cmd, c.ctx_index, 0);
        if (n_ && c.copy_scene_colour) {
            post::PreludeCB cb{};
            post::fill_prelude(cb, *c.view, quality_, static_cast<float>(n_));
            if (adapt_step_) cb.tm[2] = quality_ ? 0.0f : -1.0f;   // (fxperf) adaptive_quality, §7.6 step 3
            const D3D12_GPU_VIRTUAL_ADDRESS cba = post::upload_cb(c, cb);
            const D3D12_GPU_VIRTUAL_ADDRESS sb = post::upload_data(c, inst_, n_ * static_cast<uint32_t>(sizeof(DI)));
            if (cba && sb) {
                const D3D12_GPU_DESCRIPTOR_HANDLE scene = c.copy_scene_colour(c.user);
                post::restore_view_state(c);
                post::bind_common(c, root_, cba, sb);
                c.cmd->SetGraphicsRootDescriptorTable(2, scene);
                c.cmd->SetPipelineState(pso_);
                c.cmd->DrawInstanced(6, n_, 0, 0);
            }
        }
        timer_.stamp(c.cmd, c.ctx_index, 1);
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override { timer_.resolve(cmd, ctx); }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override { return timer_.read_ms(q, ctx); }
    void shutdown() override { post::rel(pso_); post::rel(root_); timer_.release(); post::rel(dev_); }
    ~SpfxDistortionLayer() override { shutdown(); }
    uint32_t instances() const { return n_; }
    // recipe (docs/spfx_recipes.md, already clamped to the weight): the L5 bit and the ring multiplier
    static bool distorts(const SpfxEmitter& e) { return !e.recipe || (e.recipe->layers & kLayerDistortion) != 0; }
    static float ring_of(const SpfxEmitter& e) { return e.recipe ? e.recipe->ring : 1.0f; }

private:
    struct DI { float a[4]; float b[4]; float c[4]; };
    static_assert(sizeof(DI) == 48);
    static constexpr uint32_t kMaxInst = 16;
    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    post::Timer timer_;
    post::HeroHold hold_;
    DI inst_[kMaxInst] = {};
    uint32_t n_ = 0;
    uint8_t quality_ = 0;
    uint8_t adapt_step_ = 0;   // (fxperf) SpfxAdapt::distortion_step of the prepared frame
    int log_ = 0;
};

inline std::unique_ptr<SpfxLayer> make_spfx_layer_distortion() { return std::make_unique<SpfxDistortionLayer>(); }

} // namespace gdl::spfx
