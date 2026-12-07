#pragma once
// special_fx layer L4: ribbon trails (docs/EFFECTS_OVERHAUL_PLAN.md §4D, §6.3). Camera-facing strips built on the CPU from
// each moving effect's position history (SpfxEmitter::history, up to kTrail = 12 samples, newest first): projectiles
// (thrown shots, magic-shot potions, super shot, boss-gauntlet and phoenix shots) and the thrown props of turbo A. Soft
// additive light from the effect's own palette (hot core in the middle, rim colour at the edges, a thin slot accent at the
// very edge), soft against the scene depth, fading along its length and with the budget scale. One dynamic vertex buffer
// (the upload ring) and one draw for every ribbon of the frame. The original STREAK and the projectile draw unchanged
// underneath. Stage: kStageAfterParticles.
//
// Team-combo energy tether (§4B) in the same buffer and draw: while a team combo runs (the starter in COMBOACT1..3,
// 0x47..0x49, until the partner's combo action 0x6F..0x7A ends, i.e. it has landed) an animated strip joins the two heroes
// at chest height, coloured from the starter's element at its end to the partner's at the other (owned combo-art palette,
// corrected by the element tone of spfx_particles_kinds.h), with a slight sag and an electric wobble (the Jester: a cartoon
// zig-zag); it fades in over 4 frames and out over 6, W3 width and brightness. Pair: the partner in a combo action nearest
// to the starter, else (setup) the nearest hero within 8 u. Recipe of the starter's combo art: tether 0 / the L4 bit off
// switch it off, tether_width scales it.

#include "spfx_post_common.h"
#include "spfx_classify.h"
#include "spfx_particles_kinds.h"

#include <cstdlib>
#include <memory>
#include <vector>

namespace gdl::spfx {

inline const char* const kRibbonShader = R"HLSL(
struct RV { float4 pos_v; float4 uvs; float4 core; float4 rim; };   // view pos, u; (v, alpha, accent b, -); core rgb, accent r; rim rgb, accent g
StructuredBuffer<RV> verts : register(t3);
struct Vs { float4 pos : SV_Position; float3 vp : TEXCOORD0; float2 va : TEXCOORD1; float3 core : TEXCOORD2; float3 rim : TEXCOORD3; float3 acc : TEXCOORD4; };
Vs VSRibbon(uint vid : SV_VertexID) {
    const RV r = verts[vid];
    Vs o;
    o.pos = project(r.pos_v.xyz);
    o.vp = r.pos_v.xyz;
    o.va = r.uvs.xy;
    o.core = r.core.rgb; o.rim = r.rim.rgb;
    o.acc = float3(r.core.a, r.rim.a, r.uvs.z);
    return o;
}
float4 PSRibbon(Vs i) : SV_Target {
    const float v = abs(i.va.x);
    const float a = i.va.y;
    if (a <= 0.002 || v >= 1.0) return 0;
    // soft against the scene: fades where the strip cuts into the floor or a wall, hidden behind it
    const float zs = scene_z(int2(i.pos.xy));
    const float soft = max(0.15, 0.05 * i.vp.z);
    const float depth_fade = saturate((zs - i.vp.z) / soft + 0.5);
    const float core_w = pow(saturate(1.0 - v), 3.0);
    float3 c = lerp(i.rim, i.core, core_w);
    // the slot accent only at the very edge (a hint of who threw it)
    const float edge = smoothstep(0.72, 0.95, v) * (1.0 - smoothstep(0.95, 1.0, v));
    c = lerp(c, i.acc * max(max(c.r, c.g), c.b), edge * 0.35);
    const float profile = pow(saturate(1.0 - v * v), 1.5);
    return float4(c * (profile * a * depth_fade), 0.0);
}
)HLSL";

