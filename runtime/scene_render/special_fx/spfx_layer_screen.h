#pragma once
// special_fx layer L8: screen accents (docs/EFFECTS_OVERHAUL_PLAN.md §3, §4E STOP TIME, §6.3). Renderer only, after the 3D
// picture and before bloom and the HUD (kStagePostScene), so the HUD never moves, flashes or tints:
//   flash   the core's capped flash (SpfxFrame::flash <= kCaps.flash = 25 % strength x coverage): an additive burst at the
//           source, at most that fraction of the screen, falling off as (1 - r/R)^3 (no veil), in the hot-core colour
//   kick    the core's renderer-only kick impulse: the 3D picture is offset a few pixels along the kick direction with a
//           3-tap directional blur; the game camera is never touched
//   stop    STOP TIME (SpfxFrame::time_stopped): a desaturation ripple from the player over 10 frames, then a slight cool
//           tint while the freeze lasts (also SpfxFrame::tint when the core sets it)
// Everything is zero with special_fx_flash off or reduced motion (SpfxFrame::flash_enabled). Flash alone is one additive
// draw without a copy; kick / stop read one copy of the picture (copy_scene_colour) and write it back in one pass.
// GDL_SPFX_TEST_STOPTIME=1 forces the stop-time state on (headless captures only).
//   shafts  light / holy W3+ effects (the yellow magic blast, the light shot impact, ...): a god-ray star burst, soft radial
//           shafts from the source in gold-white (the effect palette pulled to the light tone), peaking over 3.5 frames and
//           gone 12 frames later; compact (1 - r/len)^2 falloff inside a disc of the W3/W4 light radius (never a veil),
//           occluded where the scene stands in front of the source (6 depth taps towards it), masked to the 3D window
//           (scissor). One instanced additive draw. Recipe: shafts -1 default / 0 off / 1 any W3+ effect, shafts_strength.

#include "spfx_post_common.h"
#include "spfx_particles_kinds.h"

#include <cstdlib>
#include <memory>

namespace gdl::spfx {

inline const char* const kScreenShader = R"HLSL(
// prm[0] flash rgb, flash peak | prm[1] flash centre px, flash radius px, kick px | prm[2] kick dir, tint, ripple progress (-1 none)
// prm[3] tint rgb, ripple max radius px | prm[4] ripple centre px, desaturation, ripple push px
struct Vs { float4 pos : SV_Position; };
Vs VSScreen(uint vid : SV_VertexID) {
    Vs o;
    const float2 uv = float2((vid << 1) & 2, vid & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1);
    return o;
}
// A burst at the source, not a veil: compact support (nothing beyond the disc whose area is the capped flash fraction) and
// a steep (1 - r/R)^3 falloff, so the mean added light over that disc is peak / 10 and most of it sits near the source.
float3 flash_at(float2 px) {
    const float R = max(prm[1].z, 1.0);
    const float x = saturate(1.0 - length(px - prm[1].xy) / R);
    return prm[0].rgb * (prm[0].w * x * x * x);
}
float4 PSFlash(Vs i) : SV_Target { return float4(flash_at(i.pos.xy), 0); }
// ---- god-ray star burst: a: centre px, radius px, rotation | b: rgb, strength | c: source view z, depth band, seed, shafts
struct SI { float4 a; float4 b; float4 c; };
StructuredBuffer<SI> shafts : register(t3);
struct Vq { float4 pos : SV_Position; nointerpolation uint id : TEXCOORD0; };
static const float2 squad[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};
Vq VSShafts(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const SI s = shafts[iid];
    Vq o;
    o.id = iid;
    o.pos = pixel_clip(s.a.xy + squad[vid] * s.a.z);
    return o;
}
float4 PSShafts(Vq i) : SV_Target {
    const SI s = shafts[i.id];
    const float2 d = i.pos.xy - s.a.xy;
    const float x = length(d) / max(s.a.z, 1.0);
    if (x >= 1.0) discard;
    const float n = s.c.w;
    const float u = ((atan2(d.y, d.x) + s.a.w) / 6.2831853 + 0.5) * n;
    const float k = fmod(floor(u + 0.5) + n, n);                       // the nearest shaft
    const float amp = 0.35 + 0.65 * hash21(float2(k, s.c.z));
    const float len = 0.45 + 0.55 * hash21(float2(k + 7.0, s.c.z));
    const float ray = pow(0.5 + 0.5 * cos(6.2831853 * u), 4.0) * amp;    // narrow soft shafts
    const float fall = pow(saturate(1.0 - x / len), 1.6);               // compact: nothing beyond each shaft's length
    const float core = pow(saturate(1.0 - x * 4.0), 2.0) * 0.5;         // a small hot centre
    // occluded where the scene stands in front of the source between it and this pixel
    float vis = 1.0;
    [unroll] for (int t = 1; t <= 6; ++t) {
        const float2 q = clamp_window(lerp(s.a.xy, i.pos.xy, t / 7.0));
        if (scene_z(int2(q)) < s.c.x - s.c.y) vis -= 0.13;
    }
    if (scene_z(int2(i.pos.xy)) < s.c.x - s.c.y) vis *= 0.35;
    return float4(s.b.rgb * (s.b.w * (ray * fall + core) * saturate(vis)), 0);
}
float3 fetch(float2 px) { return tex1.SampleLevel(lin, clamp_window(px) * tgt.zw, 0).rgb; }
float4 PSCompose(Vs i) : SV_Target {
    const float2 px = i.pos.xy;
    float2 p = px;
    float desat = 0.0;
    if (prm[2].w >= 0.0) {
        const float Rm = max(prm[3].w, 1.0);
        const float r = length(px - prm[4].xy);
        const float front = Rm * prm[2].w;
        const float w = 0.06 * Rm + 2.0;
        const float x = (r - front) / w;
        const float band = exp(-x * x);
        desat = max(r < front ? prm[4].z : 0.0, band * 0.8);
        p += (r > 1e-3 ? (px - prm[4].xy) / r : float2(0, 0)) * (band * prm[4].w * x);
    }
    const float2 kd = prm[2].xy * prm[1].w;
    float3 c = fetch(p - kd) * 0.6 + fetch(p - kd * 1.25) * 0.2 + fetch(p - kd * 0.75) * 0.2;   // offset + a light smear (spread 0.5 kick)
    const float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = lerp(c, l.xxx, saturate(max(desat, prm[2].z * 0.35)));
    c *= lerp(float3(1, 1, 1), prm[3].rgb, prm[2].z);
    c += flash_at(px);
    return float4(c, 1);
}
)HLSL";

