#include "netplay.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace gdl::net {
namespace {
constexpr std::size_t kPadWireSize=16;

void put16(std::vector<std::uint8_t>& out,std::uint16_t value) {
    out.push_back(std::uint8_t(value));
    out.push_back(std::uint8_t(value>>8));
}
void put32(std::vector<std::uint8_t>& out,std::uint32_t value) {
    put16(out,std::uint16_t(value));
    put16(out,std::uint16_t(value>>16));
}
void put64(std::vector<std::uint8_t>& out,std::uint64_t value) {
    put32(out,std::uint32_t(value));
    put32(out,std::uint32_t(value>>32));
}
bool get16(const std::vector<std::uint8_t>& in,std::size_t& at,std::uint16_t& value) {
    if(at>in.size()||in.size()-at<2)return false;
    value=std::uint16_t(in[at])|std::uint16_t(std::uint16_t(in[at+1])<<8);
    at+=2;
    return true;
}
bool get32(const std::vector<std::uint8_t>& in,std::size_t& at,std::uint32_t& value) {
    std::uint16_t lo,hi;
    if(!get16(in,at,lo)||!get16(in,at,hi))return false;
    value=std::uint32_t(lo)|(std::uint32_t(hi)<<16);
    return true;
}
bool get64(const std::vector<std::uint8_t>& in,std::size_t& at,std::uint64_t& value) {
    std::uint32_t lo,hi;
    if(!get32(in,at,lo)||!get32(in,at,hi))return false;
    value=std::uint64_t(lo)|(std::uint64_t(hi)<<32);
    return true;
}
void encode_pad(std::vector<std::uint8_t>& out,const PadState& pad) {
    put32(out,pad.buttons);
    put16(out,std::uint16_t(pad.x));
    put16(out,std::uint16_t(pad.y));
    put32(out,pad.digital_buttons);
    out.push_back(pad.connected?1:0);
    out.push_back(pad.flags);   // 0 unless a player turned a per-player choice on (input_state.h)
    put16(out,pad.eye_heading);
}
bool decode_pad(const std::vector<std::uint8_t>& in,std::size_t& at,PadState& pad) {
    if(at>in.size()||in.size()-at<kPadWireSize)return false;
    std::uint32_t buttons,digital;
    std::uint16_t x,y;
    if(!get32(in,at,buttons)||!get16(in,at,x)||!get16(in,at,y)||!get32(in,at,digital))return false;
    const auto connected=in[at++];
    const auto flags=in[at++];
    // The upper flag bits are an AI companion's hero pick, and companions never play in a party: no peer may send one.
    if(connected>1||(flags&kCompanionMask)||!get16(in,at,pad.eye_heading))return false;
    pad.buttons=buttons;pad.x=std::int16_t(x);pad.y=std::int16_t(y);
    pad.digital_buttons=digital;pad.connected=connected!=0;pad.flags=flags;
    return true;
}
bool valid_pad_player(unsigned player) {
    return player<kPlayers;
}
}

std::uint64_t tick_for_cycle(std::uint64_t cycle) noexcept {
    const auto whole=cycle/kCpuCyclesPerSecond;
    const auto remainder=cycle%kCpuCyclesPerSecond;
    return whole*kTicksPerSecond+remainder*kTicksPerSecond/kCpuCyclesPerSecond;
}

std::vector<std::uint8_t> encode_input(const PlayerInputFrame& frame) {
    if(!valid_pad_player(frame.player))throw std::invalid_argument("netplay player must be 0..3");
    std::vector<std::uint8_t> packet{'G','D','L','I',1,0,0,0};
    put64(packet,frame.tick);
    packet.push_back(std::uint8_t(frame.player));
    packet.push_back(0);packet.push_back(0);packet.push_back(0);
    encode_pad(packet,frame.pad);
    return packet;
}

std::optional<PlayerInputFrame> decode_input(const std::vector<std::uint8_t>& packet) {
    if(packet.size()!=36||packet[0]!='G'||packet[1]!='D'||packet[2]!='L'||packet[3]!='I'||packet[4]!=1||
       packet[5]||packet[6]||packet[7])return {};
    std::size_t at=8;
    PlayerInputFrame frame;
    if(!get64(packet,at,frame.tick)||at>=packet.size())return {};
    frame.player=packet[at++];
    if(packet[at++]||packet[at++]||packet[at++]||!valid_pad_player(frame.player)||
       !decode_pad(packet,at,frame.pad)||at!=packet.size())return {};
    return frame;
}

