#pragma once
// special_fx layer L7: afterimage echoes (docs/EFFECTS_OVERHAUL_PLAN.md §4A turbo C, §4B launched partner, §4E speed,
// §6.3). Three echoes that fade over 8 frames, tinted in the element colour, behind the live character:
//   W4 finishers   the player running turbo C / COMBOWAR3 / COMBODWF3 (hero action weight W4), and large W4 meshes such
//                  as the WAR_PWRC2 whole-body copy (the effect's own palette)
//   combo partner  a player flying fast next to a partner in a team-combo action (the thrower's element)
//   speed          a player moving fast with the speed power-up (timed power kind 7, stat 3; unverified, see the report)
// Low cost, no re-draw of game meshes: after the game's particles (kStageAfterParticles) the layer takes one copy of the
// picture and stores the target's silhouette (keyed by the scene depth around the target's depth) into a small atlas
// tile every 8/3 frames (4 snapshots per target, 4 targets, 1024 x 1024 RGBA8 = 4 MiB). The echoes are those stored
// tiles drawn back at their old world positions (re-projected with the current camera), additively, a little behind the
// target so the live body hides them where they overlap. One capture draw and one echo draw per frame.

#include "spfx_post_common.h"

#include <cstdlib>
#include <memory>

namespace gdl::spfx {

inline const char* const kEchoShader = R"HLSL(
// capture: a: tile x0, y0, size (atlas px), - | b: screen centre px, half extents px | c: view z, depth band, own hero, -
// echo:    a: screen centre px, half extents px | b: tile uv x0, y0, size, - | c: tint rgb, opacity | d: view z, band, death_ghost (>0.5), age01
// prm[0..3]: the heroes' screen ellipses (centre px, half extents px), prm[4..7]: view z, depth band, present.
// The other characters are cut out of a capture, so a neighbour at the same depth never becomes part of an echo.
struct EI { float4 a; float4 b; float4 c; float4 d; };
StructuredBuffer<EI> inst : register(t3);
struct Vs { float4 pos : SV_Position; float2 uv : TEXCOORD0; nointerpolation uint id : TEXCOORD1; };
static const float2 quad[6] = {float2(0, 0), float2(0, 1), float2(1, 1), float2(0, 0), float2(1, 1), float2(1, 0)};
static const float2 kAtlas = float2(1024.0, 2048.0);
Vs VSCapture(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const EI e = inst[iid];
    Vs o;
    o.id = iid; o.uv = quad[vid];
    const float2 ap = e.a.xy + quad[vid] * e.a.z;
    o.pos = float4(ap.x / kAtlas.x * 2.0 - 1.0, 1.0 - ap.y / kAtlas.y * 2.0, 0.5, 1.0);
    return o;
}
float4 PSCapture(Vs i) : SV_Target {
    const EI e = inst[i.id];
    const float2 n = i.uv * 2.0 - 1.0;
    const float2 sp = e.b.xy + n * e.b.zw;
    if (any(sp < win.xy) || any(sp >= win.zw)) return 0;
    const float zs = scene_z(int2(sp));
    const float3 c0 = tex1.SampleLevel(lin, sp * tgt.zw, 0).rgb;
    if (e.c.w > 0.5) {
        // exact: the target's own mesh (draw_node_mask of its node); the depth only drops what stands in front of it
        const float m = tex2.Load(int3(int2(sp), 0)).r;
        const float front = smoothstep(0.6, 1.0, (e.c.x - zs) / max(3.0 * e.c.y, 1e-3));
        return float4(c0, m * (1.0 - front));
    }
    const float band = 1.0 - smoothstep(0.5, 1.0, abs(zs - e.c.x) / max(e.c.y, 1e-3));
    const float ell = saturate(1.0 - dot(n, n));
    float other = 1.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        if (prm[4 + k].z < 0.5 || abs(float(k) - e.c.z) < 0.5) continue;
        const float2 q = (sp - prm[k].xy) / max(prm[k].zw, 1.0);
        if (dot(q, q) < 1.0 && abs(zs - prm[4 + k].x) < prm[4 + k].y) other = 0.0;
    }
    const float3 c = tex1.SampleLevel(lin, sp * tgt.zw, 0).rgb;
    return float4(c, band * other * smoothstep(0.0, 0.35, ell));
}
Vs VSEcho(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const EI e = inst[iid];
    Vs o;
    o.id = iid; o.uv = quad[vid];
    o.pos = pixel_clip(e.a.xy + (quad[vid] * 2.0 - 1.0) * e.a.zw);
    return o;
}
float4 PSEcho(Vs i) : SV_Target {
    const EI e = inst[i.id];
    const float2 auv = (e.b.xy + i.uv * e.b.z) / kAtlas;
    const float4 t = tex2.SampleLevel(lin, auv, 0);
    if (t.a < 0.01) discard;
    // hidden where the scene is nearer than the echo (the live body in front of its own echo)
    const float zs = scene_z(int2(i.pos.xy));
    const float vis = saturate((zs - (e.d.x - 0.15 * e.d.y)) / max(0.15 * e.d.y, 1e-3));
    if (e.d.z > 0.5) {
        // Death spectral phantom afterimage: dark shadowy wraith silhouette + ghostly rim outline dissolving into smoke
        const float2 tile_min = (e.b.xy + 1.5) / kAtlas;
        const float2 tile_max = (e.b.xy + e.b.z - 1.5) / kAtlas;
        const float2 cuv = clamp(auv, tile_min, tile_max);
        const float2 du = float2(3.5 / kAtlas.x, 3.5 / kAtlas.y);
        const float aL = tex2.SampleLevel(lin, clamp(cuv - float2(du.x, 0.0), tile_min, tile_max), 0).a;
        const float aR = tex2.SampleLevel(lin, clamp(cuv + float2(du.x, 0.0), tile_min, tile_max), 0).a;
        const float aU = tex2.SampleLevel(lin, clamp(cuv - float2(0.0, du.y), tile_min, tile_max), 0).a;
        const float aD = tex2.SampleLevel(lin, clamp(cuv + float2(0.0, du.y), tile_min, tile_max), 0).a;
        const float rim = saturate((t.a - min(min(aL, aR), min(aU, aD))) * 2.4);
        const float age01 = saturate(e.d.w);
        const float wn = vnoise(i.uv * 7.5 + float2(scr.w * 0.9, -scr.w * 2.2 + e.b.x * 0.03));
        const float dissolve = smoothstep(age01 * 0.80 - 0.15, age01 * 0.80 + 0.32, wn * 0.72 + (1.0 - i.uv.y) * 0.34);
        const float mask = t.a * vis * e.c.w * dissolve;
        if (mask <= 0.002) discard;
        const float shadow_a = saturate(mask * 0.78);
        const float3 body_c = float3(0.018, 0.020, 0.038) * shadow_a;
        const float3 rim_c = e.c.rgb * (rim * mask * (0.95 + 0.45 * wn));
        return float4(body_c + rim_c, shadow_a);
    }
    const float l = dot(t.rgb, float3(0.2126, 0.7152, 0.0722));
    const float3 c = e.c.rgb * (0.45 + 0.55 * l);                // additive element tint, shaded by the stored pose
    return float4(c * (t.a * vis * e.c.w), 0);
}
)HLSL";

