#pragma once
// Destruction lights (docs/NEXTGEN_GORE.md section 8) merged into the frame's existing dynamic-light list
// (gdl::rt::Params::lights, the list gather_dynamic_lights builds in view space). Gore lights never take more than a
// quarter of the budget, never displace a stronger light, merge when several deaths flash together (chain kills share
// one light), and their radius is capped so no event lights the whole screen.
#include "scene/gore_fx.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gdl::scene_render {

// Envelope 0..1 of a destruction light at `age` (deterministic flicker from the seed and game time).
inline float gore_light_envelope(const scene::GoreFxLight& l, float age, float now) {
    if (!(age >= 0.0f) || age >= l.duration || l.duration <= 0.0f) return 0.0f;
    const float t = age / l.duration;
    const float ph = static_cast<float>(l.seed & 1023u) * 0.0061f;
    switch (l.kind) {
    case scene::GoreLightKind::kInfernal:
        return (1.0f - t) * (1.0f - t) * (0.78f + 0.22f * std::sin(now * 37.0f + ph) * std::cos(now * 23.0f + ph * 1.7f));
    case scene::GoreLightKind::kIce: {
        const float attack = std::min(1.0f, age / 0.03f);
        return attack * std::exp(-5.0f * t);
    }
    case scene::GoreLightKind::kAcid:
        return std::min(1.0f, age / 0.08f) * (1.0f - t) * (0.9f + 0.1f * std::sin(now * 9.0f + ph));
    case scene::GoreLightKind::kSpectral:
        return std::sin(3.14159265f * t) * (0.85f + 0.15f * std::sin(now * 6.0f + ph));
    case scene::GoreLightKind::kSparks: {
        const uint32_t tick = static_cast<uint32_t>(now * 40.0f) * 2654435761u ^ l.seed * 40503u;
        return (1.0f - t) * (((tick >> 13) & 3u) ? 1.0f : 0.35f);
    }
    case scene::GoreLightKind::kShockwave:
        return (1.0f - t) * std::min(1.0f, age / 0.05f);
    default:
        return (1.0f - t) * (1.0f - t);
    }
}
inline float gore_light_radius(const scene::GoreFxLight& l, float age) {
    const float cap = l.kind == scene::GoreLightKind::kShockwave ? 14.0f : 9.0f;   // never a full-screen light
    float r = l.radius;
    if (l.kind == scene::GoreLightKind::kShockwave && l.duration > 0.0f)
        r *= 0.35f + 0.65f * std::clamp(age / l.duration, 0.0f, 1.0f);
    return std::clamp(r, 0.5f, cap);
}

// World-space colour a destruction light adds at `p` (CPU estimate for the unlit gore draws themselves).
inline void gore_lights_at(const scene::GoreFx& fx, float now, const float p[3], float out[3]) {
    out[0] = out[1] = out[2] = 0.0f;
    for (const auto& l : fx.lights) {
        const float age = now - l.born;
        const float e = gore_light_envelope(l, age, now);
        if (e <= 0.0f) continue;
        const float r = gore_light_radius(l, age);
        const float d2 = (p[0] - l.position[0]) * (p[0] - l.position[0]) + (p[1] - l.position[1]) * (p[1] - l.position[1]) +
                         (p[2] - l.position[2]) * (p[2] - l.position[2]);
        if (d2 >= r * r) continue;
        const float f = 1.0f - std::sqrt(d2) / r;
        const float w = e * l.intensity * f * f;
        for (int k = 0; k < 3; ++k) out[k] += l.colour[k] * w;
    }
    for (int k = 0; k < 3; ++k) out[k] = std::min(out[k], 1.2f);
}

