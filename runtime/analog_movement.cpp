#include "analog_movement.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace gdl {
namespace { thread_local std::array<AnalogMovement,4> current{}; }
AnalogMovement analog_movement(const PadState &pad,bool enabled,int deadzone) {
    if(!enabled || !pad.connected || (pad.digital_buttons & (Up|Down|Left|Right)))return {};
    const float x=pad.x/(pad.x<0?32768.f:32767.f);
    const float y=pad.y/(pad.y<0?32768.f:32767.f);
    const float radius=std::hypot(x,y);
    const float zone=std::clamp(deadzone,0,30000)/32767.f;
    AnalogMovement result;result.active=true;
    if(radius<=zone)return result;
    result.strength=(std::min(radius,1.f)-zone)/(1.f-zone);
    // Original switch decoder: right -> column 6 (x=-3),
    // up -> row 0 (y=-3). Camera heading is added by PlayerAction.
    result.angle=std::atan2(-x,y);
    return result;
}
void set_analog_movement(const std::array<AnalogMovement,4>& inputs){current=inputs;}
namespace {
uint32_t ram_word(const uint8_t *ram,size_t offset){uint32_t value;std::memcpy(&value,ram+offset,4);return value;}
float ram_float(const uint8_t *ram,size_t offset){float value;std::memcpy(&value,ram+offset,4);return value;}
// Live gameplay, joined and not held by an original blocking combination.
bool analog_owns(const uint8_t *ram,unsigned p) {
    if((ram_word(ram,0x21cc00)&0xc000u)!=0x4000u)return false;
    return current[p].active && (ram_word(ram,0x21cc44)&(1u<<p)) && !(ram_word(ram,0x21ccf0)&(p?4u:1u));
}
}
float analog_locomotion_anim_factor(float strength) {
    // Movement speed is linear in strength; match it, but keep a floor so a
    // barely-moving character still steps instead of gliding on frozen feet.
    constexpr float floor=0.35f;
    if(!(strength>0))return 1.f;
    return std::clamp(strength,floor,1.f);
}
void apply_analog_locomotion_anim(uint8_t *ram,size_t size,uint32_t player) {
    const uint32_t record=player&0x7fffffu;
    if(size<0x21d790 || (player&0xe0000000u)!=0x80000000u || record+0x22c>size)return;
    const uint32_t p=ram_word(ram,record);
    if(p>=4 || !analog_owns(ram,p))return;
    // WALK1/WALK2/RUN1/RUN2 (0x09..0x0C) and SHIELD_RUN (0x0E) only.
    const uint32_t action=ram_word(ram,record+0x228);
    if(action-9u>=4u && action!=0x0eu)return;
    const float factor=analog_locomotion_anim_factor(current[p].strength);
    if(factor>=1.f)return;
    // Player Atree at +0x5C, AnimState at +0x60: playing +0x1E, start_time
    // +0x20, blend_end +0x24, now +0x30 (time of its last update).
    const uint32_t anim=record+0x60;
    int16_t playing;std::memcpy(&playing,ram+anim+0x1e,2);
    if(!playing)return;
    const float clock=ram_float(ram,0x21cf4c),last=ram_float(ram,anim+0x30),blend_end=ram_float(ram,anim+0x24);
    if(blend_end!=0.f && last<blend_end)return; // leave sequence blends untouched
    const float delta=clock-last;
    if(!(delta>0.f && delta<0.25f))return;      // first update, pause or clock jump
    // Frames are (clock-start_time)/duration: delaying start_time by the
    // unplayed share of this frame's time slows the cycle without touching
    // the sequence rate, loop or end events.
    const float start=ram_float(ram,anim+0x20)+(1.f-factor)*delta;
    std::memcpy(ram+anim+0x20,&start,4);
}
void apply_analog_movement(uint8_t *ram,size_t size) {
    if(size<0x21d790)return;
    auto word=[&](size_t offset){return ram_word(ram,offset);};
    // Only live gameplay: never replace recorded demo/menu/operator inputs.
    if((word(0x21cc00)&0xc000u)!=0x4000u)return;
    const auto joined=word(0x21cc44),blocked=word(0x21ccf0);
    for(unsigned p=0;p<4;++p) {
        const auto &move=current[p];
        if(!move.active || !(joined&(1u<<p)) || (blocked&(p?4u:1u)))continue;
        auto *out=ram+0x21d720+p*0x1c;
        std::memcpy(out+0x14,&move.angle,4);
        std::memcpy(out+0x18,&move.strength,4);
    }
}
}
