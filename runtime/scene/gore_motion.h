#pragma once
// Closed-form motion of Blood & Guts particles. The tracker spawns them once and the renderer
// evaluates position/orientation at any (interpolated) time, so remains never depend on frame
// rate, capture cadence or interpolation phase.

#include "scene_gore.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace gdl::scene {

inline constexpr float kGorePi = 3.14159265358979323846f;

// Extents of the six-point shard per debris silhouette (width, height, length).
struct GoreShapeDims { float width, height, length; };
inline GoreShapeDims gore_shape_dims(uint8_t shape) {
    switch (shape) {
        case 1: return {0.38f, 0.28f, 2.35f}; // slender bone shaft / rib
        case 2: return {0.36f, 0.34f, 2.15f}; // jagged wood splinter
        case 3: return {0.92f, 0.72f, 1.12f}; // rock / ice shard
        case 4: return {0.96f, 0.88f, 1.00f}; // organic slime blob
        case 5: return {1.12f, 0.36f, 1.05f}; // armour plate
        case 6: return {1.10f, 0.88f, 1.08f}; // heavy meat / viscera hunk
        case 7: return {0.42f, 0.36f, 1.75f}; // sinew / reptile strip
        default: return {0.95f, 0.72f, 1.05f};
    }
}

// Height of a resting shard's centre above the floor: the shard's half-height, sunk slightly so
// it reads as lying in the pool instead of hovering.
inline float gore_rest_lift(const GoreFragment& f) {
    return f.radius * gore_shape_dims(f.shape).height * 0.82f;
}

inline float gore_contact_time(float y0, float vy, float g, float floor) {
    const float disc = vy * vy + 2.0f * g * (y0 - floor);
    if (!(disc > 0.0f) || !(g > 0.0f)) return 0.0f;
    return std::max(0.0f, (vy + std::sqrt(disc)) / g);
}

// How each material meets the floor (restitution itself is GoreFragment::bounce):
//  bone clatters through several shrinking hops, wood knocks a few times, stone thuds and stops short, ice skates,
//  meat thuds once and slides wet (smearing), slime and ichor splat and stick, ectoplasm barely touches.
struct GoreLanding {
    unsigned bounces;      // most hops after the first contact
    float min_hop;         // vertical speed below which it stops hopping
    float keep, decay;     // horizontal speed kept on the first contact, then per further hop
    float slide;           // slide length multiplier
    float spin_keep;       // spin kept through each hop (bone and wood keep tumbling)
};
inline GoreLanding gore_landing(GoreMaterial m) {
    switch (m) {
        case GoreMaterial::kBone:      return {4, 0.35f, 0.70f, 0.72f, 0.60f, 0.80f};
        case GoreMaterial::kWood:      return {3, 0.45f, 0.65f, 0.65f, 0.80f, 0.70f};
        case GoreMaterial::kStone:     return {2, 0.60f, 0.45f, 0.50f, 0.50f, 0.40f};
        case GoreMaterial::kCharred:   return {2, 0.60f, 0.50f, 0.55f, 0.60f, 0.45f};
        case GoreMaterial::kIce:       return {2, 0.55f, 0.80f, 0.80f, 3.00f, 0.50f};
        case GoreMaterial::kFlesh:     return {1, 0.55f, 0.62f, 0.60f, 1.80f, 0.35f};
        case GoreMaterial::kIchor:
        case GoreMaterial::kAcid:      return {0, 9.0f, 0.30f, 0.50f, 0.60f, 0.20f};
        case GoreMaterial::kEctoplasm: return {0, 9.0f, 0.40f, 0.50f, 0.40f, 0.50f};
        default:                       return {2, 0.55f, 0.55f, 0.60f, 1.00f, 0.55f};
    }
}

// Ballistic flight, then the material's hops and a slide.
inline constexpr unsigned kGoreMaxHops = 4;
struct GoreFragmentPath {
    float contact = 0, bounce[kGoreMaxHops] = {}, slide = 0, total = 0;
    float vy_bounce[kGoreMaxHops] = {};
    float speed_scale[kGoreMaxHops + 1] = {1, 1, 1, 1, 1}; // horizontal speed during each hop, then the slide
    float spin_scale[kGoreMaxHops] = {};                    // spin rate during each hop
};