// Adds the active destruction lights to `p` (view-space light list of at most `limit` entries). `to_view` maps a
// world point to view space (mat_xform with the view matrix). Returns the number of gore lights placed.
template <class Params, class ToView>
unsigned gore_fx_add_lights(const scene::GoreFx& fx, float now, Params& p, unsigned limit, ToView&& to_view) {
    if (fx.lights.empty() || limit == 0) return 0;
    limit = std::min<unsigned>(limit, static_cast<unsigned>(sizeof(p.lights) / sizeof(p.lights[0])));
    const unsigned own_max = std::max(1u, limit / 4u);
    struct Cand { float pos[3], rgb[3], energy, range, score; scene::GoreLightKind kind; };
    Cand cand[scene::GoreFx::kMaxLights];
    unsigned n = 0;
    for (const auto& l : fx.lights) {
        const float age = now - l.born;
        const float e = gore_light_envelope(l, age, now);
        if (e <= 0.01f) continue;
        Cand c{};
        to_view(l.position, c.pos);
        c.range = gore_light_radius(l, age);
        if (c.pos[2] + c.range <= 0.0f) continue;                       // behind the camera
        const float peak = std::max({l.colour[0], l.colour[1], l.colour[2], 1e-3f});
        for (int k = 0; k < 3; ++k) c.rgb[k] = l.colour[k] / peak;
        c.energy = std::min(2.2f, e * l.intensity * peak);
        c.kind = l.kind;
        const float dist = std::sqrt(c.pos[0] * c.pos[0] + c.pos[1] * c.pos[1] + c.pos[2] * c.pos[2]);
        c.score = c.energy * c.range / (dist + c.range) * (1.0f + 0.5f * l.priority);
        // chain kills: a light of the same kind nearby absorbs this one (shared flash, a little brighter)
        bool merged = false;
        for (unsigned i = 0; i < n && !merged; ++i) {
            if (cand[i].kind != c.kind) continue;
            float d2 = 0.0f;
            for (int k = 0; k < 3; ++k) d2 += (cand[i].pos[k] - c.pos[k]) * (cand[i].pos[k] - c.pos[k]);
            const float sep = 0.5f * std::max(cand[i].range, c.range);
            if (d2 > sep * sep) continue;
            Cand& o = cand[i];
            const float w = c.energy / std::max(1e-3f, o.energy + c.energy);
            for (int k = 0; k < 3; ++k) o.pos[k] += (c.pos[k] - o.pos[k]) * w;
            o.energy = std::min(2.2f, std::max(o.energy, c.energy) * 1.15f);
            o.range = std::min(14.0f, std::max(o.range, c.range) * 1.1f);
            o.score = std::max(o.score, c.score) * 1.1f;
            merged = true;
        }
        if (!merged && n < scene::GoreFx::kMaxLights) cand[n++] = c;
    }
    std::sort(cand, cand + n, [](const Cand& a, const Cand& b) { return a.score > b.score; });
    auto score_of = [&](unsigned i) {
        const auto& l = p.lights[i];
        const float d = std::sqrt(l.position_range[0] * l.position_range[0] + l.position_range[1] * l.position_range[1] +
                                  l.position_range[2] * l.position_range[2]);
        const float peak = std::max({l.color_intensity[0], l.color_intensity[1], l.color_intensity[2]});
        return l.color_intensity[3] * peak * l.position_range[3] / (d + l.position_range[3]);
    };
    unsigned placed = 0;
    for (unsigned c = 0; c < n && placed < own_max; ++c) {
        unsigned slot = p.light_count;
        if (slot >= limit) {
            // replace the weakest existing light only when this one is stronger
            float worst = 1e30f; unsigned wi = limit;
            for (unsigned i = 0; i < p.light_count && i < limit; ++i) {
                const float s = score_of(i);
                if (s < worst) { worst = s; wi = i; }
            }
            if (wi == limit || worst >= cand[c].score) break;
            slot = wi;
        } else {
            ++p.light_count;
        }
        auto& l = p.lights[slot];
        std::copy_n(cand[c].pos, 3, l.position_range);
        std::copy_n(cand[c].rgb, 3, l.color_intensity);
        l.position_range[3] = cand[c].range;
        l.color_intensity[3] = cand[c].energy;
        ++placed;
    }
    return placed;
}

} // namespace gdl::scene_render
