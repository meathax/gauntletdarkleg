#pragma once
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
}
