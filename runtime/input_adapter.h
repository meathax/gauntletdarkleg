#pragma once
#include "input_state.h"
#include "ioasic.h"
#include <array>
namespace gdl {
// SDL stick calibration to the reference's final 0..0x6f analog port value.
// Y reversal happens in centered signed space, never by subtracting from 0x6f.
uint8_t calibrate_axis49(int16_t raw,bool reverse);
GauntdlInputs map_pad_inputs(const std::array<PadState,4>& pads,bool use_49way);
}
