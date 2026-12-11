#pragma once

#include "network_session.h"

#include <cstdint>
#include <array>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gdl::net {

struct MultiplayerPeer {
    std::string id;
    unsigned player=0;
    bool owner=false;
};

struct MultiplayerPacket {
    std::string peer;
    std::vector<std::uint8_t> bytes;
    bool reliable=true;
    bool broadcast=false;
};

struct MultiplayerSnapshot {
    bool active=false;
    SessionRole role=SessionRole::Client;
    unsigned local_player=0;
    std::uint16_t active_players=1;
    std::uint64_t next_tick=0;
    std::string error;
};

// Owns the authoritative input timeline. Transports only move the encoded
// packets; this class has no socket, EOS, UI or guest dependencies.
class MultiplayerRuntime {
public:
    MultiplayerRuntime()=default;

    bool begin_host(const std::vector<MultiplayerPeer>& peers,unsigned local_player,
                    std::uint64_t input_delay_ticks=kDefaultInputDelayTicks,std::string* error=nullptr);
    bool begin_client(const std::vector<MultiplayerPeer>& peers,unsigned local_player,
                      std::uint64_t input_delay_ticks=kDefaultInputDelayTicks,std::string* error=nullptr);
    void stop();

    bool active() const noexcept {return bool(session_);}
    bool host() const noexcept;
    std::uint64_t next_tick() const noexcept;
    std::uint16_t active_players() const noexcept;
    unsigned local_player() const noexcept;
    const std::string& last_error() const noexcept {return last_error_;}
    std::uint64_t input_delay() const noexcept {return session_?session_->input_delay_ticks():0;}
    void set_input_delay(std::uint64_t ticks) noexcept {if(session_)session_->set_input_delay(ticks);}
    // Host: peer IDs whose input for the next tick is still missing. Client: the host
    // when its authoritative tick has not arrived. Empty when nothing is outstanding.
    std::vector<std::string> waiting_on() const;
    MultiplayerSnapshot snapshot() const;

    // Repeated calls with the same tick are idempotent. The returned pads are
    // the only inputs that may enter the guest for that tick.
    // fill (host only): produce the tick without the guests still missing, repeating their
    // last pads (last_filled() names them). Used after a grace period, so one bad link
    // does not freeze the party.
    std::optional<TickInputs> advance(std::uint64_t tick,const PadState& local_pad,bool fill=false);
    // Every seat this PC plays: pads indexed by player slot (local_players()).
    std::optional<TickInputs> advance(std::uint64_t tick,const std::array<PadState,kPlayers>& local_pads,bool fill=false);
    // Local guests (docs/multiplayer.md): extra seats a PC plays besides its own.
    //   host: add_seat(peer, player) seats `player` for that PC (this PC: its own peer id) from the next tick;
    //         remove_seat(player) frees one again. Both false if it does not apply.
    //   guest: set_local_extra(mask) the extra seats the host's seat list gives this PC.
    bool add_seat(const std::string& peer,unsigned player);
    bool remove_seat(unsigned player);
    void set_local_extra(std::uint16_t mask);
    std::uint16_t local_players() const noexcept {return session_?session_->local_players():0;}
    // every seat a peer plays (its own slot and its guests'); 0 unknown
    std::uint16_t seats_of(const std::string& peer) const;
    std::uint16_t last_filled() const noexcept {return last_filled_;}
    // Client: every tick below this has arrived from the host without a gap.
    std::uint64_t available_until() const {return session_&&!host()?session_->available_until():0;}
    // Client: ticks the host filled for this PC because its input came too late.
    std::uint64_t local_overrides() const noexcept {return session_?session_->local_overrides():0;}
    // Peer ids by player slot (host: the guests to fill / name).
    std::string peer_for_player(unsigned player) const;
    bool receive(const std::string& peer,const std::vector<std::uint8_t>& bytes);
    bool disconnect(const std::string& peer);
    std::vector<MultiplayerPacket> take_outbound();

private:
    bool begin(SessionRole role,const std::vector<MultiplayerPeer>& peers,unsigned local_player,
               std::uint64_t input_delay_ticks,std::string* error);
    bool fail(const std::string& error);
    bool record_local(std::uint64_t tick,const std::array<PadState,kPlayers>& pads);
    std::unique_ptr<NetworkSession> session_;
    std::unordered_map<std::string,unsigned> player_by_peer_;
    std::unordered_map<std::string,std::uint16_t> extra_by_peer_;   // host: local guests' seats by PC
    std::string host_peer_;
    std::uint64_t next_tick_=0;
    std::optional<std::uint64_t> last_local_;   // tick of the last local submission
    std::uint16_t last_filled_=0;
    // Loss recovery: every packet the session sends reliably is repeated in an unreliable
    // batch with the ones before it (kRedundantFrames), so a lost datagram costs one frame
    // interval instead of a retransmit (EOS reliable-ordered stalls every later packet).
    static constexpr std::size_t kRedundantFrames=8;
    std::deque<std::vector<std::uint8_t>> recent_;
    std::string last_error_;
};

} // namespace gdl::net
