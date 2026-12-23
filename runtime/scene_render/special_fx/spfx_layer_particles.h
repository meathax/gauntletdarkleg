#pragma once
// special_fx layer L3: particles (docs/EFFECTS_OVERHAUL_PLAN.md §3, §5, §6.3; owned by fxlayers_a).
//
// Every live emitter of the frame spawns element particles (spfx_particles_kinds.h) on its own sample points (the source
// mesh vertices), inheriting the emitter's velocity and its timing: W0 / W1 emit a rate (particles per second), W2..W4 a
// burst per hit spread over the first 0.25 s, then a light trickle while the art lasts. Counts come only from the weight
// budget of §3 (standard / high) times the core's scale (caps, 1/sqrt(rate) streams, coverage); the layer adds the live
// pool cap. Electric arcs strobe at most twice per event and twice per second for streams.
//
// GPU: one compute pass (emission + motion) over a pooled ring buffer and ONE instanced draw for all kinds (premultiplied
// "over"; additive kinds carry no alpha, so the whole set is one blend group); soft against scene depth, fog, lit by the
// scene key light, the ambient and the special_fx L2 lights; the reactive mask through mask(). Pool: the gpu_fx particle
// caps (8192 / 24576) when gpu_fx is on, else 4096 — the layer's own buffer, so gpu_fx stays byte-identical.
// Nothing runs while nothing is alive.

#include "spfx_api.h"
#include "../scene_pso.h"
#include "spfx_colorlog.h"
#include "spfx_particles_kinds.h"
#include "spfx_particles_shaders.h"
#include "spfx_particles_util.h"

#include <algorithm>
#include <array>
#include <chrono>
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

struct GroupGpu {            // HLSL Group, 112 bytes
    float pos_radius[4];
    float vel_speed[4];
    uint32_t col[4];
    float slv[4];
    uint32_t idx[4];
    float dir[4];
    float ext[4];            // floor height, disc radius, disc inner fraction, mode (1 disc, 2 flat motion)
};
static_assert(sizeof(GroupGpu) == 112);

struct PartCB {              // HLSL PartCB
    float vrow[3][4];
    float vproj[4], scr[4], tgt[4], tm[4], misc[4], upv[4];
    uint32_t cnt[4];
    float lights[32][4];
};
static_assert(sizeof(PartCB) == 10 * 16 + 512);

struct KindCB { KindGpu kinds[32]; float rects[96][4]; };   // HLSL KindCB
static_assert(kKindCount <= 32);
inline constexpr uint32_t kFlameBurstCount = 3;   // flame_burst sprites per event (arc_burst: 1; electric also gets arc strobes)

