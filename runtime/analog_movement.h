#pragma once
#include "input_state.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace gdl {
struct AnalogMovement {
    bool active=false;
    float angle=0, strength=0;
};
AnalogMovement analog_movement(const PadState &pad, bool enabled, int deadzone);
// Simulation-thread state, published with the same snapshot as arcade inputs.
void set_analog_movement(const std::array<AnalogMovement,4>& inputs);
void apply_analog_movement(uint8_t *ram, size_t size);
// Locomotion animation playback factor for a smooth-analog stick strength:
// full deflection keeps the original rate, light pushes slow the cycle.
float analog_locomotion_anim_factor(float strength);
// Run at the entry of PlayerActionAnimate (0x8006F820, a0 = player record):
// delays the walk/run animation clock in proportion to stick deflection.
void apply_analog_locomotion_anim(uint8_t *ram, size_t size, uint32_t player);
}
