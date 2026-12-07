#pragma once

#include "input_state.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace gdl::net {

inline constexpr std::uint64_t kCpuCyclesPerSecond=250000000;
inline constexpr std::uint32_t kTicksPerSecond=30;
inline constexpr std::size_t kPlayers=4;

std::uint64_t tick_for_cycle(std::uint64_t cycle) noexcept;

struct PlayerInputFrame {
    std::uint64_t tick=0;
    unsigned player=0;
    PadState pad{};
};

struct TickInputs {
    std::uint64_t tick=0;
    std::array<PadState,kPlayers> pads{};
    // Players seated for this tick (authoritative ticks only; InputBuffer leaves 0). Every peer
    // reads the same mask at the same tick, so guest-side seat rules stay in lockstep.
    std::uint16_t active_players=0;
};

std::vector<std::uint8_t> encode_input(const PlayerInputFrame& frame);
std::optional<PlayerInputFrame> decode_input(const std::vector<std::uint8_t>& packet);

class InputBuffer {
public:
    static constexpr std::size_t kRetainedTicks=240;

    explicit InputBuffer(std::uint16_t active_players=0);
    void set_active_players(std::uint16_t mask);
    std::uint16_t active_players() const noexcept {return active_players_;}
    bool submit(const PlayerInputFrame& frame,std::string& error);
    bool ready(std::uint64_t tick) const;
    std::uint16_t present(std::uint64_t tick) const; // players with input for this tick
    std::optional<TickInputs> take(std::uint64_t tick);
    // Takes whatever arrived for this tick even if a player is missing (host late fill);
    // active_players of the result holds the players present.
    TickInputs take_partial(std::uint64_t tick);
    void expire_before(std::uint64_t tick);
    std::size_t retained_ticks() const {return ticks_.size();}

private:
    struct Entry {
        std::uint64_t tick=0;
        std::array<PadState,kPlayers> pads{};
        std::uint16_t present=0;
    };

    Entry* find(std::uint64_t tick);
    const Entry* find(std::uint64_t tick) const;
    std::uint16_t active_players_=0;
    std::deque<Entry> ticks_;
};

struct InputPacket {
    std::uint64_t tick=0;
    std::uint16_t active_players=0;
    std::array<PadState,kPlayers> pads{};
};

std::vector<std::uint8_t> encode_tick(const InputPacket& packet);
std::optional<InputPacket> decode_tick(const std::vector<std::uint8_t>& packet);

std::uint64_t hash_inputs(const TickInputs& inputs) noexcept;

} // namespace gdl::net