class ParticleLayer final : public SpfxLayer {
public:
    const char* name() const override { return "particles"; }
    SpfxLayerId id() const override { return kLayerParticles; }
    uint32_t stages() const override { return kStageAfterParticles; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device;
        dev_->AddRef();
        quality_ = ic.quality;
        pool_ = ic.gpu_fx ? kCaps[quality_ ? 1 : 0].particles : 4096u;
        if (const char* e = std::getenv("GDL_SPFX_POOL")) if (std::atoi(e) >= 256) pool_ = static_cast<uint32_t>(std::atoi(e));
        cap_ = std::min<uint32_t>(pool_, kCaps[quality_ ? 1 : 0].particles);
        log_ = std::getenv("GDL_SPFX_LOG") ? std::atoi(std::getenv("GDL_SPFX_LOG")) : 0;
        if (const char* r = std::getenv("GDL_SPFX_TEST_REBURST")) reburst_ = static_cast<float>(std::atof(r));
        try {
            if (!atlas_.load(dev_, "particles.png", 1024)) { std::fprintf(stderr, "special_fx particles: assets/fx/particles.png not found\n"); release(); return false; }
            build_root();
            const std::string cache = ic.shader_cache_dir ? ic.shader_cache_dir : "";
            ID3DBlob* cs = compile(kSpfxParticleShader, "spfx_part", "CSSpawnSim", "cs_5_0", ic.msaa, cache);
            ID3DBlob* cl = compile(kSpfxParticleShader, "spfx_part", "CSClear", "cs_5_0", ic.msaa, cache);
            D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
            cd.pRootSignature = root_;
            cd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
            const HRESULT h1 = gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_sim_));
            cd.CS = {cl->GetBufferPointer(), cl->GetBufferSize()};
            const HRESULT h2 = gdl::pso::create_compute(dev_, &cd, GDL_PSO_SITE, reinterpret_cast<void**>(&pso_clear_));
            cs->Release(); cl->Release();
            check(h1, "particle sim pipeline"); check(h2, "particle clear pipeline");
            ID3DBlob* vs = compile(kSpfxParticleShader, "spfx_part", "VSPart", "vs_5_0", ic.msaa, cache);
            ID3DBlob* ps = compile(kSpfxParticleShader, "spfx_part", "PSPart", "ps_5_0", ic.msaa, cache);
            ID3DBlob* pm = compile(kSpfxParticleShader, "spfx_part", "PSPartMask", "ps_5_0", ic.msaa, cache);
            pso_draw_ = graphics(vs, ps, ic.colour_format, ic.msaa, false);
            pso_mask_ = graphics(vs, pm, ic.mask_format, 1, true);
            vs->Release(); ps->Release(); pm->Release();
            pool_res_ = committed(dev_, buffer_desc(static_cast<uint64_t>(pool_) * 64u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
                                  D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, "particle pool");
            kind_cb_ = committed(dev_, buffer_desc((sizeof(KindCB) + 255) & ~size_t(255)), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "particle kinds");
            KindCB* k = nullptr;
            check(kind_cb_->Map(0, nullptr, reinterpret_cast<void**>(&k)), "Map kinds");
            std::memset(k, 0, sizeof(KindCB));
            for (int i = 0; i < kKindCount; ++i) k->kinds[i] = kKinds[i].gpu;
            std::memcpy(k->rects, kRects, sizeof kRects);
            kind_cb_->Unmap(0, nullptr);
            timer_.init(dev_);
        } catch (...) { release(); throw; }
        if (log_ >= 1) std::fprintf(stderr, "special_fx particles: pool %u (cap %u, %s), atlas %u px (%.1f MB)\n", pool_, cap_, ic.gpu_fx ? "gpu_fx caps" : "own pool",
                                    atlas_.width(), atlas_.bytes() / 1048576.0);
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        const auto t0 = std::chrono::steady_clock::now();
        groups_.clear(); samples_.clear(); new_total_ = 0;
        clog_ = spfx_color_log(); clog_frame_ = f.frame; clog_base_ = f.emitters.data();   // (fxcore5) colour log
        float dt = f.dt;
        if (!(dt > 0.0f) && test_dt() > 0.0f) dt = test_dt();
        time_ += dt;
        const float spawn_dt = f.spawn_dt > 0.0f ? f.spawn_dt : dt;   // later split-screen panes: dt is 0, emission is not
        unit_ = f.unit;
        view_h_ = static_cast<float>(std::max(1u, v.height));
        ppw_k_ = v.vproj[1] * view_h_ / std::max(v.game_h, 1.0f);   // (fxcore4) target pixels per world unit x view z
        // live estimate (CPU mirror of the pool): batches still inside their longest life
        uint32_t live = 0;
        for (auto it = batches_.begin(); it != batches_.end();) {
            if (time_ - it->t > it->life) it = batches_.erase(it);
            else { live += it->n; ++it; }
        }
        const float room = static_cast<float>(cap_ > live ? cap_ - live : 0u);
        if (spawn_dt > 0.0f && room > 0.0f) {
            for (uint32_t i = 0; i < f.emitter_count && groups_.size() + 8 <= kMaxGroups; ++i) emit(f, f.emitters[i], spawn_dt);
            // the pool cap: never more new particles than the room left (lower weights lose first, as in the core scaler)
            if (static_cast<float>(new_total_) > room) {
                const float k = room / static_cast<float>(new_total_);
                uint32_t first = 0;
                std::vector<GroupGpu>& kept = kept_;   // member scratch: no allocation per frame
                kept.clear();
                for (GroupGpu& g : groups_) {
                    const uint32_t n = static_cast<uint32_t>(std::floor(g.idx[1] * k));
                    if (!n) continue;
                    g.idx[0] = first; g.idx[1] = n; first += n;
                    kept.push_back(g);
                }
                groups_.swap(kept);
                new_total_ = first;
            }
        }
        if (clog_) std::fflush(clog_);
        if (new_total_) {
            float life = 0.0f;
            for (const GroupGpu& g : groups_) life = std::max(life, g.slv[1] * 1.3f);
            batches_.push_back({time_, new_total_, life});
            live_until_ = std::max(live_until_, time_ + life);
        }
        // forget emitters not seen for a while
        if ((++frames_ & 63u) == 0)
            for (auto it = tracks_.begin(); it != tracks_.end();) it = (frames_ - it->second.seen > 120u) ? tracks_.erase(it) : std::next(it);
        // constants
        PartCB& c = cb_;
        c = PartCB{};
        std::memcpy(c.vrow, v.view, sizeof c.vrow);
        std::memcpy(c.vproj, v.vproj, 16);
        c.scr[0] = v.game_w; c.scr[1] = v.game_h; c.scr[2] = v.near_z;
        c.tgt[0] = static_cast<float>(v.width); c.tgt[1] = static_cast<float>(v.height);
        c.tgt[2] = 1.0f / std::max(1u, v.width); c.tgt[3] = 1.0f / std::max(1u, v.height);
        c.tm[0] = v.jitter[0]; c.tm[1] = v.jitter[1]; c.tm[2] = time_; c.tm[3] = dt;
        c.misc[0] = unit_; c.misc[1] = quality_; c.misc[2] = quality_ ? 0.10f : 0.08f;
        for (int r = 0; r < 3; ++r) c.upv[r] = v.view[r][1];
        uint32_t nl = 0;
        for (uint32_t i = 0; i < f.light_count && nl < 16; ++i) {
            const SpfxLight& l = f.lights[i];
            std::memcpy(c.lights[nl * 2], l.view_pos, 12); c.lights[nl * 2][3] = l.range;
            for (int k = 0; k < 3; ++k) c.lights[nl * 2 + 1][k] = l.rgb[k] * l.intensity;
            ++nl;
        }
        c.misc[3] = static_cast<float>(nl);
        c.cnt[0] = pool_; c.cnt[1] = static_cast<uint32_t>(groups_.size()); c.cnt[2] = new_total_; c.cnt[3] = head_;
        head_ = (head_ + new_total_) % pool_;
        cpu_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        cpu_sum_ += cpu_ms_; ++cpu_n_;
        spawned_sum_ += new_total_;
        if (log_ >= 1 && (frames_ % 60u) == 0) {
            std::fprintf(stderr, "spfx particles: live ~%u / %u, spawned %llu in 60 frames, groups %zu, cpu %.4f ms mean\n", live, cap_,
                         static_cast<unsigned long long>(spawned_sum_), groups_.size(), cpu_sum_ / std::max<uint64_t>(1, cpu_n_));
            spawned_sum_ = 0; cpu_sum_ = 0; cpu_n_ = 0;
        }
        if (log_ >= 3) std::fprintf(stderr, "spfx particles: frame %llu dt %.4f new %u groups %zu live ~%u\n", static_cast<unsigned long long>(f.frame), dt, new_total_, groups_.size(), live);
    }

    void record(const SpfxRecordContext& x) override {
        if (x.stage != kStageAfterParticles) return;
        atlas_.ready(x.cmd, x.device, x.srv_cpu(x.user, x.layer_slot, 0));
        const bool alive = time_ <= live_until_ || new_total_ > 0;
        if (!alive && !reset_) { drew_ = false; return; }
        timer_.stamp(x.cmd, x.ctx_index, 0);
        D3D12_GPU_VIRTUAL_ADDRESS cb_gpu = 0, g_gpu = 0, s_gpu = 0;
        void* cbp = x.upload(x.user, sizeof(PartCB), &cb_gpu);
        uint32_t groups = static_cast<uint32_t>(groups_.size());
        void* gp = groups ? x.upload(x.user, groups * sizeof(GroupGpu), &g_gpu) : nullptr;
        void* sp = !samples_.empty() ? x.upload(x.user, static_cast<uint32_t>(samples_.size() * 16), &s_gpu) : nullptr;
        if (!cbp) { timer_.stamp(x.cmd, x.ctx_index, 1); return; }
        PartCB c = cb_;
        if (groups && (!gp || (!samples_.empty() && !sp))) { c.cnt[1] = 0; c.cnt[2] = 0; groups = 0; }   // upload ring full: no emission this frame
        std::memcpy(cbp, &c, sizeof c);
        if (groups) { std::memcpy(gp, groups_.data(), groups * sizeof(GroupGpu)); if (sp) std::memcpy(sp, samples_.data(), samples_.size() * 16); }
        const D3D12_GPU_VIRTUAL_ADDRESS pool = pool_res_->GetGPUVirtualAddress();
        if (!g_gpu) g_gpu = pool;
        if (!s_gpu) s_gpu = pool;
        // ---- simulation (compute on the same list)
        if (reset_ || c.tm[3] > 0.0f || c.cnt[2] > 0) {
            transition(x.cmd, pool_res_, pool_state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            x.cmd->SetComputeRootSignature(root_);
            x.cmd->SetComputeRootConstantBufferView(0, cb_gpu);
            x.cmd->SetComputeRootConstantBufferView(1, x.frame_cb);
            x.cmd->SetComputeRootConstantBufferView(2, kind_cb_->GetGPUVirtualAddress());
            x.cmd->SetComputeRootShaderResourceView(3, pool);
            x.cmd->SetComputeRootShaderResourceView(4, g_gpu);
            x.cmd->SetComputeRootShaderResourceView(5, s_gpu);
            x.cmd->SetComputeRootUnorderedAccessView(6, pool);
            if (reset_) {
                x.cmd->SetPipelineState(pso_clear_);
                x.cmd->Dispatch((pool_ + 63u) / 64u, 1, 1);
                D3D12_RESOURCE_BARRIER u{}; u.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; u.UAV.pResource = pool_res_;
                x.cmd->ResourceBarrier(1, &u);
                reset_ = false;
            }
            x.cmd->SetPipelineState(pso_sim_);
            x.cmd->Dispatch((pool_ + 63u) / 64u, 1, 1);
            transition(x.cmd, pool_res_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            pool_state_ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }
        // ---- one instanced draw for every kind
        bind_draw(x, cb_gpu);
        x.cmd->SetPipelineState(pso_draw_);
        x.cmd->DrawInstanced(6, pool_, 0, 0);
        timer_.stamp(x.cmd, x.ctx_index, 1);
        drew_ = true;
    }

    void mask(const SpfxRecordContext& x) override {
        if (!drew_ || !x.mask_rtv.ptr || !pso_mask_) return;
        D3D12_GPU_VIRTUAL_ADDRESS cb_gpu = 0;
        void* cbp = x.upload(x.user, sizeof(PartCB), &cb_gpu);
        if (!cbp) return;
        PartCB c = cb_;
        c.cnt[1] = c.cnt[2] = 0;
        std::memcpy(cbp, &c, sizeof c);
        bind_draw(x, cb_gpu);
        x.cmd->SetPipelineState(pso_mask_);
        x.cmd->DrawInstanced(6, pool_, 0, 0);
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override { timer_.resolve(cmd, ctx); }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override { return timer_.read_ms(q, ctx); }
    void shutdown() override { release(); }
    ~ParticleLayer() override { release(); }

private:
    static constexpr uint32_t kMaxGroups = 1024, kMaxSampleRows = 4096;
    struct Track {
        float spent = 0.0f;          // burst particles already spawned (W2..W4)
        float acc[6] = {};           // per-kind fractional accumulators (high: the standard share only)
        float acc_hi[6] = {};        // (fxcore5) high: the extras' own accumulators
        bool base_on = false;        // (fxcore5) high: the standard share has spawned (the extras never start before it)
        float pulse = -1.0f;         // effect time of the last electric strobe
        uint8_t pulses = 0;          // strobes of the burst so far (<= 2)
        bool ring = false;
        float armed = 0.0f, born = 0.0f;
        uint64_t picture = ~0ull;    // SpfxFrame::picture of the last emission
        uint64_t seen = 0;
    };
    struct Batch { float t; uint32_t n; float life; };

    void emit(const SpfxFrame& f, const SpfxEmitter& e, float dt) {
        const uint8_t w = std::min<uint8_t>(e.weight, kW4);
        const WeightBudget& b = kBudget[w];
        const SpfxRecipe& rc = recipe_of(e);
        if (!(rc.layers & kLayerParticles)) return;
        if (e.flags & kEmitterPickupHidden) return;          // hidden pick-up art: nothing of it is drawn
        // virtual emitters (trigger rules) have no mesh samples: they spawn around their anchor (the jitter disc below) or,
        // when large, across the footprint disc
        const Mix mix = recipe_mix(e, [&](const char* n) { warn_unknown(n); });
        rc_ = &rc;
        auto [ti, fresh] = tracks_.try_emplace(e.id);
        Track& t = ti->second;
        if (fresh) t.born = time_;
        t.seen = frames_;
        if (t.picture == f.picture) return;                  // an earlier pane of this picture emitted for it
        t.picture = f.picture;
        if (reburst_ > 0.0f && time_ - t.armed >= reburst_) { t.spent = 0.0f; t.ring = false; t.pulses = 0; t.armed = time_; t.born = time_; }   // GDL_SPFX_TEST_REBURST (stress)
        // the weight budget is the ceiling; the effect's screen footprint decides how much of it is used (a screen-sized W3
        // blast fills, a small W3 prop stays small): 35 % at a point, 100 % from a radius of 22 % of the target height
        const float foot = std::clamp(0.35f + 0.65f * e.screen_radius / (0.22f * view_h_), 0.35f, 1.0f);
        const float budget = (quality_ ? b.particles_high : b.particles_std) * e.particle_scale * rc.count * foot;
        const float inten = 0.35f + 0.65f * std::clamp(e.intensity, 0.0f, 1.0f);
        static constexpr float kSize[kWeightCount] = {0.75f, 0.85f, 1.0f, 1.15f, 1.3f};
        static constexpr float kSpeed[kWeightCount] = {0.55f, 0.8f, 1.0f, 1.2f, 1.4f};
        static constexpr float kBright[kWeightCount] = {0.45f, 0.6f, 0.75f, 0.9f, 1.0f};
        // how many this frame: a rate (W0 / W1, and the trickle after a burst) or the burst envelope (first 0.25 s)
        float n = 0.0f;
        bool burst_phase = false;
        // virtual one-shots (trigger starts) burst even at W0 / W1: the whole life's budget (rate x life) up front, no trickle
        const bool one_shot = b.particles_per_second && (e.flags & kEmitterOneShot);
        const bool rate = b.particles_per_second && !one_shot;
        if (rate) n = budget * dt * inten;
        else {
            // the emitter's age on the effect clock (equal to the game's in play; offline test clocks advance it too)
            const float age = std::max(e.age, time_ - t.born);
            const float total = one_shot ? budget * std::clamp(e.life, 0.5f, 2.0f) : budget;
            const float target = total * std::min(1.0f, (age + dt) / 0.25f);
            if (target > t.spent) { n = target - t.spent; t.spent = target; burst_phase = true; }
            else if (!one_shot) n = budget * 0.2f * dt * inten;   // the art lasts: a light trickle, rate x 0.2 per second
        }
        // the emitter's samples (world) go up once and are shared by its kinds
        uint32_t s_first = static_cast<uint32_t>(samples_.size()), s_count = 0;
        if (e.sample_count && samples_.size() + e.sample_count <= kMaxSampleRows) {
            for (uint32_t k = 0; k < e.sample_count; ++k) samples_.push_back({e.samples[k][0], e.samples[k][1], e.samples[k][2], 0.0f});
            s_count = e.sample_count;
        }
        float core[3], rim[3];
        art_colours(e, core, rim);
        if (clog_) { std::memcpy(clog_rim_, rim, 12); std::memcpy(clog_core_, core, 12); }
        const float acc_k = (e.owner >= 0) ? 1.0f : 0.0f;
        float accent[3];
        for (int c = 0; c < 3; ++c) accent[c] = acc_k ? e.accent[c] : rim[c];
        const uint32_t pc = pack_rgb(core), pr = pack_rgb(rim), pa = pack_rgb(accent), ps = pack_rgb(e.palette.smoke);
        const float u = f.unit;
        // large area effects (magic blasts) carry somewhat larger, faster particles: sqrt of the radius over 1.5 u, at most x2.2
        const float area = std::clamp(std::sqrt(e.radius / (1.5f * u)), 1.0f, 2.2f);
        const float jitter = std::min(0.15f * u + (s_count ? 0.0f : e.radius * 0.6f), 2.0f * u);
        // large flat flip-books (radius > 3 u: blast rings): spawn across their footprint, the ring of the art (annulus)
        disc_ = e.radius > 3.0f * u ? 0.7f * e.radius : 0.0f;
        // floor: never below the owner's feet (+0x34) plus a little, so soft depth does not swallow the burst
        floor_ = -1e30f;
        // (fxcore4) min_px: the smallest particle radius in world units at the emitter's depth (min_px is a diameter in
        // pixels at 1080p); the core counts that disc in the coverage cap (coverage_of)
        min_r_ = rc.min_px > 0.0f && e.view_centre[2] > 1e-3f && ppw_k_ > 0.0f ? 0.5f * rc.min_px * (view_h_ / 1080.0f) * e.view_centre[2] / ppw_k_ : 0.0f;
        if (e.owner >= 0 && e.owner < 4 && f.heroes[e.owner].present) floor_ = f.heroes[e.owner].feet[1] + 0.12f * u;
        // electric: arcs only on strobes (<= 2 per event, <= 2 per second for streams)
        bool strobe = false;
        const bool stream = rate || !burst_phase;
        bool has_arc = false;   // arcs anywhere in the mix (a recipe may list them after another kind)
        for (uint32_t k = 0; k < mix.n; ++k) has_arc = has_arc || mix.kind[k] == kArc;
        if (has_arc) {
            if (!stream && t.pulses < 2 && (t.pulse < 0.0f || time_ - t.pulse >= 0.18f)) { strobe = true; ++t.pulses; t.pulse = time_; }
            else if (stream && (t.pulse < 0.0f || time_ - t.pulse >= 0.5f)) { strobe = true; t.pulse = time_; }
        }
        for (uint32_t k = 0; k < mix.n; ++k) {
            const PartKind kind = static_cast<PartKind>(mix.kind[k]);
            float share = mix.share[k];
            if (kind == kArc) {
                if (!strobe) continue;
                // a strobe carries the arcs of its interval: half a second of the stream, or half of the burst.
                // (fxcore4) the arc COUNT is the one of the full recipe count and the recipe's count scales their brightness
                // instead: whole arcs per strobe made the response to `count` step-wise and non-monotonic (0.75 brighter
                // than 0.85); now it is linear and smooth. count 1 is unchanged, the strobe limits are untouched.
                if (!(rc.count > 0.0f)) continue;
                const float full = budget / rc.count;
                const float per = rate ? full * 0.5f : (burst_phase ? full * 0.5f : full * 0.1f);
                if (quality_) acc_split(t, k, per * share * inten, b);
                else t.acc[k] += per * share * inten;
            } else {
                if (quality_) acc_split(t, k, n * share, b);
                else t.acc[k] += n * share;
            }
            uint32_t cnt = 0, base = 0;
            if (!quality_) {
                cnt = static_cast<uint32_t>(t.acc[k]);
                if (!cnt) continue;
                t.acc[k] -= static_cast<float>(cnt);
                base = cnt;
            } else {
                // (fxcore5) high: the standard share has its own accumulator, so it spawns exactly when and as much as on
                // standard (same onset frame, same peak); the finer extras accumulate apart and start with it, never before.
                // A shared per-frame count rounded the standard share of a small burst to 0 (a one-shot W1 puff of 1-2
                // particles became extras only: earlier, fainter and lower than standard).
                base = static_cast<uint32_t>(t.acc[k]);
                t.acc[k] -= static_cast<float>(base);
                if (base) t.base_on = true;
                uint32_t extra = 0;
                if (t.base_on) { extra = static_cast<uint32_t>(t.acc_hi[k]); t.acc_hi[k] -= static_cast<float>(extra); }
                cnt = base + extra;
                if (!cnt) continue;
            }
            const float size_k = kSize[w] * (kind == kFog ? 1.0f : area) * (kind == kArc ? 1.5f : 1.0f)   // fog widens by its disc, not its puffs
                , speed_k = kSpeed[w] * area, bright_k = kBright[w] * inten * (kind == kArc ? rc.count : 1.0f) * e.norm_bright;
            const uint32_t prim = kKinds[kind].gpu.m[3] == 2 ? ps : pr;   // 3 (fog): the rim colour, smoke shading
            // high: the standard share keeps the standard look; the extra particles are finer detail (smaller, shorter, fainter)
            if (base) add_group(kind, base, e, w, u, jitter, s_first, s_count, prim, pc, pa, size_k, speed_k, bright_k);
            if (cnt > base) add_group(kind, cnt - base, e, w, u, jitter, s_first, s_count, prim, pc, pa, size_k * kHighDetail.size, speed_k, bright_k * kHighDetail.bright,
                                      kHighDetail.life, kHighDetail.opacity);
        }
        // one shockwave ring at the birth of an owned W3 / W4 action effect (two for W4); a radial burst for electric hits
        // (fxcore3) the ring follows the recipe's `ring` (0 = none; also 0 for the pieces of a move after its first move_rings),
        // and the burst accent is the move's, on its first piece only
        if (!t.ring && w >= kW3 && (e.flags & kEmitterOwnerAction) && e.age < 0.2f) {
            t.ring = true;
            if (rc.ring > 0.0f) add_group(kRing, w >= kW4 ? 2 : 1, e, w, u, 0.0f, s_first, 0, pr, pc, pa, b.light_radius * 0.22f, 0.0f, 0.8f * e.scale * rc.ring);
            if (e.move_rank == 0 && e.element == Element::kElectric) add_group(kArcBurst, 1, e, w, u, 0.0f, s_first, 0, pr, pc, pa, 1.0f + 0.2f * (w - kW3), 0.0f, 0.9f);
            else if (e.move_rank == 0 && e.element == Element::kFire) add_group(kFlameBurst, kFlameBurstCount, e, w, u, 0.0f, s_first, 0, pr, pc, pa, 1.0f + 0.2f * (w - kW3), 0.0f, 0.9f);
        } else if (!t.ring && w == kW2 && e.move_rank == 0 && (e.element == Element::kElectric || e.element == Element::kFire) && (e.flags & kEmitterNew)) {
            t.ring = true;
            if (e.element == Element::kElectric) add_group(kArcBurst, 1, e, w, u, 0.0f, s_first, 0, pr, pc, pa, 0.8f, 0.0f, 0.8f);
            else add_group(kFlameBurst, kFlameBurstCount, e, w, u, 0.0f, s_first, 0, pr, pc, pa, 0.8f, 0.0f, 0.8f);
        }
    }

    // Colours from the art (§2.2), corrected only when the extracted rim misses the element: a washed-out rim is pulled to
    // full saturation and towards the element hue (fire orange-red, electric cyan-white, ...); the core stays the art's.
    static void art_colours(const SpfxEmitter& e, float core[3], float rim[3]) {
        std::memcpy(core, e.palette.core, 12);
        std::memcpy(rim, e.palette.rim, 12);
        const ElementTone& t = element_tone(e.element);
        if (t.strength <= 0.0f) return;
        const float mx = std::max({rim[0], rim[1], rim[2]}), mn = std::min({rim[0], rim[1], rim[2]});
        const float sat = mx > 1e-3f ? (mx - mn) / mx : 0.0f;
        float d = 0.0f;   // hue distance to the element colour, 0..1 (cosine of the chroma vectors)
        {
            float a[3], b[3], la = 0, lb = 0, dot = 0;
            const float ma = (rim[0] + rim[1] + rim[2]) / 3.0f, mb = (t.rgb[0] + t.rgb[1] + t.rgb[2]) / 3.0f;
            for (int c = 0; c < 3; ++c) { a[c] = rim[c] - ma; b[c] = t.rgb[c] - mb; la += a[c] * a[c]; lb += b[c] * b[c]; dot += a[c] * b[c]; }
            d = (la > 1e-6f && lb > 1e-6f) ? std::clamp(0.5f - 0.5f * dot / std::sqrt(la * lb), 0.0f, 1.0f) : 1.0f;
        }
        const float k = std::clamp(std::max({1.0f - sat / 0.85f, (d - 0.1f) * 2.0f, t.min_k}), 0.0f, 1.0f) * t.strength;
        for (int c = 0; c < 3; ++c) rim[c] = rim[c] + (t.rgb[c] - rim[c]) * k;
        if (t.core_white > 0.0f) for (int c = 0; c < 3; ++c) core[c] = core[c] + (t.core[c] - core[c]) * t.core_white;
    }

    // (fxcore5) high: an amount of the high budget split into its standard share (particles_std / particles_high) and the extras
    static void acc_split(Track& t, uint32_t k, float amount, const WeightBudget& b) {
        const float r = b.particles_high > 0.0f ? b.particles_std / b.particles_high : 1.0f;
        t.acc[k] += amount * r;
        t.acc_hi[k] += amount * (1.0f - r);
    }
    static const SpfxRecipe& recipe_of(const SpfxEmitter& e) { static const SpfxRecipe kDefault{}; return e.recipe ? *e.recipe : kDefault; }
    void warn_unknown(const char* n) {
        if (warned_.size() < 64 && warned_.insert(n).second) std::fprintf(stderr, "special_fx particles: recipe kind \"%s\" unknown, skipped\n", n);
    }

    void add_group(PartKind kind, uint32_t count, const SpfxEmitter& e, uint8_t w, float u, float jitter, uint32_t s_first, uint32_t s_count,
                   uint32_t rim, uint32_t core, uint32_t accent, float size_k, float speed_k, float bright, float life_k = 1.0f, float opacity_k = 1.0f) {
        if (groups_.size() >= kMaxGroups) return;
        count = std::min(count, 2048u);
        if (clog_)   // (fxcore5) colour log: the requested group (before the pool cap) with the colours it is drawn with
            std::fprintf(clog_, "G %llu %u %u %u %.3f rim %.3f %.3f %.3f core %.3f %.3f %.3f\n", static_cast<unsigned long long>(clog_frame_),
                         static_cast<unsigned>(&e - clog_base_), static_cast<unsigned>(kind), count, bright, clog_rim_[0], clog_rim_[1], clog_rim_[2],
                         clog_core_[0], clog_core_[1], clog_core_[2]);
        const KindDef& d = kKinds[kind];
        GroupGpu g{};
        std::memcpy(g.pos_radius, e.centre, 12); g.pos_radius[3] = jitter;
        for (int c = 0; c < 3; ++c) g.vel_speed[c] = e.velocity[c] * 0.6f;
        size_k *= rc_->size; life_k *= rc_->life; speed_k *= rc_->speed;   // the recipe's shape (default 1)
        g.vel_speed[3] = d.speed * speed_k * u;
        const uint32_t opacity = static_cast<uint32_t>(std::clamp(d.opacity * opacity_k, 0.0f, 1.0f) * 255.0f + 0.5f);
        g.col[0] = core; g.col[1] = rim; g.col[2] = accent; g.col[3] = static_cast<uint32_t>(kind) | (opacity << 16);
        g.slv[0] = d.size * size_k * u; g.slv[1] = d.life * (0.85f + 0.05f * w) * life_k; g.slv[2] = bright; g.slv[3] = d.spread * speed_k * u;
        if (min_r_ > 0.0f) g.slv[0] = std::max(g.slv[0], min_r_ / 0.7f);   // the shader varies the size x 0.7..1.3
        g.idx[0] = new_total_; g.idx[1] = count; g.idx[2] = s_first; g.idx[3] = s_count;
        g.ext[0] = floor_ + (kind == kFog ? 0.1f * u : 0.0f);
        const bool disc = disc_ > 0.0f && kind != kRing && kind != kArcBurst && kind != kFlameBurst;
        g.ext[1] = disc_; g.ext[2] = kind == kFog ? 0.0f : 0.5f;
        g.ext[3] = static_cast<float>((disc ? 1 : 0) | (kind == kFog ? 2 : 0));
        if (disc) g.pos_radius[3] = std::min(g.pos_radius[3], 0.4f * u);
        if (kind == kFog) { g.vel_speed[0] = g.vel_speed[1] = g.vel_speed[2] = 0.0f; }
        const uint32_t seed = hash32(e.id ^ (static_cast<uint64_t>(frames_) << 40) ^ (static_cast<uint64_t>(kind) << 56));
        std::memcpy(&g.dir[3], &seed, 4);
        if (kind == kFlameLick || kind == kMote || kind == kPollen || kind == kSpore || kind == kGlyph) { g.dir[1] = 1.0f; }   // they rise
        groups_.push_back(g);
        new_total_ += count;
    }

    void bind_draw(const SpfxRecordContext& x, D3D12_GPU_VIRTUAL_ADDRESS cb_gpu) {
        const D3D12_GPU_VIRTUAL_ADDRESS pool = pool_res_->GetGPUVirtualAddress();
        x.cmd->SetGraphicsRootSignature(root_);
        x.cmd->SetGraphicsRootConstantBufferView(0, cb_gpu);
        x.cmd->SetGraphicsRootConstantBufferView(1, x.frame_cb);
        x.cmd->SetGraphicsRootConstantBufferView(2, kind_cb_->GetGPUVirtualAddress());
        x.cmd->SetGraphicsRootShaderResourceView(3, pool);
        x.cmd->SetGraphicsRootShaderResourceView(4, pool);
        x.cmd->SetGraphicsRootShaderResourceView(5, pool);
        x.cmd->SetGraphicsRootUnorderedAccessView(6, pool);
        x.cmd->SetGraphicsRootDescriptorTable(7, x.srv_gpu(x.user, x.layer_slot, 0));
        x.cmd->SetGraphicsRootDescriptorTable(8, x.depth_srv);
        x.cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }

    void build_root() {
        D3D12_DESCRIPTOR_RANGE r[2]{};
        r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[0].NumDescriptors = 1; r[0].BaseShaderRegister = 3;
        r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[1].NumDescriptors = 1; r[1].BaseShaderRegister = 4;
        D3D12_ROOT_PARAMETER p[9]{};
        for (int k = 0; k < 3; ++k) { p[k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[k].Descriptor.ShaderRegister = static_cast<UINT>(k); }
        for (int k = 0; k < 3; ++k) { p[3 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[3 + k].Descriptor.ShaderRegister = static_cast<UINT>(k); }
        p[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; p[6].Descriptor.ShaderRegister = 0;
        for (int k = 0; k < 2; ++k) {
            p[7 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[7 + k].DescriptorTable.NumDescriptorRanges = 1; p[7 + k].DescriptorTable.pDescriptorRanges = &r[k];
            p[7 + k].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_STATIC_SAMPLER_DESC s{};
        s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = 0; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 9; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &s;
        root_ = serialize_root(dev_, rd, "special fx particles root signature");
    }
    ID3D12PipelineState* graphics(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT fmt, unsigned samples, bool mask) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_;
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        if (mask) {
            b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_MAX;
            b.SrcBlend = b.DestBlend = b.SrcBlendAlpha = b.DestBlendAlpha = D3D12_BLEND_ONE;
            b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        } else {
            b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
            b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        }
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = fmt;
        d.SampleDesc.Count = samples;
        ID3D12PipelineState* pso = nullptr;
        check(gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(&pso)), mask ? "particle mask pipeline" : "particle pipeline");
        return pso;
    }
    void release() {
        atlas_.release(); timer_.release();
        rel(pool_res_); rel(kind_cb_); rel(pso_sim_); rel(pso_clear_); rel(pso_draw_); rel(pso_mask_); rel(root_); rel(dev_);
    }

    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState *pso_sim_ = nullptr, *pso_clear_ = nullptr, *pso_draw_ = nullptr, *pso_mask_ = nullptr;
    ID3D12Resource *pool_res_ = nullptr, *kind_cb_ = nullptr;
    D3D12_RESOURCE_STATES pool_state_ = D3D12_RESOURCE_STATE_COMMON;
    Atlas atlas_;
    Timer timer_;
    uint8_t quality_ = 0;
    std::FILE* clog_ = nullptr;           // (fxcore5) colour log (spfx_colorlog.h)
    uint64_t clog_frame_ = 0;
    const SpfxEmitter* clog_base_ = nullptr;
    float clog_rim_[3] = {}, clog_core_[3] = {};
    uint32_t pool_ = 4096, cap_ = 4096, head_ = 0, new_total_ = 0;
    int log_ = 0;
    bool reset_ = true, drew_ = false;
    float reburst_ = 0.0f, disc_ = 0.0f, floor_ = -1e30f, view_h_ = 960.0f;
    float ppw_k_ = 0.0f, min_r_ = 0.0f;   // (fxcore4) pixels per world unit x z; min_px radius of the emitter being emitted
    float time_ = 0.0f, unit_ = 1.0f, live_until_ = -1.0f;
    uint64_t frames_ = 0, spawned_sum_ = 0, cpu_n_ = 0;
    double cpu_ms_ = 0.0, cpu_sum_ = 0.0;
    PartCB cb_{};
    std::vector<GroupGpu> groups_, kept_;
    std::vector<std::array<float, 4>> samples_;
    std::vector<Batch> batches_;
    std::unordered_map<uint64_t, Track> tracks_;
    std::set<std::string> warned_;
    const SpfxRecipe* rc_ = nullptr;
};

} // namespace fxa

inline std::unique_ptr<SpfxLayer> make_spfx_layer_particles() { return std::make_unique<fxa::ParticleLayer>(); }

} // namespace gdl::spfx
