#pragma once

#include <cstdint>

namespace gdl {

enum PadButton:uint32_t { Up=1,Down=2,Left=4,Right=8,Attack=16,Magic=32,Turbo=64,Start=128,Coin=256 };

struct PadState {
    std::uint32_t buttons=0;
    std::int16_t x=0,y=0;
    bool connected=false;
    std::uint32_t digital_buttons=0;
    // Per-player choices that travel with the input (netplay wire byte 13): every peer simulates the same
    // value at the same tick. 0 everywhere = the original game.
    std::uint8_t flags=0;
};
// PadState::flags: this player may walk to the secret code characters on the select screen (setting
// code_characters of the PC the player sits at; runtime/code_characters.h). A cosmetic model choice.
inline constexpr std::uint8_t kPadCodeCharacters=1u;
inline constexpr std::uint8_t kPadKnownFlags=kPadCodeCharacters;

} // namespace gdl
