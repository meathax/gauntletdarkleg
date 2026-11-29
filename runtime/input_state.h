#pragma once

#include <cstdint>

namespace gdl {

enum PadButton:uint32_t { Up=1,Down=2,Left=4,Right=8,Attack=16,Magic=32,Turbo=64,Start=128,Coin=256 };

struct PadState {
    std::uint32_t buttons=0;
    std::int16_t x=0,y=0;
    bool connected=false;
    std::uint32_t digital_buttons=0;
};

} // namespace gdl
