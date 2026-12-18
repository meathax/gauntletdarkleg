#pragma once

#include "input_state.h"
#include <array>
#include <cmath>
#include <cstdint>

namespace gdl {
// A tap captures the direction at the time of the press. Offline play only.
struct CompanionOrders {
    std::array<std::uint8_t,4> by_seat{};
    struct Aim {
        float x=0,y=0,z=0,ux=0,uz=0;
        std::uint32_t level=0;
        bool captured=false;
    };
    static constexpr std::uint8_t regroup=1,facing=2,aim=3,sectors=64;
    static constexpr float step=6.28318530718f/sectors;

    static std::uint8_t sample(const PadState& pad,int deadzone=8000) {
        if(pad.call_companions)return regroup;
        if(!pad.direct_companions)return 0;
        const auto directions=pad.digital_buttons&15u;
        int x=pad.x,y=pad.y;
        if(directions) {
            x=int(bool(directions&Right))-int(bool(directions&Left));
            y=int(bool(directions&Down))-int(bool(directions&Up));
            if(!x&&!y)return facing;
        } else if(std::int64_t(x)*x+std::int64_t(y)*y<=std::int64_t(deadzone)*deadzone)return facing;
        const int sector=int(std::lround(std::atan2(float(-x),float(y))/step));
        return std::uint8_t(aim+((sector+sectors)%sectors));
    }
};
}