InputBuffer::InputBuffer(std::uint16_t active_players):active_players_(active_players) {
    if(active_players_&~0x000fu)throw std::invalid_argument("netplay active-player mask must fit four players");
}
void InputBuffer::set_active_players(std::uint16_t mask) {
    if(mask&~0x000fu)throw std::invalid_argument("netplay active-player mask must fit four players");
    // Delayed inputs belong to the departing controller. A replacement
    // can occupy the same slot before those ticks reach the simulation.
    const auto removed=std::uint16_t(active_players_&~mask);
    if(removed)for(auto& entry:ticks_) {
        entry.present&=mask;
        for(unsigned p=0;p<kPlayers;++p)
            if(removed&(1u<<p))entry.pads[p]={};
    }
    active_players_=mask;
}
InputBuffer::Entry* InputBuffer::find(std::uint64_t tick) {
    auto it=std::lower_bound(ticks_.begin(),ticks_.end(),tick,[](const Entry& a,std::uint64_t b){return a.tick<b;});
    return it!=ticks_.end()&&it->tick==tick?&*it:nullptr;
}
const InputBuffer::Entry* InputBuffer::find(std::uint64_t tick) const {
    auto it=std::lower_bound(ticks_.begin(),ticks_.end(),tick,[](const Entry& a,std::uint64_t b){return a.tick<b;});
    return it!=ticks_.end()&&it->tick==tick?&*it:nullptr;
}
bool InputBuffer::submit(const PlayerInputFrame& frame,std::string& error) {
    if(!valid_pad_player(frame.player)||!(active_players_&(1u<<frame.player))) {
        error="input arrived for an inactive player";return false;
    }
    auto it=std::lower_bound(ticks_.begin(),ticks_.end(),frame.tick,[](const Entry& a,std::uint64_t b){return a.tick<b;});
    if(it==ticks_.end()||it->tick!=frame.tick) {
        if(ticks_.size()>=kRetainedTicks) {
            // pop_front invalidates an iterator to the front entry (the insertion
            // point of a tick older than everything retained): search again.
            ticks_.pop_front();
            it=std::lower_bound(ticks_.begin(),ticks_.end(),frame.tick,[](const Entry& a,std::uint64_t b){return a.tick<b;});
        }
        it=ticks_.insert(it,Entry{frame.tick});
    }
    if(it->present&(1u<<frame.player)) {
        const bool same=it->pads[frame.player].buttons==frame.pad.buttons&&
            it->pads[frame.player].x==frame.pad.x&&it->pads[frame.player].y==frame.pad.y&&
            it->pads[frame.player].digital_buttons==frame.pad.digital_buttons&&
            it->pads[frame.player].connected==frame.pad.connected&&
            it->pads[frame.player].flags==frame.pad.flags&&
            it->pads[frame.player].eye_heading==frame.pad.eye_heading;
        if(same)error.clear();
        else error="conflicting input for player "+std::to_string(frame.player+1)+" at tick "+std::to_string(frame.tick);
        return same;
    }
    it->pads[frame.player]=frame.pad;
    it->present|=std::uint16_t(1u<<frame.player);
    error.clear();
    return true;
}
bool InputBuffer::ready(std::uint64_t tick) const {
    const auto* entry=find(tick);
    return entry&&((entry->present&active_players_)==active_players_);
}
std::uint16_t InputBuffer::present(std::uint64_t tick) const {
    const auto* entry=find(tick);
    return entry?entry->present:0;
}
std::optional<TickInputs> InputBuffer::take(std::uint64_t tick) {
    auto it=std::lower_bound(ticks_.begin(),ticks_.end(),tick,[](const Entry& a,std::uint64_t b){return a.tick<b;});
    if(it==ticks_.end()||it->tick!=tick||(it->present&active_players_)!=active_players_)return {};
    TickInputs result{tick,it->pads};
    ticks_.erase(ticks_.begin(),it+1);
    return result;
}
TickInputs InputBuffer::take_partial(std::uint64_t tick) {
    TickInputs result{tick};
    auto it=std::lower_bound(ticks_.begin(),ticks_.end(),tick,[](const Entry& a,std::uint64_t b){return a.tick<b;});
    if(it!=ticks_.end()&&it->tick==tick){result.pads=it->pads;result.active_players=it->present;++it;}
    ticks_.erase(ticks_.begin(),it);
    return result;
}
void InputBuffer::expire_before(std::uint64_t tick) {
    ticks_.erase(std::remove_if(ticks_.begin(),ticks_.end(),[tick](const Entry& e){return e.tick<tick;}),ticks_.end());
}

std::vector<std::uint8_t> encode_tick(const InputPacket& packet) {
    if(packet.active_players&~0x000fu)throw std::invalid_argument("netplay active-player mask must fit four players");
    std::vector<std::uint8_t> result{'G','D','L','T',1,0};
    put16(result,packet.active_players);
    put64(result,packet.tick);
    for(const auto& pad:packet.pads)encode_pad(result,pad);
    return result;
}
std::optional<InputPacket> decode_tick(const std::vector<std::uint8_t>& packet) {
    constexpr std::size_t size=16+kPlayers*kPadWireSize;
    if(packet.size()!=size||packet[0]!='G'||packet[1]!='D'||packet[2]!='L'||packet[3]!='T'||
       packet[4]!=1||packet[5])return {};
    InputPacket result;
    std::size_t at=6;
    if(!get16(packet,at,result.active_players)||(result.active_players&~0x000fu)||
       !get64(packet,at,result.tick))return {};
    for(auto& pad:result.pads)if(!decode_pad(packet,at,pad))return {};
    if(at!=packet.size())return {};
    return result;
}

std::uint64_t hash_inputs(const TickInputs& inputs) noexcept {
    std::uint64_t hash=14695981039346656037ull;
    const auto add=[&](const std::uint64_t value){
        for(unsigned bit=0;bit<64;bit+=8){hash^=std::uint8_t(value>>bit);hash*=1099511628211ull;}
    };
    add(inputs.tick);
    for(const auto& pad:inputs.pads) {
        add(pad.buttons);add(std::uint16_t(pad.x));add(std::uint16_t(pad.y));
        add(pad.digital_buttons);add(pad.connected);
        if(pad.eye_heading)add(0x10000u|pad.eye_heading);
        if(pad.flags)add(0x100u|pad.flags);   // flags 0 keeps the hash of the original protocol
    }
    return hash;
}

} // namespace gdl::net
