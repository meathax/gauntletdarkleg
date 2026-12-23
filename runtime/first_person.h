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
    std::atomic<float> yaw{0}, pitch{0}, cx{.5f}, cy{.5f}, height{1}, width{1};
};
inline View views[4];
inline std::atomic<float> sensitivity{1}, vertical_sensitivity{1}, deadzone{.12f}, fov{105};
inline std::atomic<bool> paused{false}, split_required{false};

inline unsigned reticle_mask(unsigned selected,unsigned displayed,unsigned available_seats,bool gameplay) {
    return gameplay ? selected & displayed & available_seats & 15u : 0u;
}

// Where a view's centre lands in a window. Views are fractions of the picture,
// and a window narrower than the picture has bars above and below it.
struct Spot { float x, y, width, height; };
inline Spot spot(const View& v,float window_w,float window_h,float picture_aspect) {
    if(!(picture_aspect>.5f))picture_aspect=window_w/std::max(window_h,1.f);
    const float w=std::min(window_w,window_h*picture_aspect),h=std::min(window_h,window_w/picture_aspect);
    return {(window_w-w)*.5f+w*v.cx.load(),(window_h-h)*.5f+h*v.cy.load(),w*v.width.load(),h*v.height.load()};
}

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
    void update(float x,float y,float zone,float gain,float dt,float vertical_gain=1.f) {
        // Circular response. Low travel is for lining up throws, the outer
        // ring reaches a full turn without depending on a perfect 1.0 stick.
        const float length=std::hypot(x,y);
        const float t=std::clamp((length-zone)/(.96f-zone),0.f,1.f);
        const float rate=t*(.24f+.50f*t+.26f*t*t)/std::max(.0001f,length);
        // Integrate the exponential response analytically. Release brakes
        // faster than acceleration to avoid overshooting small corrections.
        auto turn=[dt](float& v,float target) {
            const float tau=(target*v<0 || std::fabs(target)<std::fabs(v))?.010f:.033f;
            const float change=(target-v)*-std::expm1(-dt/tau);
            v+=change;
            return target*dt-tau*change;
        };
        heading=std::remainder(heading+turn(vx,x*rate*gain*3.65f),6.2831853f);
        pitch=std::clamp(pitch+turn(vy,y*rate*vertical_gain*2.42f),-1.31f,1.36f);
    }
};

// Turbo compares motion to facing before steer runs. In eye space these
// are stick + yaw and pi + yaw, so even a fast turn cancels out.
inline float turbo_angle(float stick) {
    return std::remainder(stick-3.14159265f,6.2831853f);
}

// Player animation flags (+0x8FE) that keep the arcade's own steering: held by
// or attached to a partner. Turbo's guard, strafe and charge (0x700) steer by
// the eye like a walk. The arcade would move them by the overhead camera.
constexpr uint16_t held_flags=0x30;

// Sine and cosine of a heading in -pi..pi from plain arithmetic. Party peers
// need the same bits, and a C library may pick another routine per CPU.
struct HeadingVector { float s,c; };
inline HeadingVector heading_vector(float yaw) {
    const double x=yaw*.5,q=x*x;
    const double s=x*(1+q*(-1./6+q*(1./120+q*(-1./5040+q*(1./362880-q/39916800)))));
    const double c=1+q*(-1./2+q*(1./24+q*(-1./720+q*(1./40320+q*(-1./3628800+q/479001600)))));
    return {float(2*s*c),float(c*c-s*s)};
}

// AudioPan's value (0 left, 255 right) for a sound at dx, dz from the hero.
// Sounds on the hero stay centred, and one straight behind has no side.
inline int pan(float dx,float dz,float yaw) {
    const auto [s,c]=heading_vector(yaw);
    const float side=(dz*s-dx*c)/std::max(std::sqrt(dx*dx+dz*dz),3.f);
    return std::isfinite(side)?std::clamp(int(127.5f*(1.f+side)+.5f),0,255):127;
}

// PlayerActionUpdate has just separated the direction of motion ($f20)
// from facing ($f23). Keep the stick relative to the eye, including strafing
// and backing up. Leave attack selection, aim assist and hit tests to the game.
inline void steer(float camera_yaw,float eye_yaw,float& movement,float& facing,bool moving=true) {
    facing=std::remainder(eye_yaw+3.14159265f,6.2831853f);
    movement=moving?std::remainder(movement+eye_yaw-camera_yaw,6.2831853f):facing;
}
} // namespace gdl::fp
