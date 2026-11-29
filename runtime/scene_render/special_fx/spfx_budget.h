#pragma once
// Budget scaler of special_fx (docs/EFFECTS_OVERHAUL_PLAN.md §3): when a global cap is exceeded every effect scales down
// in proportion, the lower weights first; W4 keeps at least 60 %. Pure functions, no renderer dependency.

#include "spfx_api.h"

#include <algorithm>
#include <cmath>

namespace gdl::spfx {

// Demand of one resource per weight class -> scale per weight class so that sum(demand[w] * scale[w]) <= cap.
// Lower weights are reduced first (W0 to 0 before W1 is touched, ...), W4 never below kW4Floor. When even that does not
// fit (W4 alone above the cap at its floor) the W4 scale stays at the floor: finishers never vanish.
inline void scale_to_cap(const float demand[kWeightCount], float cap, float scale[kWeightCount]) {
    float total = 0.0f;
    for (int w = 0; w < kWeightCount; ++w) total += demand[w] * scale[w];
    if (!(total > cap)) return;
    float excess = total - cap;
    for (int w = 0; w < kWeightCount && excess > 0.0f; ++w) {
        const float floor = w == kW4 ? kW4Floor : 0.0f;
        const float have = demand[w] * scale[w];
        const float room = demand[w] * std::max(scale[w] - floor, 0.0f);
        if (room <= 0.0f || have <= 0.0f) continue;
        const float take = std::min(room, excess);
        scale[w] -= take / demand[w];
        excess -= take;
    }
}

// Repeating streams (rapid fire, breath, 3/5-way): per-instance particles x 1/sqrt(rate), rate = instances alive at once.
inline float rate_scale(uint32_t concurrent) { return concurrent > 1 ? 1.0f / std::sqrt(static_cast<float>(concurrent)) : 1.0f; }

// Light peak of an emitter of weight w at intensity 0..1 (W0 interpolates its range).
inline float light_peak(uint8_t w, float intensity) {
    const WeightBudget& b = kBudget[std::min<uint8_t>(w, kW4)];
    return b.light_peak_min + (b.light_peak - b.light_peak_min) * std::clamp(intensity, 0.0f, 1.0f);
}
inline float particle_demand(uint8_t w, uint8_t quality) {
    const WeightBudget& b = kBudget[std::min<uint8_t>(w, kW4)];
    return quality ? b.particles_high : b.particles_std;
}
// Coverage demand of a weight's particles: high = the standard set plus finer extras that cover only kHighExtraCover of a
// standard particle each (L3 draws them at 0.6x size, 0.6x opacity, 0.65x life: spfx_particles_kinds.h kHighDetail), so high
// never scales below standard. kHighExtraCover and kHighDetail must change together.
inline constexpr float kHighExtraCover = 0.6f * 0.6f * 0.6f * 0.65f;
inline float cover_demand(uint8_t w, uint8_t quality) {
    const WeightBudget& b = kBudget[std::min<uint8_t>(w, kW4)];
    return quality ? b.particles_std + (b.particles_high - b.particles_std) * kHighExtraCover : b.particles_std;
}

// Smooth approach of a scale (no pops): about 90 % of the way in `tau` seconds; dt = 0 keeps the value.
inline float smooth_scale(float current, float target, float dt, float tau = 0.12f) {
    if (!(dt > 0.0f)) return current;
    const float k = 1.0f - std::exp(-dt * 2.3f / tau);
    return current + (target - current) * k;
}

} // namespace gdl::spfx
