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
    // Local one-shot edges for AI companions (offline play only; never sent to a party).
    bool call_companions=false;
    bool direct_companions=false;
    // Netplay bytes 14-15. Zero keeps normal arcade steering.
    std::uint16_t eye_heading=0;
};
// PadState::flags: per-player choices that travel with the input so every peer simulates them deterministically.
// kPadCodeCharacters: this player may walk to the secret code characters on the select screen (runtime/code_characters.h).
// kPadSmoothAnalog: this player uses smooth analog movement (analog deadzone is pre-applied to x/y before sending).
inline constexpr std::uint8_t kPadCodeCharacters=1u;
inline constexpr std::uint8_t kPadSmoothAnalog=2u;
// Bits 2..7 carry a one-based companion roster selection (offline play; the netplay wire refuses them). Zero leaves
// the cursor to the player.
inline constexpr unsigned kCompanionShift=2;
inline constexpr std::uint8_t kCompanionMask=0xfc;

} // namespace gdl
