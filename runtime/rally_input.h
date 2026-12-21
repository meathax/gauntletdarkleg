#pragma once

#include "input_state.h"
#include "settings.h"
#include <SDL3/SDL_keyboard.h>
#include <algorithm>
#include <array>

namespace gdl {
// Optional shortcuts only. The keyboard is shared across all four profiles,
// while a trigger belongs to its own controller (and any cabinet switch).
struct RallyBindings {
    static constexpr std::array<SDL_Scancode,4> codes{{SDL_SCANCODE_R,SDL_SCANCODE_KP_5,SDL_SCANCODE_UNKNOWN,SDL_SCANCODE_UNKNOWN}};
    static constexpr std::array<SDL_Scancode,4> send_codes{{SDL_SCANCODE_T,SDL_SCANCODE_KP_6,SDL_SCANCODE_UNKNOWN,SDL_SCANCODE_UNKNOWN}};
    std::array<bool,4> keys{{true,true,false,false}};
    std::array<bool,4> send_keys{{true,true,false,false}};
    std::array<bool,4> triggers{},send_triggers{},view_shortcut{};
    std::array<bool,4> first_layout{};

    void resolve(const PcSettings &settings) {
        *this=RallyBindings{};
        const auto reserve=[&](const auto &names) {
            for(const auto &name:names)if(!name.empty()){
                const auto code=SDL_GetScancodeFromName(name.c_str());
                for(unsigned c=0;c<2;++c){
                    if(codes[c]==code)keys[c]=false;
                    if(send_codes[c]==code)send_keys[c]=false;
                }
            }
        };
        for(const auto &profile:settings.keys)reserve(profile);
        reserve(settings.operator_keys);
        const auto resolve_button=[&](const char *name,auto &available){
            if(std::find(settings.operator_pad.begin(),settings.operator_pad.end(),name)!=settings.operator_pad.end())return;
            for(unsigned c=0;c<4;++c){
                const auto &bindings=settings.gamepad_bindings[c];
                available[c]=std::find(bindings.begin(),bindings.end(),name)==bindings.end();
            }
        };
        resolve_button("left_trigger",triggers);
        resolve_button("right_trigger",send_triggers);
        resolve_button("dpad_up",view_shortcut);
        for(unsigned c=0;c<4;++c)first_layout[c]=settings.first_person_layout(c);
    }
};

// Always sample both commands, even while disabled. A press in a menu, on
// another seat or before a rebind must be released before it can issue orders.
struct RallyInput {
    struct Source {
        bool key,key_free;
        int trigger;
        bool trigger_free;
    };
    struct Press {
        bool key_down=false,trigger_down=false;
        int key_edge=-1,trigger_edge=-1;
        // Retain the rising edge even if SDL reports its release before the
        // next poll. Tag it with the seat that owned the controls at the time.
        void note_key(bool down,int seat) {
            if(down&&!key_down)key_edge=seat;
            key_down=down;
        }
        void note_trigger(int value,int seat) {
            if(value>16000&&!trigger_down)trigger_edge=seat;
            trigger_down=value>16000||(trigger_down&&value>=10000);
        }
        bool sample(Source now,int seat) {
            note_key(now.key,seat);
            note_trigger(now.trigger,seat);
            const bool pressed=seat>=0&&((key_edge==seat&&now.key_free)||(trigger_edge==seat&&now.trigger_free));
            key_edge=trigger_edge=-1;
            return pressed;
        }
    } regroup,send;

    void sample(PadState &pad,int seat,Source recall,Source direct) {
        const bool guard=regroup.sample(recall,seat);
        const bool target=send.sample(direct,seat);
        pad.call_companions=guard;
        pad.direct_companions=target&&!guard;
    }
};
}
