#pragma once
#include "scene/scene_capture.h"
#include "scene/gore_fx.h"
#include "gore_fx_material.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace gdl::scene_render {

// Stains are evaluated on mesh fragments, so they cannot paint sky or bridge a hole.
// Object-local storage follows articulated parts without additional decal draw calls.
struct SurfaceStain {
    std::array<float, 4> sphere{}, pigment{};
    float born = 0;
};
inline float body_stain_alpha(float now, float born) {
    return std::clamp(1.0f - (now - born) / 30.0f, 0.0f, 1.0f);
}
class GoreStains {
    struct Entry {
        std::array<SurfaceStain, 8> stains{};
        uint32_t last = 0, next = 0, objdef = 0;
        bool body = false;
    };
    std::unordered_map<uint64_t, Entry> entries_;
    // Nearby character staining (GoreFxActorStain): at most two fading stains per actor mesh, kept in object space so
    // they follow the body. Separate from the level stains (bodies took the bead pattern of every kill before, 2026-12-05).
    struct ActorEntry {
        std::array<SurfaceStain, 2> stains{};
        std::array<float, 2> life{}, peak{};
        uint32_t last = 0, next = 0, objdef = 0;
    };
    std::unordered_map<uint64_t, ActorEntry> actors_;
    uint64_t epoch_ = 0;
    float sweep_ = -1;
public:
    void begin(uint64_t epoch, bool enabled, float now = 0) {
        if (!enabled || epoch != epoch_) { entries_.clear(); actors_.clear(); }
        epoch_ = epoch;
        if (now < sweep_ || now - sweep_ >= 1.0f) {
            std::erase_if(entries_, [&](const auto& item) {
                if (!item.second.body) return false;
                return std::none_of(item.second.stains.begin(), item.second.stains.end(), [&](const auto& stain) {
                    return stain.pigment[3] > 0 && body_stain_alpha(now, stain.born) > 0;
                });
            });
            std::erase_if(actors_, [&](const auto& item) {
                for (unsigned i = 0; i < 2; ++i)
                    if (item.second.life[i] > 0 && now - item.second.stains[i].born < item.second.life[i]) return false;
                return true;
            });
            sweep_ = now;
        }
    }
    std::array<SurfaceStain, 8> sample(const scene::SceneObject& o,
            const scene::GoreState& gore, float now, bool body) {
        const uint64_t key = (uint64_t(o.generation) << 32) | o.node;
        auto found = entries_.find(key);
        if (found == entries_.end() && gore.splashes.empty()) return {};
        const auto& m = o.world;
        // Full affine inverse: player scales and mirrored limbs need more than a transpose.
        const float cross[3][3] = {
            {m[4]*m[8]-m[5]*m[7], m[5]*m[6]-m[3]*m[8], m[3]*m[7]-m[4]*m[6]},
            {m[7]*m[2]-m[8]*m[1], m[8]*m[0]-m[6]*m[2], m[6]*m[1]-m[7]*m[0]},
            {m[1]*m[5]-m[2]*m[4], m[2]*m[3]-m[0]*m[5], m[0]*m[4]-m[1]*m[3]}};
        const float det = m[0]*cross[0][0]+m[1]*cross[0][1]+m[2]*cross[0][2];
        if (!std::isfinite(det) || std::abs(det) < 1e-7f) return {};
        float scale = 0;
        for (int a = 0; a < 3; ++a)
            scale = std::max(scale, std::sqrt(m[a*3]*m[a*3]+m[a*3+1]*m[a*3+1]+m[a*3+2]*m[a*3+2]));
        if (found != entries_.end() && (found->second.objdef != o.objdef || found->second.body != body)) {
            entries_.erase(found); found = entries_.end();
        }
        for (const auto& splash : gore.splashes) {
            if (now < splash.born || now - splash.born > 0.35f ||
                (found != entries_.end() && splash.id <= found->second.last)) continue;
            const float d[3] = {splash.center[0]-m[9], splash.center[1]-m[10], splash.center[2]-m[11]};
            const float reach = splash.radius + std::max(o.radius, 0.0f) * scale;
            if (d[0]*d[0]+d[1]*d[1]+d[2]*d[2] > reach*reach) continue;
            if (found == entries_.end()) {
                // Bounded level storage. Existing surfaces retain their marks at saturation.
                if (entries_.size() >= 4096) break;
                found = entries_.emplace(key, Entry{}).first;
                found->second.objdef = o.objdef; found->second.body = body;
            }
            auto& entry = found->second;
            auto& stain = entry.stains[entry.next++ % (body ? 6u : 8u)];
            for (int a = 0; a < 3; ++a) {
                stain.sphere[a] = (cross[a][0]*d[0]+cross[a][1]*d[1]+cross[a][2]*d[2]) / det;
                stain.pigment[a] = splash.colour[a];
            }
            stain.sphere[3] = splash.radius / std::max(scale, 0.001f);
            stain.pigment[3] = body ? 0.66f : 0.78f; stain.born = splash.born;
            entry.last = splash.id;
        }
        if (found == entries_.end()) return {};
        auto result = found->second.stains;
        for (auto& stain : result)
            if (body) stain.pigment[3] *= body_stain_alpha(now, stain.born);
        return result;
    }
    std::array<SurfaceStain, 8> sample_actor(const scene::SceneObject& o, const scene::GoreFx& fx, float now) {
        const uint64_t key = (uint64_t(o.generation) << 32) | o.node;
        auto found = actors_.find(key);
        if (found == actors_.end() && fx.actor_stains.empty()) return {};
        const auto& m = o.world;
        const float cross[3][3] = {
            {m[4]*m[8]-m[5]*m[7], m[5]*m[6]-m[3]*m[8], m[3]*m[7]-m[4]*m[6]},
            {m[7]*m[2]-m[8]*m[1], m[8]*m[0]-m[6]*m[2], m[6]*m[1]-m[7]*m[0]},
            {m[1]*m[5]-m[2]*m[4], m[2]*m[3]-m[0]*m[5], m[0]*m[4]-m[1]*m[3]}};
        const float det = m[0]*cross[0][0]+m[1]*cross[0][1]+m[2]*cross[0][2];
        if (!std::isfinite(det) || std::abs(det) < 1e-7f) return {};
        float scale = 0;
        for (int a = 0; a < 3; ++a)
            scale = std::max(scale, std::sqrt(m[a*3]*m[a*3]+m[a*3+1]*m[a*3+1]+m[a*3+2]*m[a*3+2]));
        if (found != actors_.end() && found->second.objdef != o.objdef) { actors_.erase(found); found = actors_.end(); }
        for (const auto& st : fx.actor_stains) {
            if (!st.id || now < st.born || now - st.born > 0.35f || (found != actors_.end() && st.id <= found->second.last)) continue;
            const float d[3] = {st.center[0]-m[9], st.center[1]-m[10], st.center[2]-m[11]};
            const float reach = st.radius + std::max(o.radius, 0.0f) * scale;
            if (d[0]*d[0]+d[1]*d[1]+d[2]*d[2] > reach*reach) continue;
            if (found == actors_.end()) {
                if (actors_.size() >= 512) break;
                found = actors_.emplace(key, ActorEntry{}).first;
                found->second.objdef = o.objdef;
            }
            auto& entry = found->second;
            const unsigned slot = entry.next++ % 2u;
            auto& stain = entry.stains[slot];
            const auto& look = fluid_look(st.fluid);
            for (int a = 0; a < 3; ++a) {
                stain.sphere[a] = (cross[a][0]*d[0]+cross[a][1]*d[1]+cross[a][2]*d[2]) / det;
                stain.pigment[a] = look.additive ? look.fresh[a] * 0.5f : look.fresh[a];
            }
            stain.sphere[3] = st.radius / std::max(scale, 0.001f);
            stain.born = st.born;
            entry.life[slot] = std::max(0.5f, st.life);
            entry.peak[slot] = std::clamp(st.alpha, 0.0f, 0.6f);   // never a dark mottle over the whole body
            entry.last = st.id;
        }
        if (found == actors_.end()) return {};
        std::array<SurfaceStain, 8> result{};
        for (unsigned i = 0; i < 2; ++i) {
            const auto& e = found->second;
            if (e.life[i] <= 0) continue;
            result[i] = e.stains[i];
            result[i].pigment[3] = e.peak[i] * std::clamp(1.0f - (now - e.stains[i].born) / e.life[i], 0.0f, 1.0f);
        }
        return result;
    }
};
} // namespace gdl::scene_render
