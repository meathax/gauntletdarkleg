#pragma once
// Online stick vector (smooth analog), shared by main.cpp and tests/network_analog_tests.cpp.
#include "analog_movement.h"
#include "input_state.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gdl::net {

// value / 2^fraction_bits as the float that round-to-nearest-even gives, with integer rounding only: the same
// bits under every FPU rounding mode. The simulation thread runs in the guest's mode (often toward zero), the
// UI thread rounds to nearest; a plain float conversion followed whichever thread asked. |value| < 2^62.
inline float exact_fixed_to_float(std::int64_t value,int fraction_bits) {
    if(!value)return 0.0f;
    std::uint64_t magnitude=value<0?std::uint64_t(0)-std::uint64_t(value):std::uint64_t(value);
    int shift=0;
    while((magnitude>>shift)>=(std::uint64_t(1)<<24))++shift;
    if(shift) {
        const std::uint64_t rest=magnitude&((std::uint64_t(1)<<shift)-1),half=std::uint64_t(1)<<(shift-1);
        magnitude>>=shift;
        if(rest>half||(rest==half&&(magnitude&1)))++magnitude;
        if(magnitude==(std::uint64_t(1)<<24)){magnitude>>=1;++shift;}
    }
    // Both steps are exact (a 24-bit integer, then a power of two well inside the normal range).
    const float result=std::ldexp(float(std::uint32_t(magnitude)),shift-fraction_bits);
    return value<0?-result:result;
}

// gdl::analog_movement's std::hypot / std::atan2 are not required to round alike in every C library and on every
// CPU, and the result is written into guest memory (apply_analog_movement): two peers could feed the game floats
// one bit apart and drift out of lockstep. This one is integers only (a CORDIC), then exact conversions, so every
// peer gets the same bits. Same meaning as analog_movement with dead zone 0: angle atan2(-x,y), strength
// min(radius,1).
inline AnalogMovement network_analog(const PadState &pad) {
    if(!(pad.flags&kPadSmoothAnalog)||!pad.connected||(pad.digital_buttons&(Up|Down|Left|Right)))return {};
    AnalogMovement result;result.active=true;
    const auto unit=[](std::int64_t v){return v*(std::int64_t(1)<<30)/(v<0?32768:32767);};   // Q30, -1..1
    const std::int64_t ux=unit(pad.x),uy=unit(pad.y);
    if(!ux&&!uy)return result;
    const std::uint64_t square=std::uint64_t(ux*ux)+std::uint64_t(uy*uy);   // <= 2^61
    std::uint64_t root=0;
    for(std::uint64_t bit=std::uint64_t(1)<<31;bit;bit>>=1){const std::uint64_t t=root|bit;if(t*t<=square)root=t;}
    result.strength=exact_fixed_to_float(std::int64_t(std::min<std::uint64_t>(root,std::uint64_t(1)<<30)),30);
    static constexpr std::int64_t kAtan[36]={   // atan(2^-i) * 2^40
        863554413089ll,509785937287ll,269356888665ll,136729762476ll,68630207382ll,34348560106ll,17178471287ll,8589759836ll,
        4294945451ll,2147480917ll,1073741483ll,536870869ll,268435451ll,134217727ll,67108864ll,33554432ll,16777216ll,8388608ll,
        4194304ll,2097152ll,1048576ll,524288ll,262144ll,131072ll,65536ll,32768ll,16384ll,8192ll,4096ll,2048ll,1024ll,512ll,256ll,128ll,64ll,32ll};
    constexpr std::int64_t kPi=3454217652358ll;    // pi * 2^40
    std::int64_t cx=uy*16384,cy=-ux*16384,angle=0;  // atan2(cy,cx)
    if(cx<0){angle=cy<0?-kPi:kPi;cx=-cx;cy=-cy;}
    for(int i=0;i<36&&cy;++i) {
        // Signed shifts are arithmetic (C++20): the same on every peer.
        const std::int64_t sx=cx>>i,sy=cy>>i;
        if(cy>0){cx+=sy;cy-=sx;angle+=kAtan[i];}
        else{cx-=sy;cy+=sx;angle-=kAtan[i];}
    }
    result.angle=exact_fixed_to_float(angle,40);
    return result;
}

} // namespace gdl::net
