#pragma once

#include "netplay.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace gdl::net {

inline constexpr std::uint64_t kDefaultInputDelayTicks=2;
// The host pre-fills this many neutral ticks for every active player at the start
// of each session/epoch. It is a protocol constant, independent of any peer's own
// input delay, so every peer knows where its first real input must land.
inline constexpr std::uint64_t kInitialBufferTicks=kDefaultInputDelayTicks;
// 0 = the local input enters the very tick it was sampled for (the host, whose input needs
// no network trip); guests never go below one tick.
inline constexpr std::uint64_t kMinInputDelayTicks=0;
// 12 ticks (400 ms) of delay keeps a 350 ms round trip with jitter playable without the host filling inputs.
inline constexpr std::uint64_t kMaxInputDelayTicks=12;

enum class SessionRole {
    Host,
    Client
};

struct OutboundSessionPacket {
    std::vector<std::uint8_t> bytes;
    bool reliable=true;
};

class NetworkSession {
public:
    NetworkSession(SessionRole role,unsigned local_player,std::uint16_t active_players,
                   std::uint64_t input_delay_ticks=kDefaultInputDelayTicks);

    SessionRole role() const noexcept {return role_;}
    unsigned local_player() const noexcept {return local_player_;}
    std::uint64_t input_delay_ticks() const noexcept {return input_delay_ticks_;}
    // Changes the local input delay without breaking the timeline: a larger delay
    // repeats the next local input into the gap, a smaller one skips local samples
    // until the requested tick passes the last one already sent. Clamped to
    // kMinInputDelayTicks..kMaxInputDelayTicks.
    void set_input_delay(std::uint64_t ticks) noexcept;
    std::uint16_t active_players() const noexcept {return active_players_;}

    bool submit_local(std::uint64_t input_tick,const PadState& pad,std::string& error);
    // Every seat this PC plays (local_players()): pads indexed by player slot.
    bool submit_local(std::uint64_t input_tick,const std::array<PadState,kPlayers>& pads,std::string& error);
    // sender_players: every seat the sending PC plays (its own and its local guests'); the frame must be for one.
    bool receive_input(std::uint16_t sender_players,const std::vector<std::uint8_t>& bytes,std::string& error);
    // Local guests (docs/multiplayer.md): seats this PC plays besides local_player(). Host: add_player() seats them.
    void set_local_extra(std::uint16_t mask) noexcept {local_extra_=std::uint16_t(mask&0xFu&~(1u<<local_player_));}
    std::uint16_t local_players() const noexcept {return std::uint16_t((1u<<local_player_)|local_extra_);}
    // Host: seat a player from the next produced tick. Until its first input arrives the seat plays a neutral pad
    // without holding the party (its PC learns of the seat one round trip later). False: already seated.
    bool add_player(unsigned player,bool local);
    std::uint16_t fresh_players() const noexcept {return fresh_;}
    bool receive_host_tick(const std::vector<std::uint8_t>& bytes,std::string& error);
    // fill: produce the tick even if guests' inputs are missing, repeating each missing
    // player's last authoritative pad (filled receives those players). Every peer applies the
    // host's tick, so lockstep holds; a late input for an already produced tick is dropped.
    std::optional<InputPacket> make_authoritative_tick(std::uint64_t tick,std::string& error,
                                                       bool fill=false,std::uint16_t* filled=nullptr);
    std::optional<TickInputs> take(std::uint64_t tick);
    void set_active_players(std::uint16_t mask);
    void disconnect_player(unsigned player);
    std::vector<OutboundSessionPacket> take_outbound_packets();
    std::size_t queued_authoritative_ticks() const;
    // Client: every tick below this has arrived (or was consumed), without a gap.
    std::uint64_t available_until() const;
    bool waiting_for_host_inputs(std::uint64_t tick) const;
    // Host only: active players whose input for this tick has not arrived yet.
    std::uint16_t missing_players(std::uint64_t tick) const;
    // Client: authoritative ticks whose pad for the local player differs from the input this
    // PC sent for that tick (the host filled it because it arrived too late).
    std::uint64_t local_overrides() const noexcept {return local_overrides_;}

private:
    SessionRole role_;
    unsigned local_player_;
    std::uint64_t input_delay_ticks_;
    std::uint16_t active_players_;
    std::uint16_t local_extra_=0;   // local guests' seats
    std::uint16_t fresh_=0;         // host: seats added this epoch whose first input has not arrived (neutral until then)
    InputBuffer host_inputs_;
    std::deque<InputPacket> authoritative_;
    std::uint64_t next_host_tick_=0;
    std::uint64_t last_local_target_=kInitialBufferTicks-1; // highest tick holding a local input
    std::uint64_t next_take_tick_=0;   // client: ticks below this were consumed (late copies are dropped)
    std::uint64_t local_overrides_=0;
    std::deque<PlayerInputFrame> sent_local_; // client: recent local inputs, for override detection
    std::array<PadState,kPlayers> last_pads_{}; // host: each player's last authoritative pad
    std::vector<OutboundSessionPacket> outbound_;
};

} // namespace gdl::net
