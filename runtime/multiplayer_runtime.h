#pragma once

#include "network_session.h"

#include <cstdint>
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
    std::optional<TickInputs> advance(std::uint64_t tick,const PadState& local_pad);
    bool receive(const std::string& peer,const std::vector<std::uint8_t>& bytes);
    bool disconnect(const std::string& peer);
    std::vector<MultiplayerPacket> take_outbound();

private:
    bool begin(SessionRole role,const std::vector<MultiplayerPeer>& peers,unsigned local_player,
               std::uint64_t input_delay_ticks,std::string* error);
    bool fail(const std::string& error);
    bool record_local(std::uint64_t tick,const PadState& pad);
    std::unique_ptr<NetworkSession> session_;
    std::unordered_map<std::string,unsigned> player_by_peer_;
    std::string host_peer_;
    std::uint64_t next_tick_=0;
    std::optional<PlayerInputFrame> last_local_;
    std::string last_error_;
};

} // namespace gdl::net
