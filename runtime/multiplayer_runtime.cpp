#include "multiplayer_runtime.h"

#include <algorithm>
#include <stdexcept>

namespace gdl::net {
namespace {
constexpr std::uint8_t kBatchMagic[5]={'G','D','L','B',1};
bool is_batch(const std::vector<std::uint8_t>& bytes) {
    return bytes.size()>=6&&std::equal(std::begin(kBatchMagic),std::end(kBatchMagic),bytes.begin());
}
}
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
            player_by_peer_.clear();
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
    last_filled_=0;recent_.clear();
    return true;
}

void MultiplayerRuntime::stop() {
    session_.reset();
    player_by_peer_.clear();extra_by_peer_.clear();
    host_peer_.clear();
    next_tick_=0;
    last_local_.reset();
    last_error_.clear();
    last_filled_=0;recent_.clear();
}

std::string MultiplayerRuntime::peer_for_player(unsigned player) const {
    for(const auto& [peer,slot]:player_by_peer_)if(slot==player)return peer;
    for(const auto& [peer,mask]:extra_by_peer_)if(player<kPlayers&&(mask&(1u<<player)))return peer;
    return {};
}

std::uint16_t MultiplayerRuntime::seats_of(const std::string& peer) const {
    std::uint16_t mask=0;
    if(const auto it=player_by_peer_.find(peer);it!=player_by_peer_.end())mask=std::uint16_t(1u<<it->second);
    if(const auto it=extra_by_peer_.find(peer);it!=extra_by_peer_.end())mask=std::uint16_t(mask|it->second);
    return mask;
}

bool MultiplayerRuntime::add_seat(const std::string& peer,unsigned player) {
    if(!session_||!host()||player>=kPlayers)return false;
    const auto owner=player_by_peer_.find(peer);
    if(owner==player_by_peer_.end())return fail("cannot seat a guest for an unknown PC");
    if(!session_->add_player(player,owner->second==session_->local_player()))return false;
    extra_by_peer_[peer]=std::uint16_t(extra_by_peer_[peer]|(1u<<player));
    return true;
}

bool MultiplayerRuntime::remove_seat(unsigned player) {
    if(!session_||!host()||player>=kPlayers||player==session_->local_player())return false;
    bool found=false;
    for(auto& [peer,mask]:extra_by_peer_)if(mask&(1u<<player)){mask=std::uint16_t(mask&~(1u<<player));found=true;}
    if(!found||!(session_->active_players()&(1u<<player)))return false;
    try{session_->disconnect_player(player);}catch(const std::exception& e){return fail(e.what());}
    return true;
}

void MultiplayerRuntime::set_local_extra(std::uint16_t mask) {
    if(!session_||host())return;
    const auto before=session_->local_players();
    session_->set_local_extra(mask);
    // Never retransmit a dropped controller's pads in a later loss-recovery
    // batch. Its slot might already have been assigned to another guest.
    const auto removed=std::uint16_t(before&~session_->local_players());
    if(removed)recent_.erase(std::remove_if(recent_.begin(),recent_.end(),[removed](const auto& bytes){
        const auto frame=decode_input(bytes);
        return frame&&(removed&(1u<<frame->player));
    }),recent_.end());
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

bool MultiplayerRuntime::record_local(std::uint64_t tick,const std::array<PadState,kPlayers>& pads) {
    if(!session_)return fail("multiplayer session is inactive");
    std::string error;
    if(last_local_&&*last_local_==tick)return true;
    if(!session_->submit_local(tick,pads,error))return fail(error);
    last_local_=tick;
    return true;
}

std::optional<TickInputs> MultiplayerRuntime::advance(std::uint64_t tick,const PadState& local_pad,bool fill) {
    std::array<PadState,kPlayers> pads{};
    if(session_)pads[session_->local_player()]=local_pad;
    return advance(tick,pads,fill);
}

std::optional<TickInputs> MultiplayerRuntime::advance(std::uint64_t tick,const std::array<PadState,kPlayers>& local_pad,bool fill) {
    last_filled_=0;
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
        auto authoritative=session_->make_authoritative_tick(tick,error,fill,&last_filled_);
        if(!authoritative) {
            if(error=="waiting for player input")last_error_=error;
            else fail(error);
            return {};
        }
    }
    auto inputs=session_->take(tick);
    if(!inputs)return {};
    ++next_tick_;
    if(last_local_&&*last_local_<next_tick_)last_local_.reset();
    last_error_.clear();
    return inputs;
}