class SpfxEchoLayer final : public SpfxLayer {
public:
    const char* name() const override { return "echo"; }
    SpfxLayerId id() const override { return kLayerEcho; }
    uint32_t stages() const override { return kStageAfterParticles; }

    bool init(const SpfxInitContext& ic) override {
        dev_ = ic.device; dev_->AddRef();
        quality_ = ic.quality;
        try {
            root_ = post::make_root(dev_);
            ID3DBlob* vc = post::compile(kEchoShader, "echo", "VSCapture", "vs_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* pc = post::compile(kEchoShader, "echo", "PSCapture", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* ve = post::compile(kEchoShader, "echo", "VSEcho", "vs_5_0", ic.msaa, ic.shader_cache_dir);
            ID3DBlob* pe = post::compile(kEchoShader, "echo", "PSEcho", "ps_5_0", ic.msaa, ic.shader_cache_dir);
            pso_capture_ = post::make_pso(dev_, root_, vc, pc, post::Blend::kNone, DXGI_FORMAT_R8G8B8A8_UNORM, 1, true);
            pso_echo_ = post::make_pso(dev_, root_, ve, pe, post::Blend::kPremulAdd, ic.colour_format, ic.msaa);
            vc->Release(); pc->Release(); ve->Release(); pe->Release();
            D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC td{};
            td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = kAtlasW; td.Height = kAtlasH; td.DepthOrArraySize = 1; td.MipLevels = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            post::check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                                       __uuidof(ID3D12Resource), reinterpret_cast<void**>(&atlas_)), "echo atlas");
            atlas_->SetName(L"special fx echo atlas");
            D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 2;
            post::check(dev_->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&rtv_heap_)), "echo rtv heap");
            dev_->CreateRenderTargetView(atlas_, nullptr, rtv_heap_->GetCPUDescriptorHandleForHeapStart());
            rtv_step_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            timer_.init(dev_);
        } catch (...) { shutdown(); throw; }
        if (const char* l = std::getenv("GDL_SPFX_LOG")) log_ = std::atoi(l);
        return true;
    }

    void prepare(const SpfxFrame& f, const SpfxView& v) override {
        nc_ = ng_ = 0;
        const float now = f.game_time, u = f.unit;
        const std::array<SpfxHero, 4>& heroes = hold_.get(f);
        if (now < last_time_ - 0.01f || now > last_time_ + 2.0f) {   // time jumped (a restart): forget, including the speed samples, whose stamps would block updates
            for (Slot& s : slots_) s = Slot{};
            for (int p = 0; p < 4; ++p) { hero_seen_[p] = false; speed_[p] = 0.0f; hero_t_[p] = 0.0f; }
        }
        // ---- hero speeds (game clock; a paused frame keeps the last value)
        for (int p = 0; p < 4; ++p) {
            const SpfxHero& h = heroes[p];
            if (!hold_.fresh()) break;                                          // held records: no new position
            if (!h.present) { hero_seen_[p] = false; speed_[p] = 0.0f; continue; }
            if (hero_seen_[p] && now > hero_t_[p] + 1e-4f) {
                float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = h.centre[k] - hero_pos_[p][k]; d2 += d * d; }
                const float s = std::sqrt(d2) / (now - hero_t_[p]);
                speed_[p] = speed_[p] * 0.5f + s * 0.5f;
            }
            if (!hero_seen_[p] || now > hero_t_[p] + 1e-4f) { std::memcpy(hero_pos_[p], h.centre, 12); hero_t_[p] = now; hero_seen_[p] = true; }
        }
        last_time_ = now;
        // ---- this frame's targets
        Target tg[12];
        uint32_t nt = 0;
        auto add = [&](const Target& t) { if (nt < 12) tg[nt++] = t; };
        for (int p = 0; p < 4; ++p) {
            const SpfxHero& h = heroes[p];
            if (!h.present) continue;
            const float hh = h.height > 0.1f && h.height < 100.0f ? h.height : 2.0f * u;
            Target t;
            t.key = 0x100u + static_cast<uint64_t>(p); t.hero = p; t.node = h.node;
            t.centre[0] = h.centre[0]; t.centre[1] = h.centre[1] + 0.35f * hh; t.centre[2] = h.centre[2];
            t.ext[0] = 0.42f * hh; t.ext[1] = 0.65f * hh; t.band = 0.35f * hh;
            post::class_element_rgb(h.cls, t.tint);
            bool want = false;
            if (h.action_weight == kW4) {                                       // turbo C, COMBOWAR3 / COMBODWF3
                want = true; t.strength = 1.0f;
                for (uint32_t i = 0; i < f.emitter_count; ++i)
                    if (f.emitters[i].owner == p && f.emitters[i].weight >= kW4 && f.emitters[i].palette.valid) { std::memcpy(t.tint, f.emitters[i].palette.rim, 12); break; }
            }
            // launched by a partner in a team combo: flying fast, or in a combo action itself and moving
            if (!want && (speed_[p] > 5.0f * u || (h.action_category == Category::kCombo && speed_[p] > 2.0f * u))) {
                for (int q = 0; q < 4; ++q) {
                    const SpfxHero& o = heroes[q];
                    if (q == p || !o.present || o.action_category != Category::kCombo) continue;
                    float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = o.centre[k] - h.centre[k]; d2 += d * d; }
                    if (d2 > (10.0f * u) * (10.0f * u)) continue;
                    want = true; t.strength = 0.8f; post::class_element_rgb(o.cls, t.tint);
                    break;
                }
            }
            if (!want && speed_[p] > 3.0f * u) {                                // speed power-up (timed kind 7)
                for (int k = 0; k < 10; ++k) if (h.power_kinds[k] == 7 && h.power_time[k] > 0.0f) { want = true; t.strength = 0.5f; break; }
            }
            // recipes (docs/spfx_recipes.md) of the effects this player owns: echo 0 or the L7 bit cleared on its W4 art
            // switches the finisher echo off, echo 1 on any of its effects asks for one
            bool forced = false, vetoed = false;
            for (uint32_t i = 0; i < f.emitter_count; ++i) {
                const SpfxEmitter& e = f.emitters[i];
                if (e.owner != p || !e.recipe) continue;
                const bool echo_bit = (e.recipe->layers & kLayerEcho) != 0;
                if (echo_bit && e.recipe->echo > 0) forced = true;
                if (e.weight >= kW4 && (!echo_bit || e.recipe->echo == 0)) vetoed = true;
            }
            if (forced && !want) { want = true; t.strength = 0.8f; }
            if (vetoed && !forced) want = false;
            if (want) add(t);
        }
        // the turbo C whole-body copy (WAR_PWRC2): the largest body-sized W4 mesh of the warrior art set, one per owner
        for (int p = 0; p < 4; ++p) {
            const SpfxHero& h = heroes[p];
            if (!h.present) continue;
            const float hh = h.height > 0.1f && h.height < 100.0f ? h.height : 2.0f * u;
            int best = -1;
            for (uint32_t i = 0; i < f.emitter_count; ++i) {
                const SpfxEmitter& e = f.emitters[i];
                if (e.owner != p || e.weight < kW4 || e.cls != kWarrior || e.tier != 3 || !(e.flags & kEmitterHasMesh)) continue;
                if (e.radius < 0.4f * hh || e.radius > 1.2f * hh) continue;
                if (best < 0 || e.radius > f.emitters[best].radius) best = static_cast<int>(i);
            }
            if (best < 0) continue;
            const SpfxEmitter& e = f.emitters[best];
            if (e.recipe && (!(e.recipe->layers & kLayerEcho) || e.recipe->echo == 0)) continue;
            Target t;
            t.key = 0x200u + static_cast<uint64_t>(p); t.hero = p; t.node = e.node;
            std::memcpy(t.centre, e.centre, 12);
            t.ext[0] = t.ext[1] = 1.1f * e.radius; t.band = e.radius;
            std::memcpy(t.tint, e.palette.rim, 12);
            t.strength = 0.9f * std::max(0.6f, e.scale);
            add(t);
        }
        // Enemy Death (kind 27) spectral phantom echoes
        for (uint32_t di = 0; di < std::min<uint32_t>(f.death_ghost_count, 4u); ++di) {
            const auto& dg = f.death_ghosts[di];
            if (!dg.node) continue;
            Target t;
            t.key = dg.key; t.hero = dg.hero; t.node = dg.node;
            std::memcpy(t.centre, dg.centre, 12);
            t.ext[0] = dg.ext[0]; t.ext[1] = dg.ext[1]; t.band = dg.band;
            t.tint[0] = 0.62f; t.tint[1] = 0.74f; t.tint[2] = 0.98f;
            t.strength = dg.strength;
            t.death = true;
            add(t);
        }
        // ---- every character's screen ellipse and depth band (cut out of the captures of the other targets)
        std::memset(heroes_cb_, 0, sizeof heroes_cb_);
        for (int p = 0; p < 4; ++p) {
            const SpfxHero& h = heroes[p];
            if (!h.present) continue;
            const float hh = h.height > 0.1f && h.height < 100.0f ? h.height : 2.0f * u;
            const float c3[3] = {h.centre[0], h.centre[1] + 0.35f * hh, h.centre[2]};
            float vc[3], px, py;
            post::to_view(v, c3, vc);
            if (!spfx_project(v, vc, px, py)) continue;
            heroes_cb_[p][0] = px; heroes_cb_[p][1] = py;
            heroes_cb_[p][2] = 0.5f * hh * post::px_per_world_x(v, vc[2]); heroes_cb_[p][3] = 0.7f * hh * post::px_per_world(v, vc[2]);
            heroes_cb_[4 + p][0] = vc[2]; heroes_cb_[4 + p][1] = 0.6f * hh; heroes_cb_[4 + p][2] = 1.0f;
        }
        // ---- slots: keep the ones already following a key, then free ones
        for (Slot& s : slots_) s.active = false;
        for (uint32_t k = 0; k < nt; ++k) {
            int slot = -1;
            for (int s = 0; s < kSlots; ++s) if (slots_[s].used && slots_[s].key == tg[k].key) { slot = s; break; }
            if (slot < 0) for (int s = 0; s < kSlots; ++s) if (!slots_[s].used) { slot = s; slots_[s] = Slot{}; slots_[s].used = true; slots_[s].key = tg[k].key; break; }
            if (slot < 0) continue;
            Slot& s = slots_[slot];
            s.active = true;
            s.death = tg[k].death;
            std::memcpy(s.tint, tg[k].tint, 12); s.strength = tg[k].strength;
            std::memcpy(s.now_centre, tg[k].centre, 12);
            const float interval = s.death ? kDeathInterval : kInterval;
            if (s.snaps_taken && now - s.last_snap < interval) continue;
            // capture now into the next snapshot of the ring
            float vc[3], px, py;
            post::to_view(v, tg[k].centre, vc);
            if (!spfx_project(v, vc, px, py)) continue;
            const float hx = tg[k].ext[0] * post::px_per_world_x(v, vc[2]), hy = tg[k].ext[1] * post::px_per_world(v, vc[2]);
            if (hx < 4.0f || hy < 4.0f || hx > v.width || hy > v.height) continue;
            const int r = s.next;
            s.next = (s.next + 1) % kSnaps;
            Snap& sn = s.snap[r];
            sn.valid = true; sn.time = now;
            std::memcpy(sn.centre, tg[k].centre, 12);
            sn.ext[0] = tg[k].ext[0]; sn.ext[1] = tg[k].ext[1]; sn.band = tg[k].band;
            s.last_snap = now; ++s.snaps_taken;
            EI& c = capture_[nc_++];
            c = EI{};
            c.a[0] = static_cast<float>(r * kTile); c.a[1] = static_cast<float>(slot * kTile); c.a[2] = static_cast<float>(kTile);
            c.b[0] = px; c.b[1] = py; c.b[2] = hx; c.b[3] = hy;
            c.c[0] = vc[2]; c.c[1] = tg[k].band; c.c[2] = static_cast<float>(tg[k].hero);
            capture_node_[nc_ - 1] = tg[k].node;
        }
        // ---- echoes: the stored snapshots younger than the echo life, oldest faintest
        for (int si = 0; si < kSlots; ++si) {
            Slot& s = slots_[si];
            if (!s.used) continue;
            const float interval = s.death ? kDeathInterval : kInterval;
            const float max_life = s.death ? kDeathLife : kLife;
            const float fade_time = s.death ? kDeathFadeTime : kFadeTime;
            const float min_move = s.death ? kDeathMinMove : kMinMove;
            const float max_op = s.death ? kDeathMaxOpacity : kMaxOpacity;
            bool any = false;
            for (int r = 0; r < kSnaps; ++r) {
                Snap& sn = s.snap[r];
                if (!sn.valid) continue;
                const float age = now - sn.time;
                if (age > max_life) { sn.valid = false; continue; }
                any = true;
                if (age < 0.5f * interval || ng_ >= kMaxInst) continue;          // the live body itself
                // only where the target moved since this sample: against the next newer sample (or where it is now)
                const float* newer = s.active ? s.now_centre : nullptr;
                float best_t = 1e30f;
                for (int q = 0; q < kSnaps; ++q)
                    if (q != r && s.snap[q].valid && s.snap[q].time > sn.time && s.snap[q].time < best_t) { best_t = s.snap[q].time; newer = s.snap[q].centre; }
                if (!newer) continue;
                float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = newer[k] - sn.centre[k]; d2 += d * d; }
                if (d2 < (min_move * u) * (min_move * u)) continue;
                float drift_c[3] = {sn.centre[0], sn.centre[1] + (s.death ? 0.45f * age : 0.0f), sn.centre[2]};
                float vc[3], px, py;
                post::to_view(v, drift_c, vc);
                if (!spfx_project(v, vc, px, py)) continue;
                const float age01 = std::clamp(age / fade_time, 0.0f, 1.0f);
                const float fade = std::max(0.0f, 1.0f - age01);
                if (fade <= 0.0f) continue;
                EI& g = ghost_[ng_++];
                g = EI{};
                g.a[0] = px; g.a[1] = py;
                g.a[2] = sn.ext[0] * post::px_per_world_x(v, vc[2]); g.a[3] = sn.ext[1] * post::px_per_world(v, vc[2]);
                g.b[0] = static_cast<float>(r * kTile); g.b[1] = static_cast<float>(si * kTile); g.b[2] = static_cast<float>(kTile);
                const float mx = std::max({s.tint[0], s.tint[1], s.tint[2], 1e-3f});
                for (int k = 0; k < 3; ++k) g.c[k] = s.tint[k] / mx;
                g.c[3] = max_op * std::min(1.0f, s.strength) * fade;
                g.d[0] = vc[2] + 0.35f * sn.band; g.d[1] = sn.band;
                g.d[2] = s.death ? 1.0f : 0.0f; g.d[3] = age01;
            }
            if (!any && !s.active) s = Slot{};
        }
        if (log_ >= 3 || (log_ >= 2 && (nc_ || ng_ || nt))) {
            std::fprintf(stderr, "spfx echo: %u targets, %u captures, %u echoes; hero speed u/s", nt, nc_, ng_);
            for (int p = 0; p < 4; ++p) std::fprintf(stderr, " %.1f", speed_[p] / std::max(u, 1e-3f));
            std::fprintf(stderr, "\n");
        }
    }

    void record(const SpfxRecordContext& c) override {
        timer_.stamp(c.cmd, c.ctx_index, 0);
        if (!srv_made_) {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Texture2D.MipLevels = 1;
            c.device->CreateShaderResourceView(atlas_, &sd, c.srv_cpu(c.user, c.layer_slot, 0));
            srv_made_ = true;
        }
        CaptureCB cb{};
        post::fill_prelude(cb.p, *c.view, quality_, 0.0f);
        std::memcpy(cb.heroes, heroes_cb_, sizeof heroes_cb_);
        if (nc_ && c.copy_scene_colour) {
            const D3D12_GPU_VIRTUAL_ADDRESS cba = post::upload_cb(c, cb);
            const bool masked = c.draw_node_mask && ensure_mask(c);
            if (log_ >= 3 && !masked) std::fprintf(stderr, "spfx echo: no node mask (hook %s), depth key\n", c.draw_node_mask ? "on" : "off");
            for (uint32_t i = 0; i < nc_; ++i) capture_[i].c[3] = masked && capture_node_[i] ? 1.0f : 0.0f;
            const D3D12_GPU_VIRTUAL_ADDRESS sb = post::upload_data(c, capture_, nc_ * static_cast<uint32_t>(sizeof(EI)));
            if (cba && sb) {
                const D3D12_GPU_DESCRIPTOR_HANDLE scene = c.copy_scene_colour(c.user);
                const D3D12_CPU_DESCRIPTOR_HANDLE atlas_rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
                D3D12_CPU_DESCRIPTOR_HANDLE mask_rtv = atlas_rtv;
                mask_rtv.ptr += rtv_step_;
                const D3D12_VIEWPORT avp{0, 0, static_cast<float>(kAtlasW), static_cast<float>(kAtlasH), 0, 1};
                const D3D12_RECT asr{0, 0, static_cast<LONG>(kAtlasW), static_cast<LONG>(kAtlasH)};
                auto bind_capture = [&]() {
                    c.cmd->OMSetRenderTargets(1, &atlas_rtv, FALSE, nullptr);
                    c.cmd->RSSetViewports(1, &avp);
                    c.cmd->RSSetScissorRects(1, &asr);
                    post::bind_common(c, root_, cba, sb);
                    c.cmd->SetGraphicsRootDescriptorTable(2, scene);
                    if (masked) c.cmd->SetGraphicsRootDescriptorTable(3, c.srv_gpu(c.user, c.layer_slot, 1));
                    c.cmd->SetPipelineState(pso_capture_);
                };
                transition(c, atlas_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                for (uint32_t i = 0; i < nc_; ++i) {
                    const bool use_mask = masked && capture_node_[i];
                    if (use_mask) {
                        // the target's own mesh only: its node subtree (hero) or the effect node (WAR_PWRC2)
                        transition(c, mask_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                        const float zero[4] = {0, 0, 0, 0};
                        c.cmd->ClearRenderTargetView(mask_rtv, zero, 0, nullptr);
                        post::restore_view_state(c);
                        c.draw_node_mask(c.user, &capture_node_[i], 1, mask_rtv);
                        if (log_ >= 3) std::fprintf(stderr, "spfx echo: capture %u from the node mask of %08X\n", i, capture_node_[i]);
                        transition(c, mask_, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                    }
                    if (i == 0 || use_mask || (masked && capture_node_[i - 1])) bind_capture();
                    // SV_InstanceID does not include StartInstanceLocation: point the instance buffer at capture i instead
                    c.cmd->SetGraphicsRootShaderResourceView(4, sb + static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(i) * sizeof(EI));
                    c.cmd->DrawInstanced(6, 1, 0, 0);
                }
                transition(c, atlas_, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                post::restore_view_state(c);
            }
        }
        if (ng_) {
            const D3D12_GPU_VIRTUAL_ADDRESS cba = post::upload_cb(c, cb);
            const D3D12_GPU_VIRTUAL_ADDRESS sb = post::upload_data(c, ghost_, ng_ * static_cast<uint32_t>(sizeof(EI)));
            if (cba && sb) {
                post::bind_common(c, root_, cba, sb);
                c.cmd->SetGraphicsRootDescriptorTable(3, c.srv_gpu(c.user, c.layer_slot, 0));
                c.cmd->SetPipelineState(pso_echo_);
                c.cmd->DrawInstanced(6, ng_, 0, 0);
            }
        }
        timer_.stamp(c.cmd, c.ctx_index, 1);
    }
    static void transition(const SpfxRecordContext& c, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER t{};
        t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; t.Transition.pResource = r;
        t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        t.Transition.StateBefore = a; t.Transition.StateAfter = b;
        c.cmd->ResourceBarrier(1, &t);
    }
    // The R8 node mask at render size (created on first use, recreated when the size changes; a mask still in use by a
    // frame in flight is kept one more frame before release).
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
        mask_->SetName(L"special fx echo node mask");
        D3D12_CPU_DESCRIPTOR_HANDLE mrtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        mrtv.ptr += rtv_step_;
        dev_->CreateRenderTargetView(mask_, nullptr, mrtv);
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R8_UNORM; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        c.device->CreateShaderResourceView(mask_, &sd, c.srv_cpu(c.user, c.layer_slot, 1));
        mask_w_ = w; mask_h_ = h;
        return true;
    }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) override { timer_.resolve(cmd, ctx); }
    double read_ms(ID3D12CommandQueue* q, unsigned ctx) override { return timer_.read_ms(q, ctx); }
    void shutdown() override {
        post::rel(pso_capture_); post::rel(pso_echo_); post::rel(root_); post::rel(atlas_); post::rel(rtv_heap_);
        post::rel(mask_); post::rel(mask_old_);
        timer_.release(); post::rel(dev_);
    }
    ~SpfxEchoLayer() override { shutdown(); }

private:
    struct EI { float a[4]; float b[4]; float c[4]; float d[4]; };
    struct CaptureCB { post::PreludeCB p; float heroes[8][4]; };
    static_assert(sizeof(EI) == 64);
    struct Target { int hero = -1; uint32_t node = 0; uint64_t key = 0; float centre[3] = {}; float ext[2] = {}; float band = 1; float tint[3] = {1, 1, 1}; float strength = 1; bool death = false; };
    struct Snap { bool valid = false; float time = 0; float centre[3] = {}; float ext[2] = {}; float band = 1; };
    static constexpr int kSlots = 8, kSnaps = 4;
    static constexpr uint32_t kTile = 256, kAtlasW = 1024, kAtlasH = 2048, kMaxInst = kSlots * kSnaps;
    static constexpr float kInterval = 8.0f / 60.0f / 3.0f;   // three echoes over 8 frames
    static constexpr float kLife = 9.0f / 60.0f;
    static constexpr float kFadeTime = 8.0f / 60.0f;          // opacity reaches 0 at 8 frames
    static constexpr float kMaxOpacity = 0.35f;
    static constexpr float kMinMove = 0.25f;                   // u between samples, else no echo (stationary, idle sway)
    static constexpr float kDeathInterval = 0.068f;            // haunting slower phantom afterimages for Death
    static constexpr float kDeathLife = 0.42f;
    static constexpr float kDeathFadeTime = 0.38f;
    static constexpr float kDeathMaxOpacity = 0.58f;
    static constexpr float kDeathMinMove = 0.14f;
    struct Slot {
        bool used = false, active = false, death = false;
        uint64_t key = 0;
        float tint[3] = {1, 1, 1}, strength = 1;
        float last_snap = -1e9f;
        float now_centre[3] = {};
        uint32_t snaps_taken = 0;
        int next = 0;
        Snap snap[kSnaps];
    };
    ID3D12Device* dev_ = nullptr;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_capture_ = nullptr;
    ID3D12PipelineState* pso_echo_ = nullptr;
    ID3D12Resource* atlas_ = nullptr;
    ID3D12DescriptorHeap* rtv_heap_ = nullptr;
    ID3D12Resource* mask_ = nullptr;
    ID3D12Resource* mask_old_ = nullptr;
    uint32_t mask_w_ = 0, mask_h_ = 0;
    SIZE_T rtv_step_ = 0;
    uint32_t capture_node_[kMaxInst] = {};
    bool srv_made_ = false;
    post::Timer timer_;
    post::HeroHold hold_;
    Slot slots_[kSlots];
    EI capture_[kMaxInst] = {}, ghost_[kMaxInst] = {};
    float heroes_cb_[8][4] = {};
    uint32_t nc_ = 0, ng_ = 0;
    float last_time_ = -1e9f;
    bool hero_seen_[4] = {};
    float hero_pos_[4][3] = {}, hero_t_[4] = {}, speed_[4] = {};
    uint8_t quality_ = 0;
    int log_ = 0;
};

inline std::unique_ptr<SpfxLayer> make_spfx_layer_echo() { return std::make_unique<SpfxEchoLayer>(); }

} // namespace gdl::spfx