inline GoreFragmentPath gore_fragment_path(const GoreFragment& f) {
    GoreFragmentPath p;
    const GoreLanding land = gore_landing(f.material);
    const float g = f.gravity > 0.0f ? f.gravity : 24.0f;
    const float floor = f.floor_y + gore_rest_lift(f);
    p.contact = gore_contact_time(f.origin[1], f.velocity[1], g, floor);
    float vy = std::abs(f.velocity[1] - g * p.contact) * f.bounce;
    float horizontal = land.keep, spin = land.spin_keep;
    unsigned hops = 0;
    for (unsigned i = 0; i < land.bounces && i < kGoreMaxHops; ++i) {
        if (vy < land.min_hop) break;
        p.vy_bounce[i] = vy;
        p.bounce[i] = 2.0f * vy / g;
        p.speed_scale[i] = horizontal;
        p.spin_scale[i] = spin;
        horizontal *= land.decay;
        spin *= land.spin_keep;
        vy *= f.bounce;
        ++hops;
    }
    p.speed_scale[kGoreMaxHops] = horizontal;
    const float speed = std::hypot(f.velocity[0], f.velocity[2]);
    p.slide = f.bounce > 0.0f ? std::clamp(speed * 0.045f * land.slide, 0.05f, 0.24f * land.slide) : 0.0f;
    p.total = p.contact + p.slide;
    for (unsigned i = 0; i < hops; ++i) p.total += p.bounce[i];
    return p;
}

// Spin time accumulated by the end of the hops and slide (the orientation the chunk settles from).
inline float gore_settled_spin_time(const GoreFragmentPath& path) {
    float t = path.contact + path.slide * 0.5f * 0.15f;
    for (unsigned i = 0; i < kGoreMaxHops; ++i) t += path.bounce[i] * path.spin_scale[i];
    return t;
}

struct GoreFragmentPose {
    std::array<float, 3> position{};
    std::array<float, 3> rotation{};
    bool resting = false;
    float flatten = 0.0f;  // 0..1 vertical squash of the drawn chunk (wet splat on landing)
    float shrink = 0.0f;   // 0..1: ectoplasm dissolves once down (1 = gone)
    float rise = 0.0f;     // world units the dissolving chunk drifts up
    // For modelled parts (scene_render/gore_gpu.inl), which roll onto one of their own faces instead of the pose above:
    std::array<float, 3> tumble{};    // orientation from the spin alone
    std::array<float, 3> settled{};   // ... at the end of all motion
    float settle = 0.0f;              // 0 in flight .. 1 lying still
};

// Wet chunks flatten as they land (slime most, with a small wobble); ectoplasm dissolves upwards.
inline void gore_fragment_landing_shape(const GoreFragment& f, const GoreFragmentPath& path, float t, GoreFragmentPose& out) {
    const float since = t - path.contact;
    if (since <= 0.0f) return;
    float amount = 0.0f;
    switch (f.material) {
        case GoreMaterial::kIchor: case GoreMaterial::kAcid: amount = 0.42f; break;
        case GoreMaterial::kFlesh: amount = 0.16f; break;
        case GoreMaterial::kEctoplasm: amount = 0.25f; break;
        default: break;
    }
    if (amount > 0.0f) {
        const float in = std::min(1.0f, since / 0.06f);
        const float wobble = since < 0.35f ? 0.25f * std::sin(since * 38.0f) * (1.0f - since / 0.35f) : 0.0f;
        out.flatten = std::clamp(amount * (in + wobble), 0.0f, 0.6f);
    }
    if (f.material == GoreMaterial::kEctoplasm) {
        const float u = std::clamp((since - 0.15f) / 1.2f, 0.0f, 1.0f);
        out.shrink = u * u * (3.0f - 2.0f * u);
        out.rise = 0.6f * u * u;
    } else if (f.element == 4) {
        // killed by acid: the chunk sags into its puddle and is eaten away over a few seconds
        const float u = std::clamp((since - 0.3f) / 2.6f, 0.0f, 1.0f);
        out.flatten = std::max(out.flatten, 0.45f * std::min(1.0f, since / 0.8f));
        out.shrink = u * u * (3.0f - 2.0f * u);
    }
}