class SpfxRibbonLayer final : public SpfxLayer {
public:
    const char* name() const override { return "ribbons"; }
    SpfxLayerId id() const override { return kLayerRibbons; }
    uint32_t stages() const override { return kStageAfterParticles; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device; dev_->AddRef();
        quality_ = ic.quality;
        try {
            root_ = post::make_root(dev_);
            ID3DBlob* vs = post::compile(kRibbonShader, "ribbon", "VSRibbon", "vs_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* ps = post::compile(kRibbonShader, "ribbon", "PSRibbon", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            pso_ = post::make_pso(dev_, root_, vs, ps, post::Blend::kAdd, ic.colour_format, ic.msaa);
            vs->Release(); ps->Release();
            timer_.init(dev_);
        } catch (...) { shutdown(); throw; }
        verts_.reserve(kMaxRibbons * kTrail * 6);
        if (const char* l = std::getenv("GDL_SPFX_LOG")) log_ = std::atoi(l);
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        verts_.clear();
        ribbons_ = 0;
        const std::array<SpfxHero, 4>& heroes = hold_.get(f);
        for (uint32_t i = 0; i < f.emitter_count && ribbons_ < kMaxRibbons; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            if (wants_ribbon(f, heroes, e)) build(f, v, e, f.unit);
        }
        const uint32_t before = static_cast<uint32_t>(verts_.size());
        build_tethers(f, v, heroes);
        if (log_ >= 2 && (ribbons_ || tethers_))
            std::fprintf(stderr, "spfx ribbons: %u ribbons, %u tethers, %zu vertices (%u tether)\n", ribbons_ - tethers_, tethers_, verts_.size(),
                         static_cast<uint32_t>(verts_.size()) - before);
    }

    void record(const SpfxRecordContext& c) override {
        timer_.stamp(c.cmd, c.ctx_index, 0);
        if (!verts_.empty()) {
            post::PreludeCB cb{};
            post::fill_prelude(cb, *c.view, quality_, static_cast<float>(ribbons_));
            const D3D12_GPU_VIRTUAL_ADDRESS cba = post::upload_cb(c, cb);
            const D3D12_GPU_VIRTUAL_ADDRESS vb = post::upload_data(c, verts_.data(), static_cast<uint32_t>(verts_.size() * sizeof(RV)));
            if (cba && vb) {
                post::bind_common(c, root_, cba, vb);
                c.cmd->SetPipelineState(pso_);
                c.cmd->DrawInstanced(static_cast<UINT>(verts_.size()), 1, 0, 0);
            }
        }
        timer_.stamp(c.cmd, c.ctx_index, 1);
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override { timer_.resolve(cmd, ctx); }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override { return timer_.read_ms(q, ctx); }
    void shutdown() override { post::rel(pso_); post::rel(root_); timer_.release(); post::rel(dev_); }
    ~SpfxRibbonLayer() override { shutdown(); }

private:
    struct RV { float pos_v[4]; float uvs[4]; float core[4]; float rim[4]; };
    static_assert(sizeof(RV) == 64);
    static constexpr uint32_t kMaxRibbons = 48;
    static constexpr float kMaxStep = 3.0f;    // u: the longest history step a ribbon joins
    static constexpr float kMaxSpeed = 60.0f;  // u/s: faster steps are a reset / re-spawn / another object, never flight
                                               // (fxcore4: 40 -> 60, the Archer arrow / Jester bomb fly at 40.1..41.5 u/s)

    // Projectiles and thrown props: moving fast, a history, weight W1+. Turbo props only for turbo A (tier 1) once they are
    // away from the thrower; power-up art only for the phoenix / familiar shots (W1); combo props never (L7 echoes the
    // launched partner instead).
    // Recipe (docs/spfx_recipes.md): the L4 bit and ribbon 0 switch it off, ribbon 1 forces it on for any moving effect
    // (W1 and up, clamped by the core); -1 keeps the rules below.
    static bool wants_ribbon(const SpfxFrame& f, const std::array<SpfxHero, 4>& heroes, const SpfxEmitter& e) {
        if (e.recipe && (!(e.recipe->layers & kLayerRibbons) || e.recipe->ribbon == 0)) return false;
        if (e.source != 0 || e.history_count < 2 || !(e.flags & kEmitterMoving) || e.weight < kW1) return false;
        if (e.recipe && e.recipe->ribbon > 0) return true;
        switch (e.category) {
        case Category::kShot: case Category::kMagic: break;
        case Category::kTurbo: if (e.tier != 1) return false; break;
        case Category::kPowerUp: if (e.weight != kW1) return false; break;
        default: return false;
        }
        const float sp2 = e.velocity[0] * e.velocity[0] + e.velocity[1] * e.velocity[1] + e.velocity[2] * e.velocity[2];
        if (sp2 < (4.0f * f.unit) * (4.0f * f.unit)) return false;            // slower than 4 u/s: not a flying effect
        if (e.owner >= 0 && e.owner < 4 && e.category != Category::kShot && e.category != Category::kMagic) {
            const SpfxHero& h = heroes[e.owner];
            float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = e.centre[k] - h.centre[k]; d2 += d * d; }
            const float reach = std::max(2.0f * f.unit, 1.0f * h.height);
            if (d2 < reach * reach) return false;
        }
        return true;
    }

    // ---- team-combo tether
    static bool combo_start(int32_t a) { return a >= 0x47 && a <= 0x49; }
    static bool combo_partner(int32_t a) { return a >= 0x6F && a <= 0x7A; }
    struct Tether { bool used = false; int partner = -1; float start = 0, end = -1; };
    // colour of one end: the hero's own combo art (its palette rim) corrected by its element tone, else the tone itself
    static void end_colour(const SpfxFrame& f, int p, const SpfxHero& h, float rgb[3]) {
        const Element el = class_element(h.cls);
        const fxa::ElementTone& t = fxa::element_tone(el);
        if (h.cls == kJester || t.strength <= 0.0f) post::class_element_rgb(h.cls, rgb);
        else std::memcpy(rgb, t.rgb, 12);
        for (uint32_t i = 0; i < f.emitter_count; ++i) {
            const SpfxEmitter& e = f.emitters[i];
            if (e.owner != p || e.category != Category::kCombo || !e.palette.valid) continue;
            const float k = h.cls == kJester ? 0.5f : 1.0f - t.strength * 0.6f;   // the art first, pulled towards the element
            for (int c = 0; c < 3; ++c) rgb[c] = std::clamp(e.palette.rim[c] * k + rgb[c] * (1.0f - k), 0.0f, 1.0f);
            break;
        }
        const float mx = std::max({rgb[0], rgb[1], rgb[2], 1e-3f});
        for (int c = 0; c < 3; ++c) rgb[c] /= mx;
    }
    void build_tethers(const SpfxFrame& f, const SpfxView& v, const std::array<SpfxHero, 4>& heroes) {
        tethers_ = 0;
        const float now = f.game_time, u = f.unit;
        constexpr float kIn = 4.0f / 60.0f, kOut = 6.0f / 60.0f;
        for (int s = 0; s < 4; ++s) {
            Tether& t = tether_[s];
            const SpfxHero& a = heroes[s];
            if (t.used && now < t.start - 1e-3f) t = Tether{};                 // time went back
            int p = -1;
            if (a.present && combo_start(a.action)) {
                float best = 1e30f;
                for (int pass = 0; pass < 2 && p < 0; ++pass)
                    for (int q = 0; q < 4; ++q) {
                        const SpfxHero& b = heroes[q];
                        if (q == s || !b.present || (pass == 0 && !combo_partner(b.action))) continue;
                        float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = b.centre[k] - a.centre[k]; d2 += d * d; }
                        if (pass == 1 && d2 > (8.0f * u) * (8.0f * u)) continue;
                        if (d2 < best) { best = d2; p = q; }
                    }
            } else if (t.used && t.end < 0.0f && a.present && t.partner >= 0 && heroes[t.partner].present && combo_partner(heroes[t.partner].action)) {
                p = t.partner;                                                  // the partner is still flying: until it lands
            }
            if (p >= 0) {
                if (!t.used || t.end >= 0.0f || t.partner != p) { t = Tether{}; t.used = true; t.partner = p; t.start = now; }
            } else if (t.used && t.end < 0.0f) t.end = now;
            if (!t.used) continue;
            float fade = std::clamp((now - t.start) / kIn, 0.0f, 1.0f);
            if (t.end >= 0.0f) {
                fade *= 1.0f - std::clamp((now - t.end) / kOut, 0.0f, 1.0f);
                if (now - t.end >= kOut) { t = Tether{}; continue; }
            }
            if (fade <= 0.0f || ribbons_ >= kMaxRibbons) continue;
            const SpfxHero& b = heroes[t.partner];
            if (!a.present || !b.present) continue;
            // recipe of the starter's combo art
            float width_k = 1.0f;
            bool off = false;
            for (uint32_t i = 0; i < f.emitter_count; ++i) {
                const SpfxEmitter& e = f.emitters[i];
                if (e.owner != s || e.category != Category::kCombo || !e.recipe) continue;
                if (!(e.recipe->layers & kLayerRibbons) || e.recipe->tether == 0) off = true;
                width_k = e.recipe->tether_width;
                break;
            }
            if (off) continue;
            build_tether(f, v, s, a, t.partner, b, fade, width_k, u);
        }
    }
    void build_tether(const SpfxFrame& f, const SpfxView& v, int si, const SpfxHero& a, int pi, const SpfxHero& b, float fade, float width_k, float u) {
        const bool jester = a.cls == kJester || b.cls == kJester;
        const int n = jester ? 36 : 24;
        const float ha = a.height > 0.1f && a.height < 100.0f ? a.height : 2.0f * u, hb = b.height > 0.1f && b.height < 100.0f ? b.height : 2.0f * u;
        const float pa[3] = {a.centre[0], a.centre[1] + kChest * ha, a.centre[2]}, pb[3] = {b.centre[0], b.centre[1] + kChest * hb, b.centre[2]};
        float len = 0; for (int k = 0; k < 3; ++k) len += (pb[k] - pa[k]) * (pb[k] - pa[k]);
        len = std::sqrt(len);
        if (len < 0.3f * u) return;
        float ca[3], cb[3];
        end_colour(f, si, a, ca); end_colour(f, pi, b, cb);
        const float T = f.game_time;
        const float flick = jester ? 1.0f : 0.85f + 0.15f * std::sin(T * 47.0f) * std::sin(T * 29.0f);
        const float gain = 0.9f * fade * flick * (quality_ ? 1.15f : 1.0f);                    // W3 brightness (kGain[W3])
        const float width = 0.32f * u * 0.8f * width_k;                                       // W3 width (kWidth[W3])
        const uint32_t jitter = static_cast<uint32_t>(T * 20.0f);                             // new electric jitter every 3 frames
        float pts[37][3], side[37][3];
        for (int k = 0; k <= n; ++k) {
            const float t = static_cast<float>(k) / n;
            float w[3];
            for (int c = 0; c < 3; ++c) w[c] = pa[c] + (pb[c] - pa[c]) * t;
            w[1] -= 0.06f * len * 4.0f * t * (1.0f - t);                                      // sag
            post::to_view(v, w, pts[k]);
        }
        for (int k = 0; k <= n; ++k) {                                                        // camera-facing side
            const float* p0 = pts[k > 0 ? k - 1 : 0];
            const float* p1 = pts[k < n ? k + 1 : n];
            const float d[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
            const float* p = pts[k];
            float sd[3] = {d[1] * p[2] - d[2] * p[1], d[2] * p[0] - d[0] * p[2], d[0] * p[1] - d[1] * p[0]};
            const float l = std::sqrt(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]);
            if (l < 1e-6f) { sd[0] = 0; sd[1] = 1; sd[2] = 0; } else for (float& x : sd) x /= l;
            std::memcpy(side[k], sd, 12);
        }
        for (int k = 1; k < n; ++k) {                                                         // wobble / zig-zag, zero at the ends
            const float t = static_cast<float>(k) / n;
            const float env = std::sin(3.14159265f * t);
            float wave;
            if (jester) {
                const float ph = t * 6.0f + T * 1.5f;
                wave = 4.0f * std::fabs(ph - std::floor(ph) - 0.5f) - 1.0f;                   // triangle: a cartoon zig-zag
                wave *= 1.6f;
            } else {
                const uint32_t hsh = (jitter * 747796405u + static_cast<uint32_t>(k) * 2891336453u) >> 9;
                const float rnd = static_cast<float>(hsh & 1023u) / 511.5f - 1.0f;
                wave = 0.6f * std::sin(6.2831853f * 3.0f * t + 9.0f * T) + 0.4f * std::sin(6.2831853f * 7.0f * t - 14.0f * T) + 0.35f * rnd;
            }
            const float amp = 0.10f * u * env * wave;
            for (int c = 0; c < 3; ++c) pts[k][c] += side[k][c] * amp;
        }
        for (int k = 0; k <= n; ++k) if (pts[k][2] <= v.near_z * 1.5f) return;
        auto vert = [&](int k, float sgn) {
            const float t = static_cast<float>(k) / n;
            RV r{};
            const float end = std::min(1.0f, std::min(t, 1.0f - t) * 10.0f + 0.4f);     // a softer join at each hero
            for (int c = 0; c < 3; ++c) r.pos_v[c] = pts[k][c] + side[k][c] * width * sgn;
            r.pos_v[3] = t;
            r.uvs[0] = sgn; r.uvs[1] = end;
            float col[3];
            for (int c = 0; c < 3; ++c) col[c] = ca[c] + (cb[c] - ca[c]) * t;
            for (int c = 0; c < 3; ++c) { r.core[c] = (0.55f * col[c] + 0.45f) * gain; r.rim[c] = col[c] * gain * 0.85f; }
            r.core[3] = col[0]; r.rim[3] = col[1]; r.uvs[2] = col[2];
            verts_.push_back(r);
        };
        for (int k = 0; k < n; ++k) {
            vert(k, -1); vert(k, 1); vert(k + 1, 1);
            vert(k, -1); vert(k + 1, 1); vert(k + 1, -1);
        }
        ++ribbons_; ++tethers_;
    }

