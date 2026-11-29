#include "multiplayer_runtime.h"

#include <algorithm>
#include <stdexcept>

namespace gdl::net {
bool MultiplayerRuntime::begin_host(const std::vector<MultiplayerPeer>& peers,unsigned local_player,
                                    std::uint64_t input_delay_ticks,std::string* error) {
    return begin(SessionRole::Host,peers,local_player,input_delay_ticks,error);
}

bool MultiplayerRuntime::begin_client(const std::vector<MultiplayerPeer>& peers,unsigned local_player,
                                      std::uint64_t input_delay_ticks,std::string* error) {
    return begin(SessionRole::Client,peers,local_player,input_delay_ticks,error);
}

bool MultiplayerRuntime::begin(SessionRole role,const std::vector<MultiplayerPeer>& peers,
                               unsigned local_player,std::uint64_t input_delay_ticks,std::string* error) {
    stop();
    if(peers.empty()||peers.size()>kPlayers) {
        if(error)*error="multiplayer roster must contain 1..4 players";
        return false;
    }
    std::uint16_t active=0;
    bool have_local=false;
    for(const auto& peer:peers) {
        if(peer.player>=kPlayers||peer.id.empty()||(active&(1u<<peer.player))) {
            if(error)*error="multiplayer roster has an invalid or duplicate player";
            return false;
        }
        if(peer.player==local_player)have_local=true;
        active=std::uint16_t(active|(1u<<peer.player));
        player_by_peer_[peer.id]=peer.player;
    }
    if(!have_local) {
        if(error)*error="multiplayer roster does not contain the local player";
        player_by_peer_.clear();
        return false;
    }
    if(role==SessionRole::Client) {
        const bool explicit_owner=std::any_of(peers.begin(),peers.end(),[](const auto& peer){return peer.owner;});
        const auto host=std::find_if(peers.begin(),peers.end(),[&](const MultiplayerPeer& peer){return explicit_owner?peer.owner:peer.player==0;});
        if(host==peers.end()) {
            if(error)*error="multiplayer client roster does not contain player one (the host)";
            player_by_peer_.clear();
            return false;
        }
        host_peer_=host->id;
    } else {
        if(std::none_of(peers.begin(),peers.end(),[&](const auto& p){return p.player==local_player&&(p.owner||local_player==0);})) {
            if(error)*error="multiplayer host must own player one";
            player_by_peer_.clear();
            return false;
        }
    }
    try {
        session_=std::make_unique<NetworkSession>(role,local_player,active,input_delay_ticks);
    } catch(const std::exception& e) {
        if(error)*error=e.what();
        player_by_peer_.clear();
        host_peer_.clear();
        return false;
    }
    next_tick_=0;
    last_local_.reset();
    last_error_.clear();
    return true;
}

void MultiplayerRuntime::stop() {
    session_.reset();
    player_by_peer_.clear();
    host_peer_.clear();
    next_tick_=0;
    last_local_.reset();
    last_error_.clear();
}

bool MultiplayerRuntime::host() const noexcept {
    return session_&&session_->role()==SessionRole::Host;
}

std::uint64_t MultiplayerRuntime::next_tick() const noexcept {return next_tick_;}
std::uint16_t MultiplayerRuntime::active_players() const noexcept {return session_?session_->active_players():0;}
unsigned MultiplayerRuntime::local_player() const noexcept {return session_?session_->local_player():0;}

MultiplayerSnapshot MultiplayerRuntime::snapshot() const {
    MultiplayerSnapshot result;
    if(session_) {
        result.active=true;
        result.role=session_->role();
        result.local_player=session_->local_player();
        result.active_players=session_->active_players();
        result.next_tick=next_tick_;
        result.error=last_error_;
    }
    return result;
}

bool MultiplayerRuntime::fail(const std::string& error) {
    last_error_=error;
    return false;
}

bool MultiplayerRuntime::record_local(std::uint64_t tick,const PadState& pad) {
    if(!session_)return fail("multiplayer session is inactive");
    std::string error;
    if(last_local_&&last_local_->tick==tick) {
        (void)pad;
        return true;
    }
    if(!session_->submit_local(tick,pad,error))return fail(error);
    last_local_=PlayerInputFrame{tick,session_->local_player(),pad};
    return true;
}

std::optional<TickInputs> MultiplayerRuntime::advance(std::uint64_t tick,const PadState& local_pad) {
    if(!session_)return {};
    if(tick<next_tick_) {
        last_error_.clear();
        return {};
    }
    if(tick!=next_tick_) {
        fail("network timeline requested out of order");
        return {};
    }
    if(!record_local(tick,local_pad))return {};
    std::string error;
    if(host()) {
        auto authoritative=session_->make_authoritative_tick(tick,error);
        if(!authoritative) {
            if(error=="waiting for player input")last_error_=error;
            else fail(error);
            return {};
        }
    }
    auto inputs=session_->take(tick);
    if(!inputs)return {};
    ++next_tick_;
    if(last_local_&&last_local_->tick<next_tick_)last_local_.reset();
    last_error_.clear();
    return inputs;
}

bool MultiplayerRuntime::receive(const std::string& peer,const std::vector<std::uint8_t>& bytes) {
    if(!session_)return fail("multiplayer session is inactive");
    std::string error;
    bool ok=false;
    if(session_->role()==SessionRole::Host) {
        const auto player=player_by_peer_.find(peer);
        if(player==player_by_peer_.end())return fail("network packet came from an unknown player");
        ok=session_->receive_input(player->second,bytes,error);
    } else {
        if(peer!=host_peer_)return fail("authoritative packet did not come from the host");
        ok=session_->receive_host_tick(bytes,error);
    }
    return ok||fail(error);
}

bool MultiplayerRuntime::disconnect(const std::string& peer) {
    if(!session_)return fail("multiplayer session is inactive");
    const auto player=player_by_peer_.find(peer);
    if(player==player_by_peer_.end())return fail("cannot disconnect an unknown player");
    if(player->second==session_->local_player())return fail("cannot disconnect the local player");
    try {
        session_->disconnect_player(player->second);
    } catch(const std::exception& e) {
        return fail(e.what());
    }
    player_by_peer_.erase(player);
    return true;
}

std::vector<std::string> MultiplayerRuntime::waiting_on() const {
    std::vector<std::string> result;
    if(!session_)return result;
    if(session_->role()==SessionRole::Host) {
        const auto missing=session_->missing_players(next_tick_);
        for(const auto& [peer,player]:player_by_peer_)
            if(player!=session_->local_player()&&(missing&(1u<<player)))result.push_back(peer);
        std::sort(result.begin(),result.end());
    } else if(!host_peer_.empty())result.push_back(host_peer_);
    return result;
}

std::vector<MultiplayerPacket> MultiplayerRuntime::take_outbound() {
    if(!session_)return {};
    const auto packets=session_->take_outbound_packets();
    std::vector<MultiplayerPacket> result;
    result.reserve(packets.size());
    for(const auto& packet:packets) {
        result.push_back({host()?std::string():host_peer_,packet.bytes,packet.reliable,host()});
    }
    return result;
}

} // namespace gdl::net
