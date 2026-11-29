#pragma once
// Victim reaction to a non-lethal hit (kDamageReactions), applied to the displayed frame before it is drawn:
//  1. hit-stop: the body's pose is held for a few frames from the first frame the hit is shown,
//  2. then blends back to the live pose,
//  3. while a squash along the blow (and a slight stretch up and recoil lean away from the attacker) springs back.
// Visual only: the guest keeps running and is never written; the held pose and the squash pivot on the feet.
// Objects belong to a hit when their node or an ancestor (node +0x18, as the renderer's flash walk) is the
// creature node in SceneHit. The modified frame is also next frame's motion-vector history, so they stay coherent.
// special_fx §4F (docs/EFFECTS_OVERHAUL_PLAN.md): with weight scaling on, a hit is attributed to the attacking player through
// the hero state (the player running a weighted special move on the far side of the blow) and its hit-stop and squash are
// scaled by the move's weight: W1 0.5x, W2 1x, W3 1.4x, W4 1.8x; other hits keep 1x. Off (the default) the reaction is
// exactly the one without special_fx.

#include "scene/scene_capture.h"
#include "scene/scene_gore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace gdl::scene_render {

struct HitReactionShape {
    float hold = 0.0f;   // 1 = held pose, 0 = live pose
    float squash = 0.0f; // signed squash amount (overshoots below 0 on the rebound)
    bool active = false;
};

// Timing of one hit at `age` seconds after it was observed.
// `scale` (special_fx §4F weight of the attack, 1 = unchanged) lengthens the hit-stop and deepens the squash.
inline HitReactionShape hit_reaction_shape(float age, float strength, float scale = 1.0f) {
    HitReactionShape s;
    const float stop = (0.045f + 0.035f * strength) * scale;    // 3..5 frames at 60 Hz (x scale)
    constexpr float kBlend = 0.06f, kSpring = 0.24f;
    if (!(age >= 0.0f) || age >= stop + kSpring) return s;
    s.active = true;
    const float base = 0.06f + 0.07f * strength;
    const float amp = strength > 0.0f ? (scale == 1.0f ? base : std::min(base * scale, std::max(base, 0.30f))) : 0.0f;
    if (age < stop) {
        s.hold = 1.0f;
        s.squash = amp * std::min(1.0f, age / 0.016f + 0.5f);   // snaps in on the first frame
    } else {
        const float t = age - stop;
        const float b = std::clamp(t / kBlend, 0.0f, 1.0f);
        s.hold = 1.0f - b * b * (3.0f - 2.0f * b);
        s.squash = amp * std::exp(-t / 0.07f) * std::cos(t * 26.0f);
    }
    return s;
}

// World-space reaction matrix about the feet: squash along the blow (dx, dz), stretch up, lean the top away.
// Columns are basis vectors (the Mat34 layout of scene_capture), translation in [9..11].
inline gdl::scene::Mat34 hit_reaction_matrix(float squash, float dx, float dz, float height, const float pivot[3]) {
    const float sd = 1.0f - squash, su = 1.0f + 0.5f * squash;
    const float lean = 0.35f * squash;                        // horizontal displacement per unit of height
    const float d[3] = {dx, 0.0f, dz};
    gdl::scene::Mat34 m{};
    // M = I + (sd-1) d d^T + (su-1) u u^T + lean d u^T   (u = world up)
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            m[3 * c + r] = (r == c ? 1.0f : 0.0f) + (sd - 1.0f) * d[r] * d[c] +
                           (c == 1 && r == 1 ? su - 1.0f : 0.0f) + (c == 1 ? lean * d[r] : 0.0f);
    (void)height;
    for (int r = 0; r < 3; ++r) {
        float mp = 0.0f;
        for (int c = 0; c < 3; ++c) mp += m[3 * c + r] * pivot[c];
        m[9 + r] = pivot[r] - mp;
    }
    return m;
}

// special_fx §4F: weight of a running player action (mirror of gdl::spfx::action_weight, special_fx/spfx_classify.h;
// 0xFF = no weighted move) and the impact scale of each weight.
inline uint8_t hit_action_weight(int32_t a) {
    if (a >= 0x3D && a <= 0x44) return 2;                   // turbo A (incl. 0x44 throw release)
    if (a == 0x45) return 3;                                // turbo B
    if (a == 0x46) return 4;                                // turbo C
    if (a == 0x71 || a == 0x77) return 4;                   // COMBOWAR3 / COMBODWF3
    if ((a >= 0x47 && a <= 0x49) || (a >= 0x6F && a <= 0x7A)) return 3;   // team combos
    if (a == 0x5C || a == 0x5D) return 3;                   // magic area blast
    if (a == 0x5E || a == 0x5F) return 1;                   // magic shot
    if (a >= 0x50 && a <= 0x5A) return 2;                   // super shot, breath, hammer, boss gauntlets
    if (a >= 0x4A && a <= 0x4F) return 1;                   // ranged shots
    if (a >= 0x14 && a <= 0x16) return 2;                   // grab-kill
    return 0xFF;
}
inline float hit_weight_scale(uint8_t w) {
    static constexpr float k[5] = {1.0f, 0.5f, 1.0f, 1.4f, 1.8f};
    return w < 5 ? k[w] : 1.0f;
}
// The attacker of `hit` among the players: present, running a weighted move, on the side the blow came from (`dir`
// points away from the attacker) and the nearest such. Returns the impact scale (1 when no player is found).
inline float hit_attack_scale(const gdl::scene::SceneFrame& f, const gdl::scene::SceneHit& hit) {
    if (!f.heroes_valid || !hit.node) return 1.0f;
    float best = 1e30f, scale = 1.0f;
    for (const auto& h : f.heroes) {
        if (!h.present) continue;
        const uint8_t w = hit_action_weight(h.action);
        if (w == 0xFF) continue;
        const float dx = hit.pivot[0] - h.centre[0], dz = hit.pivot[2] - h.centre[2];
        const float d = std::sqrt(dx * dx + dz * dz);
        const float reach = w == 1 ? 60.0f : 30.0f;         // ranged shots fly further than melee specials reach
        if (d > reach * std::max(1.0f, hit.height * 0.5f)) continue;
        if (d > 1e-3f && (dx * hit.dir[0] + dz * hit.dir[1]) / d < 0.2f) continue;   // the blow travels away from it
        if (d < best) { best = d; scale = hit_weight_scale(w); }
    }
    return scale;
}

