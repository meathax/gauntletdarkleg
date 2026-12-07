#include "network_session.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace gdl::net {
namespace {

bool player_bit(unsigned player) {
    return player<kPlayers;
}

bool valid_player_mask(std::uint16_t active_players) {
    return (active_players&~std::uint16_t(0x000f))==0;
}

bool same_pad(const PadState& left,const PadState& right) {
    return left.buttons==right.buttons&&left.x==right.x&&left.y==right.y&&
        left.digital_buttons==right.digital_buttons&&left.connected==right.connected&&left.flags==right.flags;
}

bool same_tick(const InputPacket& left,const InputPacket& right) {
    if(left.tick!=right.tick||left.active_players!=right.active_players)return false;
    for(std::size_t player=0;player<kPlayers;++player)
        if(!same_pad(left.pads[player],right.pads[player]))return false;
    return true;
}

}

NetworkSession::NetworkSession(SessionRole role,unsigned local_player,std::uint16_t active_players,
                               std::uint64_t input_delay_ticks):
    role_(role),local_player_(local_player),input_delay_ticks_(input_delay_ticks),
    active_players_(active_players),host_inputs_(active_players) {
    input_delay_ticks_=std::clamp(input_delay_ticks_,kMinInputDelayTicks,kMaxInputDelayTicks);
    if(!valid_player_mask(active_players))throw std::invalid_argument("network active-player mask must fit four players");
    if(!player_bit(local_player))throw std::invalid_argument("network local player must be 0..3");
    if(!(active_players&(1u<<local_player)))throw std::invalid_argument("network local player must be active");
    if(role_==SessionRole::Host) {
        std::string error;
        for(std::uint64_t tick=0;tick<kInitialBufferTicks;++tick) {
            for(unsigned player=0;player<kPlayers;++player) {
                if(!(active_players_&(1u<<player)))continue;
                PadState neutral{};
                neutral.connected=true;
                if(!host_inputs_.submit(PlayerInputFrame{tick,player,neutral},error))
                    throw std::logic_error("could not initialize network delay");
            }
        }
    }
}

bool NetworkSession::submit_local(std::uint64_t input_tick,const PadState& pad,std::string& error) {
    if(!(active_players_&(1u<<local_player_))) {
        error="local player is disconnected";
        return false;
    }
    if(input_tick>std::numeric_limits<std::uint64_t>::max()-input_delay_ticks_) {
        error="input tick overflows the delay window";
        return false;
    }
    const auto target=input_tick+input_delay_ticks_;
    error.clear();
    // Delay just shrank: this tick (and possibly a few more) already holds a local input.
    if(target<=last_local_target_)return true;
    // Delay grew (or first input after the neutral pre-fill): repeat this pad into the gap
    // so the host never waits for a tick nobody will send.
    for(auto tick=last_local_target_+1;tick<=target;++tick) {
        const PlayerInputFrame frame{tick,local_player_,pad};
        if(role_==SessionRole::Host) {
            if(!host_inputs_.submit(frame,error))return false;
        } else {
            outbound_.push_back({encode_input(frame),true});
            sent_local_.push_back(frame);
            if(sent_local_.size()>64)sent_local_.pop_front();
        }
    }
    last_local_target_=target;
    return true;
}

void NetworkSession::set_input_delay(std::uint64_t ticks) noexcept {
    input_delay_ticks_=std::clamp(ticks,kMinInputDelayTicks,kMaxInputDelayTicks);
}

bool NetworkSession::receive_input(unsigned sender_player,const std::vector<std::uint8_t>& bytes,
                                   std::string& error) {
    if(role_!=SessionRole::Host) {
        error="clients cannot accept authoritative player input";
        return false;
    }
    if(!player_bit(sender_player)||!(active_players_&(1u<<sender_player))) {
        error="input arrived for a disconnected player";
        return false;
    }
    const auto frame=decode_input(bytes);
    if(!frame) {
        error="malformed network input packet";
        return false;
    }
    if(frame->player!=sender_player) {
        error="network peer tried to submit another player's input";
        return false;
    }
    // Redundant copies (loss recovery) repeat recent inputs: one for a tick already
    // produced is simply late.
    if(frame->tick<next_host_tick_){error.clear();return true;}
    // An honest guest never runs more than its input delay (<= kMaxInputDelayTicks)
    // ahead of the host. Far-future ticks would fill the retained window and evict the
    // entry for next_host_tick_, which already holds the host's own input and is never
    // resent: the lockstep would stall for good.
    if(frame->tick>=next_host_tick_&&frame->tick-next_host_tick_>=InputBuffer::kRetainedTicks/2) {
        error="network input is too far ahead of the host";
        return false;
    }
    return host_inputs_.submit(*frame,error);
}

