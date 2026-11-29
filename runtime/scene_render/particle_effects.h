#pragma once
// Deterministic visual classification for renderer-owned particle embellishments.
// The guest particle ring, timing and identities remain untouched.

#include "scene_capture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gdl::scene_render {

enum class ParticleElement : uint8_t {
    kSmoke = 0,
    kFire,
    kSpark,
    kMagic,
    kPoison,
    kWater,
    kBlood,
    kHoly,
    kDust,
    kFrost,
};

struct ParticleProfile {
    ParticleElement element = ParticleElement::kDust;
    float energy = 0.5f;
    float seed = 0.0f;
    float motion = 0.0f;
};

inline ParticleProfile particle_profile(const gdl::scene::ParticleSystem& system,
                                        const gdl::scene::Particle* particles,
                                        uint32_t count, uint8_t blend_src,
                                        uint8_t blend_dst) {
    double red = 0.0, green = 0.0, blue = 0.0, alpha = 0.0, weight = 0.0, speed = 0.0;
    for (uint32_t i = 0; i < count; ++i) {
        const gdl::scene::Particle& p = particles[i];
        const double a = p.bgra[3] / 255.0;
        const double w = std::max(0.04, a) * std::max(0.5, static_cast<double>(p.size));
        red += (p.bgra[2] / 255.0) * w;
        green += (p.bgra[1] / 255.0) * w;
        blue += (p.bgra[0] / 255.0) * w;
        alpha += a * w;
        weight += w;
        speed += std::sqrt(double(p.vel[0]) * p.vel[0] + double(p.vel[1]) * p.vel[1] + double(p.vel[2]) * p.vel[2]) * w;
    }
    if (weight <= 0.0) return {};
    red /= weight; green /= weight; blue /= weight; alpha /= weight; speed /= weight;

    const double high = std::max({red, green, blue});
    const double low = std::min({red, green, blue});
    const double saturation = high - low;
    const double luma = 0.2126 * red + 0.7152 * green + 0.0722 * blue;
    const bool additive = blend_src == 4 && blend_dst == 1;
    ParticleElement element = ParticleElement::kDust;

    if (blend_src == 2 && blend_dst == 0) element = ParticleElement::kSmoke;
    else if (red > green * 1.18 && red > blue * 1.28) {
        if (green > blue * 1.2 && (additive || red > 0.78 || luma > 0.38))
            element = ParticleElement::kFire;
        else
            element = ParticleElement::kBlood;
    } else if (green > red * 1.12 && green > blue * 1.08) {
        element = ParticleElement::kPoison;
    } else if (blue > red * 1.12 && blue > green * 1.04) {
        element = (green > red * 1.3 && luma > 0.5) ? ParticleElement::kFrost : ParticleElement::kWater;
        if (additive && (saturation > 0.32 || blue > green * 1.35))
            element = ParticleElement::kMagic;
    } else if (red > green * 1.12 && blue > green * 1.12) {
        element = ParticleElement::kMagic;
    } else if (saturation < 0.34 && luma > 0.74) {
        element = (additive && (speed > 18.0 || alpha < 0.38)) ? ParticleElement::kSpark : ParticleElement::kHoly;
    } else if (additive && luma > 0.46) {
        element = ParticleElement::kSpark;
    } else if (luma < 0.20 && alpha > 0.45) {
        element = ParticleElement::kSmoke;
    }

    ParticleProfile profile;
    profile.element = element;
    profile.energy = static_cast<float>(std::clamp(0.35 + alpha * 0.32 + saturation * 0.22 + luma * 0.11, 0.0, 1.0));
    uint32_t seed = 2166136261u;
    seed ^= system.psys; seed *= 16777619u;
    seed ^= system.node; seed *= 16777619u;
    seed ^= system.texture_record; seed *= 16777619u;
    profile.seed = static_cast<float>(seed >> 8) / 16777215.0f;
    profile.motion = static_cast<float>(std::clamp(speed / 64.0, 0.0, 1.0));
    return profile;
}

} // namespace gdl::scene_render