class SpfxScreenLayer final : public SpfxLayer {
public:
    const char* name() const override { return "screen"; }
    SpfxLayerId id() const override { return kLayerScreen; }
    uint32_t stages() const override { return kStagePostScene; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device; dev_->AddRef();
        quality_ = ic.quality;
        try {
            root_ = post::make_root(dev_);
            ID3DBlob* vs = post::compile(kScreenShader, "screen", "VSScreen", "vs_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* pf = post::compile(kScreenShader, "screen", "PSFlash", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* pc = post::compile(kScreenShader, "screen", "PSCompose", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            pso_flash_ = post::make_pso(dev_, root_, vs, pf, post::Blend::kAdd, ic.colour_format, ic.msaa);
            pso_compose_ = post::make_pso(dev_, root_, vs, pc, post::Blend::kNone, ic.colour_format, ic.msaa);
            vs->Release(); pf->Release(); pc->Release();
            ID3DBlob* vq = post::compile(kScreenShader, "screen", "VSShafts", "vs_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* pq = post::compile(kScreenShader, "screen", "PSShafts", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            pso_shafts_ = post::make_pso(dev_, root_, vq, pq, post::Blend::kAdd, ic.colour_format, ic.msaa);
            vq->Release(); pq->Release();
            timer_.init(dev_);
        } catch (...) { shutdown(); throw; }
        if (const char* t = std::getenv("GDL_SPFX_TEST_STOPTIME")) test_stop_ = std::atoi(t) != 0;
        if (const char* l = std::getenv("GDL_SPFX_LOG")) log_ = std::atoi(l);
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        mode_ = 0;
        cb_ = CB{};
        n_shafts_ = 0;
        const float W = static_cast<float>(v.width), H = static_cast<float>(v.height);
        if (!f.flash_enabled || !v.height) { stop_start_ = -1e9f; was_stopped_ = false; return; }
        build_shafts(f, v);
        // ---- stop time: ripple on the rising edge, then the cool tint while it lasts
        const bool stopped = f.time_stopped || test_stop_;
        if (stopped && !was_stopped_) {
            stop_start_ = f.game_time;
            ripple_uv_[0] = 0.5f; ripple_uv_[1] = 0.5f;
            const int o = f.time_stop_owner;
            if (o >= 0 && o < 4 && f.heroes[o].present) {
                const SpfxHero& h = f.heroes[o];
                const float c[3] = {h.centre[0], h.centre[1] + 0.4f * h.height, h.centre[2]};
                float vc[3], px, py;
                post::to_view(v, c, vc);
                if (spfx_project(v, vc, px, py)) { ripple_uv_[0] = px / W; ripple_uv_[1] = py / H; }
            }
        }
        if (!stopped && was_stopped_) stop_start_ = -1e9f;
        was_stopped_ = stopped;
        constexpr float kRipple = 10.0f / 60.0f;
        float ripple = -1.0f, tint = f.tint;
        if (stopped) {
            const float age = std::max(0.0f, f.game_time - stop_start_);
            if (age < kRipple) ripple = age / kRipple;
            tint = std::max(tint, 0.18f * std::clamp(age / kRipple, 0.0f, 1.0f));
        }
        // ---- flash: area = f.flash of the screen around its source
        const float flash = std::clamp(f.flash, 0.0f, kCaps[f.quality ? 1 : 0].flash);
        if (flash > 0.002f) {
            const float peak = 0.85f * std::min(1.0f, flash / 0.05f);   // a hot centre; the area falls off fast (flash_at)
            for (int k = 0; k < 3; ++k) cb_.prm[0][k] = std::clamp(0.35f + 0.65f * f.flash_rgb[k], 0.0f, 1.0f);
            cb_.prm[0][3] = peak;
            cb_.prm[1][0] = f.flash_centre[0] * W; cb_.prm[1][1] = f.flash_centre[1] * H;
            cb_.prm[1][2] = std::sqrt(flash * W * H / 3.14159265f);
            mode_ = 1;
        }
        // ---- kick: a few pixels along its direction
        const float kick_px = std::clamp(f.kick, 0.0f, 0.6f) * 0.012f * H;
        float kd[2] = {f.kick_dir[0], f.kick_dir[1]};
        const float kl = std::sqrt(kd[0] * kd[0] + kd[1] * kd[1]);
        if (kl > 0.05f) { kd[0] /= kl; kd[1] /= kl; } else { kd[0] = 0.0f; kd[1] = 1.0f; }
        cb_.prm[1][3] = kick_px;
        cb_.prm[2][0] = kd[0]; cb_.prm[2][1] = kd[1];
        cb_.prm[2][2] = std::clamp(tint, 0.0f, 1.0f);
        cb_.prm[2][3] = ripple;
        for (int k = 0; k < 3; ++k) cb_.prm[3][k] = f.tint > tint * 0.999f && f.tint > 0.0f ? f.tint_rgb[k] : kCool[k];
        cb_.prm[3][3] = 0.75f * std::sqrt(W * W + H * H);
        cb_.prm[4][0] = ripple_uv_[0] * W; cb_.prm[4][1] = ripple_uv_[1] * H;
        cb_.prm[4][2] = 0.5f;
        cb_.prm[4][3] = f.distortion_enabled ? 0.004f * H : 0.0f;
        if (kick_px > 0.5f || cb_.prm[2][2] > 0.002f || ripple >= 0.0f) mode_ = 2;
        if (log_ >= 2 && mode_) std::fprintf(stderr, "spfx screen: mode %d flash %.3f kick %.2f px tint %.2f ripple %.2f\n", mode_, flash, kick_px, cb_.prm[2][2], ripple);
    }

    void record(const SpfxRecordContext& c) override {
        timer_.stamp(c.cmd, c.ctx_index, 0);
        if (n_shafts_) {
            post::PreludeCB pc{};
            post::fill_prelude(pc, *c.view, quality_, static_cast<float>(n_shafts_));
            const D3D12_GPU_VIRTUAL_ADDRESS cba = post::upload_cb(c, pc);
            const D3D12_GPU_VIRTUAL_ADDRESS sb = post::upload_data(c, shaft_, n_shafts_ * static_cast<uint32_t>(sizeof(SI)));
            if (cba && sb) {
                post::restore_view_state(c);
                post::bind_common(c, root_, cba, sb);
                c.cmd->SetPipelineState(pso_shafts_);
                c.cmd->DrawInstanced(6, n_shafts_, 0, 0);
            }
        }
        if (mode_ && (mode_ == 1 || c.copy_scene_colour)) {
            post::fill_prelude(cb_.p, *c.view, quality_, 0.0f);
            const D3D12_GPU_VIRTUAL_ADDRESS cba = post::upload_cb(c, cb_);
            if (cba) {
                const D3D12_GPU_DESCRIPTOR_HANDLE scene = mode_ == 2 ? c.copy_scene_colour(c.user) : D3D12_GPU_DESCRIPTOR_HANDLE{};
                post::restore_view_state(c);
                post::bind_common(c, root_, cba, 0);
                if (mode_ == 2) c.cmd->SetGraphicsRootDescriptorTable(2, scene);
                c.cmd->SetPipelineState(mode_ == 2 ? pso_compose_ : pso_flash_);
                c.cmd->DrawInstanced(3, 1, 0, 0);
            }
        }
        timer_.stamp(c.cmd, c.ctx_index, 1);
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override { timer_.resolve(cmd, ctx); }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override { return timer_.read_ms(q, ctx); }
    void shutdown() override { post::rel(pso_flash_); post::rel(pso_compose_); post::rel(pso_shafts_); post::rel(root_); timer_.release(); post::rel(dev_); }
    ~SpfxScreenLayer() override { shutdown(); }

private:
    struct CB { post::PreludeCB p; float prm[5][4]; };
    static constexpr float kCool[3] = {0.82f, 0.92f, 1.08f};
    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_flash_ = nullptr;
    ID3D12PipelineState* pso_compose_ = nullptr;
    ID3D12PipelineState* pso_shafts_ = nullptr;
    struct SI { float a[4]; float b[4]; float c[4]; };
    static_assert(sizeof(SI) == 48);
    static constexpr uint32_t kMaxShafts = 4;
    SI shaft_[kMaxShafts] = {};
    uint32_t n_shafts_ = 0;
    // Recipe fields shafts (-1 / 0 / 1) and shafts_strength (0..1), read only once the core adds them to SpfxRecipe.
    template <class R> static int recipe_shafts(const R& r) { if constexpr (requires { r.shafts; }) return r.shafts; else return -1; }
    template <class R> static float recipe_shafts_strength(const R& r) { if constexpr (requires { r.shafts_strength; }) return r.shafts_strength; else return 1.0f; }
    // Light / holy W3+ sources of the frame, strongest and youngest first, one per place.
    void build_shafts(const SpfxFrame& f, const SpfxView& v) {
        constexpr float kRise = 3.5f / 60.0f, kFall = 12.0f / 60.0f;
        const float u = f.unit, H = static_cast<float>(v.height);
        struct Cand { float score; uint32_t i; float env, k; };
        Cand cand[kMaxEmitters];
        uint32_t nc = 0;
        for (uint32_t i = 0; i < f.emitter_count; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            if (e.weight < kW3) continue;
            int flag = -1; float k = 1.0f;
            if (e.recipe) {
                if (!(e.recipe->layers & kLayerScreen)) continue;
                flag = recipe_shafts(*e.recipe); k = recipe_shafts_strength(*e.recipe);
            }
            if (flag == 0 || k <= 0.0f || (flag < 0 && e.element != Element::kLight)) continue;
            const float age = e.age;
            const float env = age < kRise ? std::min(1.0f, (age + 1.0f / 60.0f) / kRise) : 1.0f - (age - kRise) / kFall;
            if (env <= 0.0f) continue;
            cand[nc++] = {e.weight * 10.0f - age * 60.0f, i, env, k};
        }
        std::sort(cand, cand + nc, [](const Cand& a, const Cand& b) { return a.score > b.score; });
        float placed[kMaxShafts][3];
        // Bespoke magic potion area blasts get dramatic element-tinted god-ray starbursts across ALL 4 potion elements!
        static constexpr float kMagicShaftRgb[4][3] = {
            {1.00f, 0.66f, 0.28f}, // Fire: blazing solar amber-gold shafts
            {0.58f, 0.88f, 1.00f}, // Electric: crackling cyan-white plasma shafts
            {1.00f, 0.94f, 0.56f}, // Light: radiant cathedral sunburst gold shafts
            {0.56f, 1.00f, 0.42f}, // Acid: luminous toxic emerald-chartreuse shafts
        };
        for (uint32_t m = 0; m < f.magic_site_count && n_shafts_ < kMaxShafts; ++m) {
            const auto& ms = f.magic_sites[m];
            if (ms.mode != 0u || ms.age > 0.72f) continue; // Area blasts: 0.72 s dramatic sunburst
            const float env = ms.age < 0.08f ? std::min(1.0f, (ms.age + 0.02f) / 0.08f)
                                             : std::pow(std::clamp(1.0f - (ms.age - 0.08f) / 0.64f, 0.0f, 1.0f), 1.35f);
            if (env <= 0.02f) continue;
            const float wp[3] = {ms.pos[0], std::max(ms.pos[1], ms.feet[1] + 2.2f), ms.pos[2]};
            float vp[3], px, py;
            post::to_view(v, wp, vp);
            if (!spfx_project(v, vp, px, py)) continue;
            const float rpx = std::min(std::clamp(ms.area_radius * 0.85f, 12.0f, 26.0f) * post::px_per_world(v, vp[2]), 0.44f * H);
            if (rpx < 12.0f) continue;
            std::memcpy(placed[n_shafts_], wp, 12);
            SI& s = shaft_[n_shafts_++];
            s = SI{};
            s.a[0] = px; s.a[1] = py; s.a[2] = rpx;
            const float seed = static_cast<float>(ms.key % 977u);
            s.a[3] = seed * 0.37f + ms.age * (ms.element == 1u ? 1.4f : 0.65f);
            const uint8_t el = ms.element & 3u;
            for (int q = 0; q < 3; ++q) s.b[q] = kMagicShaftRgb[el][q];
            s.b[3] = (el == 2u ? 0.72f : el == 1u ? 0.64f : el == 0u ? 0.62f : 0.56f) * env * (f.quality ? 1.08f : 1.0f);
            s.c[0] = vp[2]; s.c[1] = std::max(ms.radius * 0.65f, 3.0f * u); s.c[2] = seed;
            s.c[3] = (el == 2u ? 16.0f : el == 1u ? 18.0f : 14.0f);
        }
        // Turbo B/C, Combo Finishers, Hammer Chop & Anti-Death Revive: dark-gothic radial god-ray starbursts
        static constexpr float kTurboClassShaft[8][3] = {
            {1.00f, 0.56f, 0.16f}, // 0 Warrior: forged magma gold-orange
            {0.62f, 0.90f, 1.00f}, // 1 Valkyrie: cathedral glacial cyan-silver
            {1.00f, 0.84f, 0.34f}, // 2 Wizard: gilded arcane gold
            {0.44f, 1.00f, 0.54f}, // 3 Archer: sylvan emerald-gold
            {1.00f, 0.62f, 0.18f}, // 4 Dwarf: molten tectonic amber
            {0.76f, 0.88f, 1.00f}, // 5 Knight: cold templar steel-blue
            {0.48f, 1.00f, 0.44f}, // 6 Sorceress: alchemical venom emerald
            {1.00f, 0.72f, 0.94f}, // 7 Jester: carnival arcane magenta-gold
        };
        for (uint32_t t = 0; t < f.turbo_site_count && n_shafts_ < kMaxShafts; ++t) {
            const auto& ts = f.turbo_sites[t];
            // Fire shafts on TurboB (2), TurboC (3), ComboFinisher (6), HammerChop (10), AntiDeathRevive (19)
            const bool is_major = (ts.kind == 3u || ts.kind == 6u || ts.kind == 19u);
            const bool is_med = (ts.kind == 2u || ts.kind == 10u);
            if (!is_major && !is_med) continue;
            const float max_age = is_major ? 0.68f : 0.46f;
            if (ts.age > max_age) continue;
            const float env = ts.age < 0.07f ? std::min(1.0f, (ts.age + 0.02f) / 0.07f)
                                             : std::pow(std::clamp(1.0f - (ts.age - 0.07f) / (max_age - 0.07f), 0.0f, 1.0f), 1.35f);
            if (env <= 0.02f) continue;
            const float wp[3] = {ts.pos[0], std::max(ts.pos[1], ts.feet[1] + 2.2f), ts.pos[2]};
            float vp[3], px, py;
            post::to_view(v, wp, vp);
            if (!spfx_project(v, vp, px, py)) continue;
            const float rpx = std::min(std::clamp(ts.radius * (is_major ? 1.35f : 0.95f), 9.0f, 22.0f) * post::px_per_world(v, vp[2]), (is_major ? 0.38f : 0.26f) * H);
            if (rpx < 10.0f) continue;
            std::memcpy(placed[n_shafts_], wp, 12);
            SI& s = shaft_[n_shafts_++];
            s = SI{};
            s.a[0] = px; s.a[1] = py; s.a[2] = rpx;
            const float seed = static_cast<float>(ts.key % 977u);
            s.a[3] = seed * 0.41f + ts.age * (ts.kind == 19u ? 0.45f : 0.85f);
            const int cls = (ts.char_kind >= 0) ? (ts.char_kind & 7) : 0;
            if (ts.kind == 19u) { s.b[0] = 1.00f; s.b[1] = 0.93f; s.b[2] = 0.54f; }
            else if (ts.kind == 10u) { s.b[0] = 1.00f; s.b[1] = 0.62f; s.b[2] = 0.18f; }
            else { for (int q = 0; q < 3; ++q) s.b[q] = kTurboClassShaft[cls][q]; }
            s.b[3] = (is_major ? 0.58f : 0.38f) * env * std::min(ts.intensity, 1.25f) * (f.quality ? 1.06f : 1.0f);
            s.c[0] = vp[2]; s.c[1] = std::max(ts.radius * 0.55f, 2.6f * u); s.c[2] = seed;
            s.c[3] = (cls == 1 || cls == 5 || ts.kind == 19u) ? 16.0f : 12.0f;
        }
        for (uint32_t c = 0; c < nc && n_shafts_ < kMaxShafts; ++c) {
            const SpfxEmitter& e = f.emitters[cand[c].i];
            bool close_by = false;
            for (uint32_t j = 0; j < n_shafts_; ++j) {
                float d2 = 0; for (int q = 0; q < 3; ++q) { const float d = placed[j][q] - e.centre[q]; d2 += d * d; }
                if (d2 < (2.5f * u) * (2.5f * u)) close_by = true;
            }
            if (close_by) continue;
            float px, py;
            if (!spfx_project(v, e.view_centre, px, py)) continue;
            const uint8_t w = std::min<uint8_t>(e.weight, kW4);
            const float rpx = std::min(kBudget[w].light_radius * u * 0.8f * post::px_per_world(v, e.view_centre[2]), 0.35f * H);
            if (rpx < 8.0f) continue;
            std::memcpy(placed[n_shafts_], e.centre, 12);
            SI& s = shaft_[n_shafts_++];
            s = SI{};
            s.a[0] = px; s.a[1] = py; s.a[2] = rpx;
            const float seed = static_cast<float>(e.id % 977u);
            s.a[3] = seed * 0.37f + e.age * 0.5f;                                   // slow turn
            const fxa::ElementTone& tone = fxa::element_tone(e.element == Element::kNone ? Element::kLight : e.element);
            float rim[3]; std::memcpy(rim, e.palette.rim, 12);
            const float mx = std::max({rim[0], rim[1], rim[2], 1e-3f});
            for (int q = 0; q < 3; ++q) {
                const float col = 0.5f * rim[q] / mx + 0.5f * tone.rgb[q];
                s.b[q] = col + (1.0f - col) * 0.35f;
            }
            s.b[3] = 0.8f * cand[c].env * std::max(0.6f, e.scale) * cand[c].k * (w >= kW4 ? 1.15f : 1.0f);
            s.c[0] = e.view_centre[2]; s.c[1] = std::max(e.radius, u); s.c[2] = seed; s.c[3] = 14.0f;
        }
        if (log_ >= 2 && n_shafts_) std::fprintf(stderr, "spfx screen: %u shaft bursts\n", n_shafts_);
    }
    post::Timer timer_;
    CB cb_{};
    int mode_ = 0;               // 0 nothing, 1 flash (additive), 2 compose (kick / stop time, flash included)
    bool was_stopped_ = false, test_stop_ = false;
    float stop_start_ = -1e9f;
    float ripple_uv_[2] = {0.5f, 0.5f};
    uint8_t quality_ = 0;
    int log_ = 0;
};

inline std::unique_ptr<SpfxLayer> make_spfx_layer_screen() { return std::make_unique<SpfxScreenLayer>(); }

} // namespace gdl::spfx