inline GoreFragmentPose gore_fragment_pose(const GoreFragment& f, const GoreFragmentPath& path, float t) {
    GoreFragmentPose out;
    const float g = f.gravity > 0.0f ? f.gravity : 24.0f;
    const float floor = f.floor_y + gore_rest_lift(f);
    t = std::max(0.0f, t);
    float x = f.origin[0], z = f.origin[2], y;
    float spin_time;
    if (t < path.contact) {
        x += f.velocity[0] * t;
        z += f.velocity[2] * t;
        y = f.origin[1] + f.velocity[1] * t - 0.5f * g * t * t;
        spin_time = t;
    } else {
        x += f.velocity[0] * path.contact;
        z += f.velocity[2] * path.contact;
        y = floor;
        spin_time = path.contact;
        float rest = t - path.contact;
        for (unsigned i = 0; i < kGoreMaxHops && path.bounce[i] > 0.0f; ++i) {
            const float d = std::min(rest, path.bounce[i]);
            x += f.velocity[0] * path.speed_scale[i] * d;
            z += f.velocity[2] * path.speed_scale[i] * d;
            spin_time += d * path.spin_scale[i];
            if (rest < path.bounce[i]) {
                y = floor + path.vy_bounce[i] * d - 0.5f * g * d * d;
                rest = -1.0f;
                break;
            }
            rest -= path.bounce[i];
        }
        if (rest >= 0.0f && path.slide > 0.0f) {
            // Uniform deceleration to zero over the slide.
            const float d = std::min(rest, path.slide);
            const float k = d - 0.5f * d * d / path.slide;
            x += f.velocity[0] * path.speed_scale[kGoreMaxHops] * k;
            z += f.velocity[2] * path.speed_scale[kGoreMaxHops] * k;
            spin_time += k * 0.15f;
        }
        out.resting = t >= path.total;
        gore_fragment_landing_shape(f, path, t, out);
    }
    out.position = {x, std::max(y, floor), z};
    // Spin slows on each contact, then the shard rolls onto its flattest face.
    float free[3];
    for (unsigned a = 0; a < 3; ++a) free[a] = f.rotation[a] + f.spin[a] * spin_time;
    out.tumble = {free[0], free[1], free[2]};
    if (t <= path.contact) {
        out.rotation = {free[0], free[1], free[2]};
        return out;
    }
    const float span = std::max(0.001f, path.total - path.contact);
    float s = std::clamp((t - path.contact) / span, 0.0f, 1.0f);
    s = s * s * (3.0f - 2.0f * s);
    // Final orientation is fixed by the spin at rest, not the current sample, so it never pops.
    float settled[3];
    const float final_spin_time = gore_settled_spin_time(path);
    for (unsigned a = 0; a < 3; ++a) settled[a] = f.rotation[a] + f.spin[a] * final_spin_time;
    out.settled = {settled[0], settled[1], settled[2]};
    out.settle = s;
    const float tilt_x = (static_cast<float>(f.seed & 63u) / 63.0f - 0.5f) * 0.30f;
    const float tilt_z = (static_cast<float>((f.seed >> 6) & 63u) / 63.0f - 0.5f) * 0.30f;
    // Blender anatomy is authored upright. Roll the long axis onto the floor
    // along the shortest arc, especially for the spinal column and broken femurs.
    const bool sideways = f.organ != Organ::None && f.organ != Organ::Bowel && f.organ != Organ::Liver;
    const float bias = sideways ? .5f * kGorePi : 0.f;
    const float rest_x = std::round((settled[0] - bias) / kGorePi) * kGorePi + bias + tilt_x;
    const float rest_z = std::round(settled[2] / kGorePi) * kGorePi + tilt_z;
    out.rotation = {free[0] + (rest_x - free[0]) * s, free[1], free[2] + (rest_z - free[2]) * s};
    return out;
}

// Liquid drops fly ballistically and splat on first contact.
inline float gore_drop_flight(const GoreDrop& d) {
    const float g = d.gravity > 0.0f ? d.gravity : 20.0f;
    return gore_contact_time(d.origin[1], d.velocity[1], g, d.floor_y);
}

inline std::array<float, 3> gore_drop_at(const GoreDrop& d, float t) {
    const float g = d.gravity > 0.0f ? d.gravity : 20.0f;
    t = std::clamp(t, 0.0f, d.flight);
    return {d.origin[0] + d.velocity[0] * t,
            std::max(d.floor_y, d.origin[1] + d.velocity[1] * t - 0.5f * g * t * t),
            d.origin[2] + d.velocity[2] * t};
}

inline std::array<float, 3> gore_drop_velocity(const GoreDrop& d, float t) {
    const float g = d.gravity > 0.0f ? d.gravity : 20.0f;
    t = std::clamp(t, 0.0f, d.flight);
    return {d.velocity[0], d.velocity[1] - g * t, d.velocity[2]};
}

// Wet remains dry: 0 for the first 2 s, 1 after about 15 s (eased).
inline float gore_dryness(float age) {
    const float u = std::clamp((age - 2.0f) / 13.0f, 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

// Retained remains are timed: chunks go after about 30 s, blood on the floor after a minute. Each fades out over
// the end of its life (chunks quickly, blood slowly) and is dropped once fully gone.
inline constexpr float kGoreChunkLife = 30.0f, kGoreChunkFade = 4.0f;
inline constexpr float kGoreBloodLife = 60.0f, kGoreBloodFade = 20.0f;

// 1 while fresh, easing to 0 over the last `fade` seconds of `life`.
inline float gore_life_fade(float age, float life, float fade) {
    const float u = std::clamp((life - age) / std::max(0.001f, fade), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

// Pools and splats spread out after they land instead of appearing at full size.
inline float gore_spread(float age, float duration) {
    if (age <= 0.0f) return 0.0f;
    const float u = std::min(1.0f, age / std::max(0.001f, duration));
    return 0.28f + 0.72f * (1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u));
}

} // namespace gdl::scene