bool MultiplayerRuntime::receive(const std::string& peer,const std::vector<std::uint8_t>& bytes) {
    if(!session_)return fail("multiplayer session is inactive");
    if(is_batch(bytes)) {
        // Redundant copies: stale or duplicate frames are accepted silently by the session.
        // One refused frame does not cost the others: when a dropped guest's seat has gone to another PC, the old PC's
        // batches still repeat a few inputs of that seat in front of its own player's.
        std::size_t at=6;const std::size_t count=bytes[5];bool accepted=true;std::string refused;
        for(std::size_t i=0;i<count;++i) {
            if(bytes.size()-at<2)return fail("malformed redundant input batch");
            const std::size_t size=std::size_t(bytes[at])|(std::size_t(bytes[at+1])<<8);at+=2;
            if(bytes.size()-at<size)return fail("malformed redundant input batch");
            const std::vector<std::uint8_t> frame(bytes.begin()+std::ptrdiff_t(at),bytes.begin()+std::ptrdiff_t(at+size));at+=size;
            if(is_batch(frame))return fail("malformed redundant input batch");
            if(!receive(peer,frame)&&accepted){accepted=false;refused=last_error_;}
        }
        if(at!=bytes.size())return fail("malformed redundant input batch");
        return accepted||fail(refused);
    }
    std::string error;
    bool ok=false;
    if(session_->role()==SessionRole::Host) {
        const auto seats=seats_of(peer);
        if(!seats)return fail("network packet came from an unknown player");
        ok=session_->receive_input(seats,bytes,error);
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
        // the PC's local guests leave with it
        if(const auto extra=extra_by_peer_.find(peer);extra!=extra_by_peer_.end()) {
            for(unsigned p=0;p<kPlayers;++p)
                if((extra->second&(1u<<p))&&(session_->active_players()&(1u<<p)))session_->disconnect_player(p);
            extra_by_peer_.erase(extra);
        }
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
        const auto missing=std::uint16_t(session_->missing_players(next_tick_)&~session_->fresh_players());
        for(const auto& [peer,player]:player_by_peer_)
            if(player!=session_->local_player()&&(missing&seats_of(peer)))result.push_back(peer);
        std::sort(result.begin(),result.end());
    } else if(!host_peer_.empty())result.push_back(host_peer_);
    return result;
}

std::vector<MultiplayerPacket> MultiplayerRuntime::take_outbound() {
    if(!session_)return {};
    auto packets=session_->take_outbound_packets();
    std::vector<MultiplayerPacket> result;
    if(packets.empty())return result;
    result.reserve(packets.size()+1);
    const auto target=host()?std::string():host_peer_;
    // A guest PC sends one frame per seat each tick. Keep the same span of ticks.
    const std::size_t keep=host()?kRedundantFrames:kRedundantFrames*std::size_t(__builtin_popcount(session_->local_players()));
    for(auto& packet:packets) {
        result.push_back({target,packet.bytes,packet.reliable,host()});
        recent_.push_back(std::move(packet.bytes));
        while(recent_.size()>keep)recent_.pop_front();
    }
    std::size_t size=sizeof(kBatchMagic)+1;
    for(const auto& frame:recent_)size+=2+frame.size();
    std::vector<std::uint8_t> batch;
    batch.reserve(size);
    batch.insert(batch.end(),std::begin(kBatchMagic),std::end(kBatchMagic));
    batch.push_back(std::uint8_t(recent_.size()));
    for(const auto& frame:recent_) {
        batch.push_back(std::uint8_t(frame.size()));batch.push_back(std::uint8_t(frame.size()>>8));
        batch.insert(batch.end(),frame.begin(),frame.end());
    }
    result.push_back({target,std::move(batch),false,host()});
    return result;
}

} // namespace gdl::net