class HitReactor {
public:
    void reset() { held_.clear(); scales_.fill(Scale{}); }
    // special_fx §4F weight scaling: 1 on, 0 off, -1 (default) from GDL_SCENE_SPECIAL_FX (unset / 0 / off = off).
    void set_weight_scaling(int on) { weight_scaling_ = on; }
    bool weight_scaling() const {
        if (weight_scaling_ >= 0) return weight_scaling_ != 0;
        const char* e = std::getenv("GDL_SCENE_SPECIAL_FX");
        return e && *e && !(e[0] == '0' && !e[1]) && std::strcmp(e, "off") != 0;
    }
    // The scale given to the hit in `slot` this frame (1 without weight scaling).
    float scale_of(unsigned slot) const { return slot < scales_.size() ? scales_[slot].scale : 1.0f; }

    void apply(const gdl::scene::GuestRam& ram, gdl::scene::SceneFrame& frame) {
        const float now = frame.state.game_time;
        std::array<HitReactionShape, std::tuple_size_v<decltype(frame.gore.hits)>> shapes{};
        bool any = false;
        const bool weighted = weight_scaling();
        for (size_t i = 0; i < shapes.size(); ++i) {
            const auto& hit = frame.gore.hits[i];
            Scale& sc = scales_[i];
            if (!hit.node) { sc = Scale{}; continue; }
            if (!weighted) sc = Scale{};
            else if (sc.node != hit.node || sc.born != hit.born) sc = Scale{hit.node, hit.born, hit_attack_scale(frame, hit)};   // fixed at the hit's birth
            shapes[i] = weighted ? hit_reaction_shape(now - hit.born, hit.strength, sc.scale) : hit_reaction_shape(now - hit.born, hit.strength);
            any |= shapes[i].active;
        }
        // forget poses of hits that are over or replaced
        for (auto it = held_.begin(); it != held_.end();) {
            const unsigned slot = it->second.slot;
            const auto& hit = frame.gore.hits[slot];
            if (!shapes[slot].active || hit.node != it->second.creature || hit.born != it->second.born) it = held_.erase(it);
            else ++it;
        }
        if (!any) return;
        for (auto& o : frame.objects) {
            const int slot = owner(ram, o, frame.gore.hits, shapes);
            if (slot < 0) continue;
            const auto& hit = frame.gore.hits[slot];
            const HitReactionShape& s = shapes[slot];
            const uint64_t key = (uint64_t(o.node) << 32) ^ o.obj_id;
            auto [it, fresh] = held_.try_emplace(key, Held{o.world, hit.node, hit.born, static_cast<unsigned>(slot)});
            if (!fresh && (it->second.creature != hit.node || it->second.born != hit.born))
                it->second = Held{o.world, hit.node, hit.born, static_cast<unsigned>(slot)};
            gdl::scene::Mat34 w = o.world;
            if (s.hold > 0.0f) for (int k = 0; k < 12; ++k) w[k] += (it->second.world[k] - w[k]) * s.hold;
            if (s.squash != 0.0f && hit.strength > 0.0f) {
                const gdl::scene::Mat34 m = hit_reaction_matrix(s.squash, hit.dir[0], hit.dir[1], hit.height, hit.pivot);
                w = gdl::scene::mat_concat(m, w);
            }
            o.world = w;
            o.model_view = gdl::scene::mat_concat(frame.view.view_matrix, w);
        }
    }

private:
    struct Held {
        gdl::scene::Mat34 world{};
        uint32_t creature = 0;
        float born = 0.0f;
        unsigned slot = 0;
    };
    template <class Hits, class Shapes>
    static int owner(const gdl::scene::GuestRam& ram, const gdl::scene::SceneObject& o, const Hits& hits, const Shapes& shapes) {
        uint32_t node = o.node;
        for (unsigned depth = 0; node && depth < 12; ++depth) {
            for (size_t i = 0; i < hits.size(); ++i)
                if (shapes[i].active && hits[i].node == node) return static_cast<int>(i);
            if (!ram.ok(node, 0x1Cu)) break;
            node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
        }
        return -1;
    }
    std::unordered_map<uint64_t, Held> held_;
    struct Scale { uint32_t node = 0; float born = 0.0f; float scale = 1.0f; };
    std::array<Scale, 25> scales_{};
    int weight_scaling_ = -1;
};

} // namespace gdl::scene_render
