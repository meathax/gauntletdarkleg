#pragma once
#include <algorithm>
#include <cmath>

namespace gdl::scene_render {
// Space steps by distance, independent of display rate. Never draw a trail
// between a departure and arrival, or emit wakes on repeated frames.
struct FootTrail {
    float x=0, z=0, distance=0, side=.23f;
    bool valid=false;
    template<class Stamp>
    void advance(float px,float pz,bool reset,Stamp stamp){
        if(!std::isfinite(px)||!std::isfinite(pz))return;
        const float dx=px-x,dz=pz-z;
        const float length=std::sqrt(dx*dx+dz*dz);
        if(reset || !valid || length>3.f){
            x=px;z=pz;distance=0;side=.23f;valid=true;
            stamp(x,z,.64f,0.f,.55f,0.f);
            return;
        }
        if(length<.001f)return;
        constexpr float stride=.92f;
        for(float along=stride-distance;along<=length;along+=stride){
            stamp(x+(along*dx-side*dz)/length,z+(along*dz+side*dx)/length,
                  .62f,.78f,.95f,.68f);
            side=-side;
        }
        distance=std::fmod(distance+length,stride);
        x=px;z=pz;
    }
};
// The wave step of the surface simulation (scene_ripples.h) is tuned for 60 steps per second: its wave speed and
// the force of a footstep follow the step length, so stepping once per displayed frame left a footstep a fifth of
// its height at 240 Hz and doubled the speed of every ripple. Steps are counted out of game time instead.
struct RippleSteps {
    static constexpr float kStep=1.f/60.f;
    static constexpr unsigned kMax=3;     // the longest frame the renderer reports is 0.05 s
    float owed=0;
    unsigned advance(float dt,bool reset){
        if(reset){owed=0;return 1;}
        if(!(dt>0))return 0;
        owed=std::min(owed+dt,kMax*kStep);
        const unsigned n=std::min(kMax,static_cast<unsigned>(owed/kStep+1e-3f));
        owed=std::max(0.f,owed-n*kStep);
        return n;
    }
};
}
