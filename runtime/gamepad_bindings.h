#ifndef GDL_GAMEPAD_BINDINGS_H
#define GDL_GAMEPAD_BINDINGS_H

#include <SDL3/SDL_gamepad.h>
#include <array>
#include <set>
#include <string>

namespace gdl {
// Run after explicit bindings and connected players have claimed their pads.
// A reconnect can arrive with a new SDL instance ID, or in reverse seat order.
template<class Devices,class Preference>
void fill_auto_pads(const Devices& devices,const std::array<std::string,4>& unplugged,
                    std::array<SDL_JoystickID,4>& assigned,std::set<SDL_JoystickID>& taken,
                    Preference preference_of){
    for(bool restore:{true,false}){
        for(unsigned p=0;p<4;++p){
            if(assigned[p] || preference_of(p)!="auto" || (restore&&unplugged[p].empty()))continue;
            for(const auto& d:devices){
                if(restore&&(d.session_only||d.key!=unplugged[p]))continue;
                if(taken.insert(d.id).second){assigned[p]=d.id;break;}
            }
        }
    }
}

// Stable host-config names. SDL's mapping strings use a different vocabulary
// (for example "a" and "dpup"), so never serialize them as these action tokens.
// Guide is reserved for opening the PC menu and is deliberately absent.
struct GamepadButtonBinding { int button; const char *token; const char *label; };
inline constexpr GamepadButtonBinding gamepad_button_bindings[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, "south", "South (A / Cross)"},
    {SDL_GAMEPAD_BUTTON_EAST, "east", "East (B / Circle)"},
    {SDL_GAMEPAD_BUTTON_WEST, "west", "West (X / Square)"},
    {SDL_GAMEPAD_BUTTON_NORTH, "north", "North (Y / Triangle)"},
    {SDL_GAMEPAD_BUTTON_BACK, "back", "Back / Select"},
    {SDL_GAMEPAD_BUTTON_START, "start", "Start / Menu"},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, "left_stick", "Left stick click"},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, "right_stick", "Right stick click"},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "left_shoulder", "Left shoulder"},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "right_shoulder", "Right shoulder"},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, "dpad_up", "D-pad up"},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, "dpad_down", "D-pad down"},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, "dpad_left", "D-pad left"},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, "dpad_right", "D-pad right"},
    {SDL_GAMEPAD_BUTTON_MISC1, "misc1", "Extra button 1"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "right_paddle1", "Right paddle 1"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "left_paddle1", "Left paddle 1"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, "right_paddle2", "Right paddle 2"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, "left_paddle2", "Left paddle 2"},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, "touchpad", "Touchpad click"},
    {SDL_GAMEPAD_BUTTON_MISC2, "misc2", "Extra button 2"},
    {SDL_GAMEPAD_BUTTON_MISC3, "misc3", "Extra button 3"},
    {SDL_GAMEPAD_BUTTON_MISC4, "misc4", "Extra button 4"},
    {SDL_GAMEPAD_BUTTON_MISC5, "misc5", "Extra button 5"},
    {SDL_GAMEPAD_BUTTON_MISC6, "misc6", "Extra button 6"},
};

// Cabinet switches on the IOASIC SYSTEM port (active low; MAME 0.289
// vegas.cpp PORT_START("SYSTEM")). Index order is gdl::OperatorSwitch in
// settings.h; default keys are PcSettings::operator_keys.
struct OperatorSwitchBinding { unsigned short system_mask; const char *name,*label,*default_key,*help; };
inline constexpr OperatorSwitchBinding operator_switch_bindings[] = {
    {0x0010, "test", "Operator test switch", "F2", "Opens the arcade operator menu (the game restarts into it)"},
    {0x0040, "service", "Service credit", "9", "Adds a credit without the coin counters"},
    {0x0008, "tilt", "Tilt switch", "", "The cabinet's slam/tilt switch"},
};
// SYSTEM port bits to pull low for a set of held switches (bit n = switch n).
inline constexpr unsigned short operator_system_mask(unsigned held) noexcept {
    unsigned short mask=0;
    for(unsigned n=0;n<sizeof(operator_switch_bindings)/sizeof(operator_switch_bindings[0]);++n)
        if(held&(1u<<n))mask=static_cast<unsigned short>(mask|operator_switch_bindings[n].system_mask);
    return mask;
}

inline const char *gamepad_binding_token(int button) noexcept {
    for(const auto &binding:gamepad_button_bindings)if(binding.button==button)return binding.token;
    return nullptr;
}
inline int gamepad_binding_button(const std::string &token) noexcept {
    for(const auto &binding:gamepad_button_bindings)if(token==binding.token)return binding.button;
    return SDL_GAMEPAD_BUTTON_INVALID;
}
inline const char *gamepad_binding_label(const std::string &token) noexcept {
    if(token.empty())return "Unbound";
    if(token=="left_trigger")return "Left trigger";
    if(token=="right_trigger")return "Right trigger";
    for(const auto &binding:gamepad_button_bindings)if(token==binding.token)return binding.label;
    return "Unknown binding";
}
}

#endif