    void build(const SpfxFrame& f, const SpfxView& v, const SpfxEmitter& e, float u) {
        const uint8_t w = std::min<uint8_t>(e.weight, kW4);
        // length in time: light shots short, heavy bolts long; never longer than the history
        static constexpr float kLife[kWeightCount] = {0.15f, 0.22f, 0.26f, 0.30f, 0.34f};
        static constexpr float kGain[kWeightCount] = {0.4f, 0.7f, 0.8f, 0.9f, 1.0f};
        static constexpr float kWidth[kWeightCount] = {0.12f, 0.20f, 0.26f, 0.32f, 0.38f};   // u
        // recipe shape: length = share of the default history time, width multiplier (both already clamped)
        const float life = kLife[w] * (e.recipe ? std::max(e.recipe->ribbon_length, 0.05f) : 1.0f);
        float pts[kTrail + 1][3], age[kTrail + 1];
        uint32_t n = 0;
        post::to_view(v, e.centre, pts[n]); age[n++] = 0.0f;
        for (uint32_t k = 0; k < e.history_count && n < kTrail + 1; ++k) {
            const float a = f.game_time - e.history_time[k];
            if (a < 1e-4f) continue;                                           // the head sample
            float p[3]; post::to_view(v, e.history[k], p);
            const float* q = pts[n - 1];
            const float d2 = (p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]);
            if (d2 < 1e-6f) continue;
            // a new history is never joined to an old one: stop at a jump of more than 3 u in one step (a reused object or
            // node, a projectile re-spawned at the hand) or at a gap of more than 0.1 s in the samples
            const float step_dt = std::max(a - age[n - 1], 1e-4f);
            if (d2 > (kMaxStep * u) * (kMaxStep * u) || step_dt > 0.1f || d2 > (kMaxSpeed * u * step_dt) * (kMaxSpeed * u * step_dt)) break;
            std::memcpy(pts[n], p, 12); age[n++] = a;
            if (a >= life) break;
        }
        if (n < 2) return;
        if (age[n - 1] > life) {                                               // cut at the life length
            const float t = (life - age[n - 2]) / std::max(1e-5f, age[n - 1] - age[n - 2]);
            for (int c = 0; c < 3; ++c) pts[n - 1][c] = pts[n - 2][c] + (pts[n - 1][c] - pts[n - 2][c]) * t;
            age[n - 1] = life;
        }
        for (uint32_t k = 0; k < n; ++k) if (pts[k][2] <= v.near_z * 1.5f) return;   // through the camera: none
        if (log_ >= 3) {
            float mx = 0; for (uint32_t k = 1; k < n; ++k) { float d2 = 0; for (int c = 0; c < 3; ++c) d2 += (pts[k][c] - pts[k - 1][c]) * (pts[k][c] - pts[k - 1][c]); mx = std::max(mx, d2); }
            std::fprintf(stderr, "spfx ribbon: emitter %016llx %s %u points, longest step %.2f u, speed %.1f u/s\n", static_cast<unsigned long long>(e.id), category_name(e.category), n, std::sqrt(mx) / u, std::sqrt(e.velocity[0] * e.velocity[0] + e.velocity[1] * e.velocity[1] + e.velocity[2] * e.velocity[2]) / u);
        }
        const float width = std::clamp(0.6f * e.radius, kWidth[w] * u * 0.6f, kWidth[w] * u * 1.4f) * (e.recipe ? e.recipe->ribbon_width : 1.0f);
        // (fxcore4) ribbon_min_px: the full width never below ribbon_min_px pixels at 1080p (x the budget scale, so it yields
        // when the caps bind); half-width in view units = half the pixels x z / (pixels per unit x z)
        const float ppw_k = v.vproj[1] * static_cast<float>(v.height) / std::max(v.game_h, 1.0f);
        const float min_half = e.recipe && e.recipe->ribbon_min_px > 0.0f && ppw_k > 0.0f
                                   ? 0.5f * e.recipe->ribbon_min_px * (static_cast<float>(v.height) / 1080.0f) * std::min(1.0f, e.scale) / ppw_k : 0.0f;
        // (fxcore4) x move_share: the ribbons of one move (a 3WAY / 5WAY volley) share one ribbon budget (single pieces: 1)
        const float gain = kGain[w] * e.scale * (0.55f + 0.45f * e.intensity) * (quality_ ? 1.15f : 1.0f) * std::clamp(e.move_share, 0.0f, 1.0f);
        if (gain < 0.02f) return;
        float core[3], rim[3];
        for (int c = 0; c < 3; ++c) {
            core[c] = std::clamp(e.palette.core[c], 0.0f, 1.0f) * gain;
            rim[c] = std::clamp(e.palette.rim[c], 0.0f, 1.0f) * gain * 0.85f;
        }
        // camera-facing side per point: perpendicular to the tangent and to the view ray
        float side[kTrail + 1][3];
        for (uint32_t k = 0; k < n; ++k) {
            const float* a = pts[k > 0 ? k - 1 : 0];
            const float* b = pts[k + 1 < n ? k + 1 : n - 1];
            const float t[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float* p = pts[k];
            float s[3] = {t[1] * p[2] - t[2] * p[1], t[2] * p[0] - t[0] * p[2], t[0] * p[1] - t[1] * p[0]};
            const float l = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
            if (l < 1e-6f) { s[0] = 0; s[1] = 1; s[2] = 0; } else for (float& x : s) x /= l;
            std::memcpy(side[k], s, 12);
        }
        auto vert = [&](uint32_t k, float sgn) {
            RV r{};
            const float tu = age[k] / life;                                   // 0 head .. 1 tail
            float wk = width * (1.0f - 0.75f * tu) * (k == 0 ? 0.8f : 1.0f);
            if (min_half > 0.0f) wk = std::max(wk, min_half * pts[k][2] * (1.0f - 0.5f * tu));
            for (int c = 0; c < 3; ++c) r.pos_v[c] = pts[k][c] + side[k][c] * wk * sgn;
            r.pos_v[3] = tu;
            r.uvs[0] = sgn; r.uvs[1] = std::pow(1.0f - tu, 1.6f) * (k == 0 ? 0.85f : 1.0f);
            std::memcpy(r.core, core, 12); std::memcpy(r.rim, rim, 12);
            r.core[3] = e.accent[0]; r.rim[3] = e.accent[1]; r.uvs[2] = e.accent[2];
            verts_.push_back(r);
        };
        for (uint32_t k = 0; k + 1 < n; ++k) {
            vert(k, -1); vert(k, 1); vert(k + 1, 1);
            vert(k, -1); vert(k + 1, 1); vert(k + 1, -1);
        }
        ++ribbons_;
    }

    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_ = nullptr;
    post::Timer timer_;
    post::HeroHold hold_;
    std::vector<RV> verts_;
    uint32_t ribbons_ = 0;
    uint8_t quality_ = 0;
    int log_ = 0;
    Tether tether_[4];
    uint32_t tethers_ = 0;
    static constexpr float kChest = 0.45f;    // chest height above the hero centre (+0x44), share of the body height
};

inline std::unique_ptr<SpfxLayer> make_spfx_layer_ribbons() { return std::make_unique<SpfxRibbonLayer>(); }

} // namespace gdl::spfx
