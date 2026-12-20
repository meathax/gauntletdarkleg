// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "input_state.h"
#include <array>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace gdl::fp {
// The UI owns selection. Only a displayed, controllable view can steer the
// guest. Online, this selection only feeds the local controller packet.
// Masks use guest player numbers, independent of controller or pane order.
inline std::atomic<unsigned> requested{0}, active{0}, available{0};
struct View {
    std::atomic<float> yaw{0}, pitch{0}, cx{.5f}, cy{.5f}, height{1};
};
inline View views[4];
inline std::atomic<float> sensitivity{1}, deadzone{.12f}, fov{105};
inline std::atomic<bool> paused{false}, split_required{false};

inline unsigned eligible(unsigned humans,unsigned joined,bool split,unsigned local_mask=15u) {
    const unsigned seats=humans|joined;
    if (!split && (seats & (seats-1))) return 0;
    return humans & local_mask & 15u;
}
// One absolute heading per tick. Replaying a late pad holds aim without
// integrating another turn. Pitch, camera bob and FOV are display-only.
inline uint16_t encode_heading(float yaw) {
    if(!std::isfinite(yaw))return 0;
    return uint16_t(32768+std::lround(std::clamp(yaw,-3.14159265f,3.14159265f)*(32767.f/3.14159265f)));
}
struct PartyAim {
    unsigned mask=0;
    float yaw[4]={};
    void apply(const std::array<PadState,4>& pads,unsigned seated) {
        mask=0;
        for(unsigned k=0;k<4;++k){
            const auto code=pads[k].eye_heading;
            if(code && (seated&(1u<<k))){
                mask|=1u<<k;
                yaw[k]=(int(code)-32768)*(3.14159265f/32767.f);
            }
        }
    }
};
// Owned exclusively by the guest thread, like the applied analog inputs.
inline PartyAim party_aim;

inline int steering_player(uint32_t record, unsigned mask) {
    const uint32_t offset=record-0x8021E3F0u;
    if(offset>=4*0x964u || offset%0x964u) return -1;
    const int k=offset/0x964u;
    return (mask & (1u<<k)) ? k : -1;
}
struct Look {
    float heading=0, pitch=.09f, vx=0, vy=0;
    void update(float x,float y,float zone,float gain,float dt) {
        // Circular response. Low travel is for lining up throws, the outer
        // ring reaches a full turn without depending on a perfect 1.0 stick.
        const float length=std::hypot(x,y);
        const float t=std::clamp((length-zone)/(.96f-zone),0.f,1.f);
        const float rate=gain*t*(.24f+.50f*t+.26f*t*t)/std::max(.0001f,length);
        // Integrate the exponential response analytically. Release brakes
        // faster than acceleration to avoid overshooting small corrections.
        auto turn=[dt](float& v,float target) {
            const float tau=(target*v<0 || std::fabs(target)<std::fabs(v))?.010f:.033f;
            const float change=(target-v)*-std::expm1(-dt/tau);
            v+=change;
            return target*dt-tau*change;
        };
        heading=std::remainder(heading+turn(vx,x*rate*3.65f),6.2831853f);
        pitch=std::clamp(pitch+turn(vy,y*rate*2.42f),-1.31f,1.36f);
    }
};

// PlayerActionUpdate has just separated the direction of motion ($f20)
// from facing ($f23). Keep the stick relative to the eye, including strafing
// and backing up. Leave attack selection, aim assist and hit tests to the game.
inline void steer(float camera_yaw,float eye_yaw,float& movement,float& facing,bool moving=true) {
    facing=std::remainder(eye_yaw+3.14159265f,6.2831853f);
    movement=moving?std::remainder(movement+eye_yaw-camera_yaw,6.2831853f):facing;
}
} // namespace gdl::fp