bool NetworkSession::receive_host_tick(const std::vector<std::uint8_t>& bytes,std::string& error) {
    if(role_!=SessionRole::Client) {
        error="host cannot receive authoritative ticks";
        return false;
    }
    const auto decoded=decode_tick(bytes);
    if(!decoded) {
        error="malformed authoritative tick packet";
        return false;
    }
    if(decoded->tick<next_take_tick_){error.clear();return true;} // a redundant copy of a consumed tick
    auto it=std::lower_bound(authoritative_.begin(),authoritative_.end(),decoded->tick,
        [](const InputPacket& packet,std::uint64_t tick){return packet.tick<tick;});
    if(it!=authoritative_.end()&&it->tick==decoded->tick) {
        if(same_tick(*it,*decoded)){error.clear();return true;}
        error="conflicting authoritative tick received";
        return false;
    }
    if(authoritative_.size()>=InputBuffer::kRetainedTicks) {
        error="authoritative tick queue is full";
        return false;
    }
    InputPacket packet=*decoded;
    for(unsigned player=0;player<kPlayers;++player)
        if(!(packet.active_players&(1u<<player)))packet.pads[player]={};
    if(it==authoritative_.end())active_players_=packet.active_players; // copies may arrive out of order
    authoritative_.insert(it,packet);
    error.clear();
    return true;
}

std::optional<InputPacket> NetworkSession::make_authoritative_tick(std::uint64_t tick,
                                                                  std::string& error,
                                                                  bool fill,std::uint16_t* filled) {
    if(filled)*filled=0;
    if(role_!=SessionRole::Host) {
        error="only the host can create authoritative ticks";
        return {};
    }
    if(tick!=next_host_tick_) {
        error=tick<next_host_tick_?"authoritative tick was already produced":
            "authoritative ticks must be produced in order";
        return {};
    }
    auto inputs=host_inputs_.take(tick);
    if(!inputs&&fill) {
        auto partial=host_inputs_.take_partial(tick);
        const auto missing=std::uint16_t(active_players_&~partial.active_players);
        for(unsigned player=0;player<kPlayers;++player)
            if(missing&(1u<<player)){partial.pads[player]=last_pads_[player];partial.pads[player].connected=true;}
        if(filled)*filled=missing;
        inputs=partial;
    }
    if(!inputs) {
        error="waiting for player input";
        return {};
    }
    InputPacket packet{tick,active_players_,inputs->pads};
    for(unsigned player=0;player<kPlayers;++player)
        if(!(active_players_&(1u<<player)))packet.pads[player]={};
    last_pads_=packet.pads;
    outbound_.push_back({encode_tick(packet),true});
    authoritative_.push_back(packet);
    if(authoritative_.size()>InputBuffer::kRetainedTicks)authoritative_.pop_front();
    ++next_host_tick_;
    error.clear();
    return packet;
}

std::optional<TickInputs> NetworkSession::take(std::uint64_t tick) {
    if(authoritative_.empty())return {};
    if(tick<authoritative_.front().tick||tick>authoritative_.back().tick)return {};
    auto it=std::lower_bound(authoritative_.begin(),authoritative_.end(),tick,
        [](const InputPacket& packet,std::uint64_t requested){return packet.tick<requested;});
    if(it==authoritative_.end()||it->tick!=tick)return {};
    TickInputs result{tick,it->pads,it->active_players};
    authoritative_.erase(authoritative_.begin(),it+1);
    if(role_==SessionRole::Client) {
        next_take_tick_=tick+1;
        while(!sent_local_.empty()&&sent_local_.front().tick<tick)sent_local_.pop_front();
        if(!sent_local_.empty()&&sent_local_.front().tick==tick) {
            if((result.active_players&(1u<<local_player_))&&!same_pad(sent_local_.front().pad,result.pads[local_player_]))++local_overrides_;
            sent_local_.pop_front();
        }
    }
    return result;
}

void NetworkSession::set_active_players(std::uint16_t mask) {
    if(!valid_player_mask(mask))throw std::invalid_argument("network active-player mask must fit four players");
    if(!(mask&(1u<<local_player_)))throw std::invalid_argument("network local player must remain active");
    active_players_=mask;
    host_inputs_.set_active_players(mask);
}

void NetworkSession::disconnect_player(unsigned player) {
    if(!player_bit(player))throw std::invalid_argument("network player must be 0..3");
    if(player==local_player_)throw std::invalid_argument("cannot disconnect the local player");
    set_active_players(std::uint16_t(active_players_&~std::uint16_t(1u<<player)));
}

std::vector<OutboundSessionPacket> NetworkSession::take_outbound_packets() {
    std::vector<OutboundSessionPacket> result;
    result.swap(outbound_);
    return result;
}

std::size_t NetworkSession::queued_authoritative_ticks() const {
    return authoritative_.size();
}

std::uint64_t NetworkSession::available_until() const {
    auto next=next_take_tick_;
    for(const auto& packet:authoritative_) {
        if(packet.tick!=next)break;
        ++next;
    }
    return next;
}

bool NetworkSession::waiting_for_host_inputs(std::uint64_t tick) const {
    return role_==SessionRole::Host&&!host_inputs_.ready(tick);
}

std::uint16_t NetworkSession::missing_players(std::uint64_t tick) const {
    if(role_!=SessionRole::Host)return 0;
    return std::uint16_t(active_players_&~host_inputs_.present(tick));
}

} // namespace gdl::net
