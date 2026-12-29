#include "lan_multiplayer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <random>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib,"ws2_32.lib")
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
constexpr int SOCKET_ERROR = -1;
#define WSAEWOULDBLOCK EWOULDBLOCK
#define WSAECONNRESET ECONNRESET
#define WSAGetLastError() errno
#define closesocket ::close
#endif

namespace gdl::net {
namespace {
// 2: in-session state samples ("GDLH" in the input channel), deterministic online stick vector, arcade screen rules online.
// 3: no AI companions in a party (companion hero bits refused, checkpoint trailer byte 7 = AI heroes still leaving);
//    join challenge (JoinChallenge, the cookie at the end of a JoinRequest), the same release.
constexpr std::uint8_t kProtocolVersion=3;
constexpr std::uint32_t kMagic=0x344c4447; // GDL4 in little endian
constexpr std::size_t kDatagramHeader=20;
constexpr std::size_t kMaxPayload=60*1024;

void put8(std::vector<std::uint8_t>& out,std::uint8_t value) {
    out.push_back(value);
}
void put16(std::vector<std::uint8_t>& out,std::uint16_t value) {
    put8(out,std::uint8_t(value));put8(out,std::uint8_t(value>>8));
}
void put32(std::vector<std::uint8_t>& out,std::uint32_t value) {
    for(unsigned shift=0;shift<32;shift+=8)put8(out,std::uint8_t(value>>shift));
}
void put_string(std::vector<std::uint8_t>& out,const std::string& value) {
    put16(out,std::uint16_t(std::min<std::size_t>(value.size(),std::numeric_limits<std::uint16_t>::max())));
    out.insert(out.end(),value.begin(),value.begin()+std::min<std::size_t>(
        value.size(),std::numeric_limits<std::uint16_t>::max()));
}

class Reader {
public:
    explicit Reader(const std::vector<std::uint8_t>& value):value_(value){}
    bool take8(std::uint8_t& value) {
        if(offset_==value_.size())return false;
        value=value_[offset_++];return true;
    }
    bool take16(std::uint16_t& value) {
        std::uint8_t a=0,b=0;if(!take8(a)||!take8(b))return false;
        value=std::uint16_t(std::uint16_t(a)|std::uint16_t(b)<<8);return true;
    }
    bool take32(std::uint32_t& value) {
        std::uint16_t a=0,b=0;if(!take16(a)||!take16(b))return false;
        value=std::uint32_t(a)|std::uint32_t(b)<<16;return true;
    }
    bool take_string(std::string& value) {
        std::uint16_t size=0;if(!take16(size)||offset_+size>value_.size())return false;
        value.assign(reinterpret_cast<const char*>(value_.data()+offset_),size);
        offset_+=size;return true;
    }
    bool empty() const {return offset_==value_.size();}
private:
    const std::vector<std::uint8_t>& value_;
    std::size_t offset_=0;
};

std::uint32_t checksum(const std::vector<std::uint8_t>& bytes,std::size_t begin=0) {
    std::uint32_t result=2166136261u;
    for(std::size_t index=begin;index<bytes.size();++index) {
        result^=bytes[index];result*=16777619u;
    }
    return result;
}

std::uint64_t hash64(const std::string& value) {
    std::uint64_t result=1469598103934665603ULL;
    for(unsigned char byte:value){result^=byte;result*=1099511628211ULL;}
    return result;
}

std::string hex64(std::uint64_t value) {
    constexpr char digits[]="0123456789abcdef";
    std::string result(16,'0');
    for(unsigned index=0;index<16;++index) {
        result[15-index]=digits[value&15u];value>>=4;
    }
    return result;
}

std::string trim_player_name(std::string value) {
    const auto end=value.find_last_not_of(" \t\r\n");
    if(end==std::string::npos)return {};
    const auto begin=value.find_first_not_of(" \t\r\n");
    return value.substr(begin,end-begin+1);
}

bool known_kind(std::uint8_t value) {return value<=std::uint8_t(LanDatagramKind::JoinChallenge);}
}

std::vector<std::uint8_t> encode_lan_datagram(const LanDatagram& packet) {
    if(packet.payload.size()>kMaxPayload)
        return {};
    std::vector<std::uint8_t> result;
    result.reserve(kDatagramHeader+packet.payload.size());
    put32(result,kMagic);put8(result,kProtocolVersion);
    put8(result,std::uint8_t(packet.kind));put8(result,packet.reliable?1:0);put8(result,0);
    put32(result,packet.sequence);put32(result,std::uint32_t(packet.payload.size()));
    put32(result,checksum(packet.payload));
    result.insert(result.end(),packet.payload.begin(),packet.payload.end());
    return result;
}

std::optional<LanDatagram> decode_lan_datagram(const std::vector<std::uint8_t>& bytes) {
    if(bytes.size()<kDatagramHeader||bytes.size()>kDatagramHeader+kMaxPayload)return {};
    std::uint32_t magic=0,length=0,expected=0;
    std::uint8_t version=0,kind=0,flags=0,reserved=0;
    Reader header(bytes);
    if(!header.take32(magic)||!header.take8(version)||!header.take8(kind)||!header.take8(flags)||
       !header.take8(reserved))return {};
    LanDatagram result;
    if(!header.take32(result.sequence)||!header.take32(length))return {};
    if(!header.take32(expected))return {};
    if(magic!=kMagic||version!=kProtocolVersion||reserved!=0||flags>1||!known_kind(kind)||
       length!=bytes.size()-kDatagramHeader)return {};
    result.kind=static_cast<LanDatagramKind>(kind);
    result.reliable=flags!=0;
    result.payload.assign(bytes.begin()+kDatagramHeader,bytes.end());
    if(checksum(result.payload)!=expected)return {};
    return result;
}

bool valid_lan_player(unsigned player) noexcept {return player<kLanMaxPlayers;}

std::optional<unsigned> first_free_lan_player(std::uint16_t occupied_players) noexcept {
    if((occupied_players&~0x000fu)!=0)return {};
    for(unsigned player=0;player<kLanMaxPlayers;++player)
        if(!(occupied_players&(1u<<player)))return player;
    return {};
}

std::string lan_peer_id(const std::string& room_id,unsigned player) {
    if(!valid_lan_player(player))return {};
    return room_id+"#"+std::to_string(player);
}

std::string lan_local_address() {
    // A connected UDP socket picks the interface the system routes through; nothing is sent.
#ifdef _WIN32
    WSADATA wsa{};
    if(WSAStartup(MAKEWORD(2,2),&wsa)!=0)return {};
#endif
    std::string result;
    const SOCKET probe=::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if(probe!=INVALID_SOCKET) {
        sockaddr_in remote{};
        remote.sin_family=AF_INET;remote.sin_port=htons(53);
        inet_pton(AF_INET,"192.0.2.1",&remote.sin_addr); // TEST-NET-1: routable, never contacted
        if(::connect(probe,reinterpret_cast<const sockaddr*>(&remote),sizeof(remote))==0) {
            sockaddr_in local{};
#ifdef _WIN32
            int length=sizeof(local);
#else
            socklen_t length=sizeof(local);
#endif
            if(::getsockname(probe,reinterpret_cast<sockaddr*>(&local),&length)==0&&local.sin_addr.s_addr!=0) {
                char text[INET_ADDRSTRLEN]{};
                if(inet_ntop(AF_INET,&local.sin_addr,text,sizeof(text)))result=text;
            }
        }
        closesocket(probe);
    }
#ifdef _WIN32
    WSACleanup();
#endif
    return result;
}

namespace {
std::string address_of(const sockaddr_in& address) {
    char text[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET,&address.sin_addr,text,sizeof(text));
    return text;
}

LanEndpoint endpoint_of(const sockaddr_in& address) {
    return {address_of(address),ntohs(address.sin_port)};
}

std::string endpoint_key(const sockaddr_in& address) {
    return address_of(address)+":"+std::to_string(ntohs(address.sin_port));
}

std::optional<sockaddr_in> resolve_endpoint(const LanEndpoint& endpoint) {
    addrinfo hints{};
    hints.ai_family=AF_INET;hints.ai_socktype=SOCK_DGRAM;hints.ai_protocol=IPPROTO_UDP;
    addrinfo* result=nullptr;
    const std::string port=std::to_string(endpoint.port);
    if(getaddrinfo(endpoint.address.c_str(),port.c_str(),&hints,&result)!=0||!result)return {};
    sockaddr_in address{};
    // Copy exactly one sockaddr_in: ai_addrlen may exceed it, and copying ai_addrlen bytes
    // would overrun the stack object.
    const bool usable=result->ai_family==AF_INET&&result->ai_addr&&result->ai_addrlen>=sizeof(address);
    if(usable)std::memcpy(&address,result->ai_addr,sizeof(address));
    freeaddrinfo(result);
    if(!usable)return {};
    return address;
}

bool split_endpoint(std::string text,LanEndpoint& endpoint) {
    while(!text.empty()&&(text.front()==' '||text.front()=='\t'))text.erase(text.begin());
    while(!text.empty()&&(text.back()==' '||text.back()=='\t'))text.pop_back();
    if(text.empty())return false;
    endpoint.port=kLanDefaultPort;
    const auto colon=text.rfind(':');
    if(colon!=std::string::npos) {
        endpoint.address=text.substr(0,colon);
        const auto port_text=text.substr(colon+1);
        if(port_text.empty()||!std::all_of(port_text.begin(),port_text.end(),[](unsigned char c){return c>='0'&&c<='9';}))return false;
        try {
            std::size_t pos=0;
            const auto port=std::stoul(port_text,&pos);
            if(pos!=port_text.size()||port>std::numeric_limits<std::uint16_t>::max())return false;
            endpoint.port=std::uint16_t(port);
        } catch(...) {return false;}
    } else endpoint.address=text;
    return !endpoint.address.empty()&&endpoint.port!=0&&static_cast<bool>(resolve_endpoint(endpoint));
}

std::string winsock_error(const char* prefix) {
    return std::string(prefix)+" (socket error "+std::to_string(WSAGetLastError())+")";
}

struct PendingReliable {
    std::vector<std::uint8_t> bytes;
    sockaddr_in endpoint{};
    std::uint64_t next_retry_ms=0,expire_ms=0,sent_ms=0;
    std::uint32_t sequence=0;
    bool retransmitted=false;
    unsigned retries=0;
};

// Handshake packets give up quickly; game data must survive any outage shorter than
// the heartbeat timeout, after which the peer is removed and its queue purged. Dropping
// an input packet earlier stalls the lockstep timeline for good.
constexpr std::uint64_t kHandshakeExpireMs=2500,kUserDataExpireMs=15000;
constexpr std::uint64_t kMinRetryMs=30,kMaxRetryMs=250;
constexpr std::size_t kSeenReliable=4096;
// Bulk data (checkpoint chunks) congestion window, in datagrams: start, floor, slow-start end, ceiling.
constexpr double kWindowStart=32,kWindowFloor=16,kWindowSlowStart=128,kWindowMax=4096;
// Join challenge buckets (a cookie stays good for one to two of them); a removed member's address is refused for
// a while (a client that joins, takes the party's checkpoint and goes silent again must not freeze it every time).
constexpr std::uint64_t kCookieBucketMs=10000,kRejoinHoldMs=10000,kJoinRetryMs=1000;
// A Leave is repeated a few times after the room is gone: one lost datagram must not leave the peer waiting for
// its timeout.
constexpr unsigned kFarewellRepeats=4;constexpr std::uint64_t kFarewellGapMs=80;
// Socket buffers: a checkpoint burst must not overflow the system default (64 KB on Windows).
constexpr int kSocketBufferBytes=4*1024*1024;

struct Peer {
    unsigned player=0;
    std::string name,id;
    sockaddr_in endpoint{};
    std::uint64_t last_seen_ms=0;
};

struct FoundRoom {
    LanRoom room;
    std::uint64_t last_seen_ms=0;
};

struct Farewell {
    sockaddr_in endpoint{};
    unsigned left=0;
    std::uint64_t next_ms=0;
};
}

struct LanMultiplayer::Impl {
    SOCKET socket=INVALID_SOCKET;
    bool opened=false,wsa_started=false,host_role=false,joined=false,pending_join=false,started_=false,searching=false;
    std::string player_name,build_id,current_room,status;
    // Random start: the host dedups reliable datagrams by endpoint and sequence, so a player
    // who restarts the game on the same address and port (always 47891 for players) would
    // otherwise reuse sequences the host has already seen and have every reliable packet,
    // the JoinRequest first, dropped as a duplicate: they could not drop back in.
    std::uint32_t next_sequence=initial_sequence();
    static std::uint32_t initial_sequence() {
        std::random_device device;
        const auto value=std::uint32_t(device())^std::uint32_t(std::chrono::steady_clock::now().time_since_epoch().count());
        return value?value:1u;
    }
    std::uint64_t next_search_ms=0,next_heartbeat_ms=0,last_host_seen_ms=0,last_now_ms=0;
    std::uint64_t join_deadline_ms=0;          // guest: a join that got no answer by then is given up
    mutable std::uint32_t roster_version=0;    // host: stamps every roster sent, so an old copy never replaces a newer one
    std::uint32_t roster_seen=0;               // guest: newest roster installed
    sockaddr_in host_endpoint{};
    std::uint16_t occupied_players=0;
    std::uint16_t reserved_players=0;      // host: local guests' seats (set_reserved_players)
    unsigned player_slot=0;
    std::map<unsigned,Peer> peers;
    std::map<std::string,FoundRoom> found;
    std::vector<LanRoom> public_rooms;
    std::vector<LanMember> roster;
    std::vector<LanPacket> packets;
    std::deque<PendingReliable> pending_reliable;
    std::deque<std::string> seen_reliable;
    std::unordered_set<std::string> seen_reliable_set;
    std::unordered_map<std::string,double> srtt_ms; // per endpoint, from acknowledged first sends
    // Bulk data congestion window per endpoint: slow start to kWindowSlowStart, then about one datagram more per
    // window of clean acknowledgements; a datagram that has to be sent again halves it (once per retry interval).
    struct Window {double packets=kWindowStart;std::uint64_t cut_ms=0,heard_ms=0;};   // heard: the last acknowledgement
    std::unordered_map<std::string,Window> windows;
    std::unordered_map<std::string,std::size_t> in_flight;   // reliable datagrams not acknowledged yet, per endpoint
    void settled(const PendingReliable& item) {
        const auto found=in_flight.find(endpoint_key(item.endpoint));
        if(found!=in_flight.end()&&(found->second<=1||!--found->second))in_flight.erase(found);
    }
    std::vector<Farewell> farewells;
    void cancel_farewells(const sockaddr_in& endpoint) {
        const auto key=endpoint_key(endpoint);
        farewells.erase(std::remove_if(farewells.begin(),farewells.end(),[&](const Farewell& f){return endpoint_key(f.endpoint)==key;}),farewells.end());
    }
    void say_farewell(const sockaddr_in& endpoint,std::uint64_t now_ms) {
        for(int k=0;k<2;++k)send_datagram(endpoint,LanDatagramKind::Leave);
        cancel_farewells(endpoint);farewells.push_back({endpoint,kFarewellRepeats,now_ms+kFarewellGapMs});
    }
    void service_farewells(std::uint64_t now_ms) {
        for(auto it=farewells.begin();it!=farewells.end();) {
            if(now_ms>=it->next_ms){send_datagram(it->endpoint,LanDatagramKind::Leave);it->next_ms=now_ms+kFarewellGapMs;--it->left;}
            if(!it->left)it=farewells.erase(it);else ++it;
        }
    }
    // Join challenge: a stateless cookie only the address that asked can echo (spoofed join floods take no seats).
    const std::uint64_t cookie_secret=[]{std::random_device d;return (std::uint64_t(d())<<32)^d()^std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());}();
    std::uint64_t cookie(const sockaddr_in& endpoint,std::uint64_t bucket) const {
        return hash64(hex64(cookie_secret)+"\n"+endpoint_key(endpoint)+"\n"+std::to_string(bucket))|1u;
    }
    std::uint64_t join_cookie=0,join_sent_ms=0;          // guest: the host's cookie, when the request last went out
    std::unordered_map<std::string,std::uint64_t> refused_until;   // host: removed members' endpoints, held off
    std::uint16_t bind_port=kLanDefaultPort;
    // Retransmit after about two round trips (Karn: only first sends are sampled).
    std::uint64_t retry_delay(const sockaddr_in& endpoint) const {
        const auto sample=srtt_ms.find(endpoint_key(endpoint));
        if(sample==srtt_ms.end())return kMaxRetryMs;
        return std::clamp<std::uint64_t>(std::uint64_t(sample->second*2+10),kMinRetryMs,kMaxRetryMs);
    }
    void purge_endpoint(const sockaddr_in& endpoint) {
        const auto key=endpoint_key(endpoint);
        pending_reliable.erase(std::remove_if(pending_reliable.begin(),pending_reliable.end(),
            [&](const PendingReliable& item){return endpoint_key(item.endpoint)==key;}),pending_reliable.end());
        srtt_ms.erase(key);windows.erase(key);in_flight.erase(key);
    }

    ~Impl(){close_socket();}
    void close_socket() {
        if(socket!=INVALID_SOCKET){closesocket(socket);socket=INVALID_SOCKET;}
#ifdef _WIN32
        if(wsa_started){WSACleanup();wsa_started=false;}
#endif
        opened=false;
    }
    void set_status(std::string value){status=std::move(value);}
    std::uint64_t room_nonce=0;
    std::string make_room_id() {
        char hostname[256]{};
        gethostname(hostname,sizeof(hostname));
        return hex64(hash64(std::string(hostname)+"\n"+player_name+"\n"+build_id+"\n"+hex64(cookie_secret)+"\n"+std::to_string(++room_nonce)));
    }
    bool send_raw(const sockaddr_in& destination,const std::vector<std::uint8_t>& bytes) {
        if(socket==INVALID_SOCKET||bytes.empty())return false;
        return sendto(socket,reinterpret_cast<const char*>(bytes.data()),int(bytes.size()),0,
                      reinterpret_cast<const sockaddr*>(&destination),sizeof(destination))==int(bytes.size());
    }
    std::uint32_t sequence(){auto value=next_sequence++;if(next_sequence==0)next_sequence=1;return value;}
    bool send_datagram(const sockaddr_in& destination,LanDatagramKind kind,
                       std::vector<std::uint8_t> payload={},bool reliable=false,std::uint64_t now_ms=0) {
        LanDatagram packet{kind,sequence(),reliable,std::move(payload)};
        const auto bytes=encode_lan_datagram(packet);
        if(bytes.empty())return false;
        // A reliable datagram whose first send failed is still queued: the retransmit timer delivers it. Reporting
        // failure made callers repeat a whole broadcast, queueing a second copy for every peer that had got it.
        if(!send_raw(destination,bytes)&&!reliable)return false;
        if(reliable) {
            pending_reliable.push_back({bytes,destination,now_ms+retry_delay(destination),
                now_ms+(kind==LanDatagramKind::UserData?kUserDataExpireMs:kHandshakeExpireMs),now_ms,packet.sequence});
            ++in_flight[endpoint_key(destination)];
        }
        return true;
    }
    void acknowledge(const sockaddr_in& endpoint,std::uint32_t acknowledged,std::uint64_t now_ms) {
        std::vector<std::uint8_t> payload;put32(payload,acknowledged);
        send_datagram(endpoint,LanDatagramKind::Ack,std::move(payload),false,now_ms);
    }
    void refresh_public_rooms(std::uint64_t now_ms) {
        for(auto it=found.begin();it!=found.end();) {
            if(now_ms>it->second.last_seen_ms+6000)it=found.erase(it);
            else ++it;
        }
        public_rooms.clear();
        for(const auto& [id,found_room]:found)
            public_rooms.push_back(found_room.room);
        std::sort(public_rooms.begin(),public_rooms.end(),[](const LanRoom& a,const LanRoom& b){
            return a.id<b.id;
        });
    }
    void rebuild_roster() {
        roster.clear();
        if(!joined)return;
        for(const auto& [slot,peer]:peers)
            roster.push_back({peer.id,peer.name,slot,slot==player_slot,slot==0});
        std::sort(roster.begin(),roster.end(),[](const LanMember& a,const LanMember& b){
            return a.player<b.player;
        });
    }
    std::vector<std::uint8_t> roster_payload() const {
        std::vector<std::uint8_t> payload;put_string(payload,current_room);put8(payload,std::uint8_t(peers.size()));
        for(const auto& [slot,peer]:peers) {
            put8(payload,std::uint8_t(slot));put_string(payload,peer.name);
            put_string(payload,address_of(peer.endpoint));put16(payload,ntohs(peer.endpoint.sin_port));
        }
        put32(payload,++roster_version);
        return payload;
    }
    bool install_roster(const std::vector<std::uint8_t>& payload) {
        Reader reader(payload);
        std::string room;std::uint8_t count=0;
        if(!reader.take_string(room)||room!=current_room||!reader.take8(count)||count==0||count>4)return false;
        std::map<unsigned,Peer> result;
        std::uint16_t occupied=0;
        for(std::uint8_t index=0;index<count;++index) {
            std::uint8_t slot=0;std::string name,address;std::uint16_t port=0;
            if(!reader.take8(slot)||slot>3||!reader.take_string(name)||!reader.take_string(address)||
               !reader.take16(port)||(occupied&(1u<<slot)))return false;
            if(name.size()>63)name.resize(63);
            for(auto& c:name)if(static_cast<unsigned char>(c)<32)c=' ';
            occupied|=std::uint16_t(1u<<slot);
            sockaddr_in peer_endpoint{};
            peer_endpoint.sin_family=AF_INET;
            // The address is peer-supplied text: numeric IPv4 only, never a (blocking) DNS lookup.
            in_addr numeric{};
            if(inet_pton(AF_INET,address.c_str(),&numeric)==1){peer_endpoint.sin_addr=numeric;peer_endpoint.sin_port=htons(port);}
            result.emplace(slot,Peer{slot,std::move(name),lan_peer_id(room,slot),peer_endpoint,0});
        }
        std::uint32_t version=0;
        if(!reader.take32(version)||!reader.empty()||!result.count(player_slot))return false;
        if(version<roster_seen)return true;   // a late retransmit of an older roster
        roster_seen=version;
        for(auto& [slot,peer]:result) {
            if(slot==0&&!host_role)peer.endpoint=host_endpoint;
            else if(peer.endpoint.sin_addr.s_addr==0) {
                auto old=peers.find(slot);
                if(old!=peers.end())peer.endpoint=old->second.endpoint;
            }
        }
        peers=std::move(result);occupied_players=occupied;rebuild_roster();return true;
    }
    void broadcast_roster(std::uint64_t now_ms) {
        const auto payload=roster_payload();
        for(const auto& [slot,peer]:peers)if(slot!=0)
            send_datagram(peer.endpoint,LanDatagramKind::Roster,payload,true,now_ms);
    }
    const Peer* find_peer(const std::string& id) const {
        for(const auto& [slot,peer]:peers)if(peer.id==id)return &peer;
        return nullptr;
    }
    bool send_user(const std::string& peer_id,const std::vector<std::uint8_t>& payload,
                   bool reliable,std::uint64_t now_ms) {
        if(!joined)return false;
        const Peer* peer=find_peer(peer_id);
        return peer&&send_datagram(peer->endpoint,LanDatagramKind::UserData,payload,reliable,now_ms);
    }
    void reset_room() {
        current_room.clear();joined=false;pending_join=false;host_role=false;started_=false;join_deadline_ms=0;roster_seen=0;
        occupied_players=0;reserved_players=0;player_slot=0;peers.clear();roster.clear();pending_reliable.clear();
        seen_reliable.clear();seen_reliable_set.clear();srtt_ms.clear();windows.clear();in_flight.clear();
        join_cookie=join_sent_ms=0;refused_until.clear();
        std::memset(&host_endpoint,0,sizeof(host_endpoint));
    }
    void reject_join(const sockaddr_in& endpoint,const std::string& reason,std::uint64_t now_ms,bool reliable=true) {
        std::vector<std::uint8_t> payload;put_string(payload,reason);
        send_datagram(endpoint,LanDatagramKind::JoinReject,std::move(payload),reliable,now_ms);
    }
    void handle_query(const sockaddr_in& endpoint,const std::vector<std::uint8_t>& query,std::uint64_t now_ms) {
        // Running games stay discoverable: new players drop in through a checkpoint.
        if(!host_role||!joined)return;
        std::vector<std::uint8_t> payload;
        put_string(payload,current_room);put_string(payload,player_name);put_string(payload,build_id);
        put8(payload,std::uint8_t(std::min<std::size_t>(kLanMaxPlayers,peers.size()+std::size_t(__builtin_popcount(reserved_players)))));put8(payload,std::uint8_t(kLanMaxPlayers));
        put8(payload,started_?1:0);
        // Echo the searcher's stamp so it can show this room's round trip (older searchers send none).
        Reader stamp_reader(query);std::uint32_t stamp=0;
        if(stamp_reader.take32(stamp)&&stamp_reader.empty())put32(payload,stamp);
        send_datagram(endpoint,LanDatagramKind::DiscoveryReply,std::move(payload),false,now_ms);
    }
    void handle_discovery_reply(const sockaddr_in& endpoint,const std::vector<std::uint8_t>& payload,
                                std::uint64_t now_ms) {
        Reader reader(payload);std::string id,name,build;std::uint8_t count=0,max_members=0,started=0;
        if(!reader.take_string(id)||!reader.take_string(name)||!reader.take_string(build)||
           !reader.take8(count)||!reader.take8(max_members)||id.empty()||
           max_members!=kLanMaxPlayers||count>max_members)return;
        std::uint32_t stamp=0;bool stamped=false;
        if(!reader.empty()) {
            if(!reader.take8(started)||started>1)return;
            if(!reader.empty()){if(!reader.take32(stamp)||!reader.empty())return;stamped=true;}
        }
        // Untrusted LAN input: a real room id is 16 hex digits and its name a player name (1..63 bytes); a flood of
        // made-up rooms must not grow the list without bound (stale ones expire first).
        if(id.size()>64||name.size()>63)return;
        for(auto& c:name)if(static_cast<unsigned char>(c)<32)c=' ';
        if(found.find(id)==found.end()&&found.size()>=64) {
            refresh_public_rooms(now_ms);
            if(found.size()>=64)return;
        }
        FoundRoom value{{id,name.empty()?id:name,endpoint_of(endpoint),count,max_members,build==build_id,started!=0},now_ms};
        const auto previous=found.find(id);
        const int last_ping=previous==found.end()?-1:previous->second.room.ping_ms;
        if(stamped) {
            const std::uint32_t rtt=std::uint32_t(now_ms)-stamp;
            if(rtt<10000u)value.room.ping_ms=last_ping<0?int(rtt):(last_ping*3+int(rtt)+2)/4;
            else value.room.ping_ms=last_ping;
        } else value.room.ping_ms=last_ping;
        found[id]=std::move(value);
        refresh_public_rooms(now_ms);
        set_status("LAN rooms found");
    }
    void handle_join(const sockaddr_in& endpoint,const std::vector<std::uint8_t>& payload,
                     std::uint64_t now_ms) {
        if(!host_role||!joined){reject_join(endpoint,"Room is not accepting players",now_ms,false);return;}
        Reader reader(payload);std::string requested_room,build,name;
        std::uint32_t cookie_low=0,cookie_high=0;
        if(!reader.take_string(requested_room)||!reader.take_string(build)||!reader.take_string(name)||
           (!reader.empty()&&(!reader.take32(cookie_low)||!reader.take32(cookie_high)))||
           !reader.empty()||(!requested_room.empty()&&requested_room!=current_room)) {
            reject_join(endpoint,"Invalid join request",now_ms,false);return;
        }
        if(build!=build_id){reject_join(endpoint,"Build version does not match",now_ms,false);return;}
        const bool seated=peer_at_endpoint(endpoint)!=nullptr;
        if(!seated) {
            // A new address must first show it receives there: answer with a cookie it has to echo.
            const std::uint64_t echoed=std::uint64_t(cookie_low)|std::uint64_t(cookie_high)<<32,bucket=now_ms/kCookieBucketMs;
            if(!echoed||(echoed!=cookie(endpoint,bucket)&&(!bucket||echoed!=cookie(endpoint,bucket-1)))) {
                std::vector<std::uint8_t> challenge;const auto value=cookie(endpoint,bucket);
                put32(challenge,std::uint32_t(value));put32(challenge,std::uint32_t(value>>32));
                send_datagram(endpoint,LanDatagramKind::JoinChallenge,std::move(challenge),false,now_ms);
                return;
            }
            for(auto it=refused_until.begin();it!=refused_until.end();)it=now_ms>=it->second?refused_until.erase(it):std::next(it);
            if(refused_until.count(endpoint_key(endpoint))) {
                reject_join(endpoint,"Removed from this room a moment ago - try again in a few seconds",now_ms);return;
            }
        }
        cancel_farewells(endpoint);
        for(auto& [slot,peer]:peers)
            if(endpoint_key(peer.endpoint)==endpoint_key(endpoint)) {
                peer.last_seen_ms=now_ms;
                name=trim_player_name(std::move(name));
                if(!name.empty()&&name.size()<=63&&name!=peer.name){peer.name=name;rebuild_roster();broadcast_roster(now_ms);}
                std::vector<std::uint8_t> accept;put_string(accept,current_room);put8(accept,std::uint8_t(slot));
                const auto roster_bytes=roster_payload();accept.insert(accept.end(),roster_bytes.begin(),roster_bytes.end());
                send_datagram(endpoint,LanDatagramKind::JoinAccept,std::move(accept),true,now_ms);return;
            }
        auto slot=first_free_lan_player(std::uint16_t(occupied_players|reserved_players));
        if(!slot){reject_join(endpoint,"Room is full",now_ms);return;}
        name=trim_player_name(std::move(name));
        // open() limits names to 63 bytes. A longer one would push the roster past
        // kMaxPayload, so every later roster/accept send would silently fail.
        if(name.size()>63){reject_join(endpoint,"Invalid player name",now_ms);return;}
        if(name.empty())name="Player "+std::to_string(*slot+1);
        occupied_players|=std::uint16_t(1u<<*slot);
        peers.emplace(*slot,Peer{*slot,name,lan_peer_id(current_room,*slot),endpoint,now_ms});
        rebuild_roster();
        std::vector<std::uint8_t> accept;put_string(accept,current_room);put8(accept,std::uint8_t(*slot));
        const auto roster_bytes=roster_payload();accept.insert(accept.end(),roster_bytes.begin(),roster_bytes.end());
        send_datagram(endpoint,LanDatagramKind::JoinAccept,std::move(accept),true,now_ms);
        broadcast_roster(now_ms);
        set_status("Player joined the LAN room");
    }
    void handle_join_accept(const sockaddr_in& endpoint,const std::vector<std::uint8_t>& payload) {
        if(!pending_join||endpoint_key(endpoint)!=endpoint_key(host_endpoint))return;   // only the host that was asked
        Reader reader(payload);std::string room;std::uint8_t slot=0;
        if(!reader.take_string(room)||room.empty()||!reader.take8(slot)||slot==0||slot>3)return;
        host_endpoint=endpoint;current_room=room;player_slot=slot;pending_join=false;joined=true;last_host_seen_ms=std::max<std::uint64_t>(1,last_now_ms);
        const std::size_t prefix=2+room.size()+1;
        if(prefix>payload.size())return;
        const std::vector<std::uint8_t> roster_bytes(payload.begin()+prefix,payload.end());
        if(!install_roster(roster_bytes)){reset_room();return;}
        searching=false;set_status("Joined LAN room");
    }
    Peer* peer_at_endpoint(const sockaddr_in& endpoint) {
        const auto key=endpoint_key(endpoint);
        for(auto& [slot,peer]:peers)if(endpoint_key(peer.endpoint)==key)return &peer;
        return nullptr;
    }
    void hold_off(const sockaddr_in& endpoint,std::uint64_t now_ms) {
        if(refused_until.size()>=256)refused_until.clear();   // bounded: a flood of addresses forgets, never grows
        refused_until[endpoint_key(endpoint)]=now_ms+kRejoinHoldMs;
    }
    bool send_join_request(std::uint64_t now_ms) {
        std::vector<std::uint8_t> payload;
        std::string requested;
        for(const auto& room:public_rooms)
            if(endpoint_key(host_endpoint)==room.endpoint.address+":"+std::to_string(room.endpoint.port)){requested=room.id;break;}
        put_string(payload,requested);put_string(payload,build_id);put_string(payload,player_name);
        if(join_cookie){put32(payload,std::uint32_t(join_cookie));put32(payload,std::uint32_t(join_cookie>>32));}
        join_sent_ms=std::max<std::uint64_t>(1,now_ms);
        return send_datagram(host_endpoint,LanDatagramKind::JoinRequest,std::move(payload),true,now_ms);
    }
    void handle_leave(const sockaddr_in& endpoint,std::uint64_t now_ms) {
        if(host_role) {
            auto peer=peer_at_endpoint(endpoint);
            if(!peer)return;
            occupied_players&=std::uint16_t(~(1u<<peer->player));
            purge_endpoint(peer->endpoint);
            peers.erase(peer->player);rebuild_roster();broadcast_roster(now_ms);
        } else if(joined&&endpoint_key(endpoint)==endpoint_key(host_endpoint)) {
            reset_room();set_status("LAN host closed the room");
        }
    }
    bool remember_reliable(const sockaddr_in& endpoint,std::uint32_t received_sequence) {
        std::string key=endpoint_key(endpoint)+":"+std::to_string(received_sequence);
        if(!seen_reliable_set.insert(key).second)return false;
        seen_reliable.push_back(std::move(key));
        if(seen_reliable.size()>kSeenReliable){seen_reliable_set.erase(seen_reliable.front());seen_reliable.pop_front();}
        return true;
    }
    void process_packet(const sockaddr_in& endpoint,const std::vector<std::uint8_t>& bytes,std::uint64_t now_ms) {
        const auto decoded=decode_lan_datagram(bytes);
        if(!decoded)return;
        if(decoded->reliable) {
            acknowledge(endpoint,decoded->sequence,now_ms);
            if(!remember_reliable(endpoint,decoded->sequence))return;
        }
        // Any valid datagram proves the link, not only the once-a-second heartbeat.
        if(joined) {
            if(host_role){if(auto peer=peer_at_endpoint(endpoint))peer->last_seen_ms=now_ms;}
            else if(endpoint_key(endpoint)==endpoint_key(host_endpoint))last_host_seen_ms=now_ms;
        }
        switch(decoded->kind) {
        case LanDatagramKind::DiscoveryQuery:handle_query(endpoint,decoded->payload,now_ms);break;
        case LanDatagramKind::DiscoveryReply:
            if(searching&&!joined)handle_discovery_reply(endpoint,decoded->payload,now_ms);
            break;
        case LanDatagramKind::JoinRequest:handle_join(endpoint,decoded->payload,now_ms);break;
        case LanDatagramKind::JoinAccept:handle_join_accept(endpoint,decoded->payload);break;
        case LanDatagramKind::JoinChallenge: {
            if(!pending_join||endpoint_key(endpoint)!=endpoint_key(host_endpoint))break;
            Reader reader(decoded->payload);std::uint32_t low=0,high=0;
            if(!reader.take32(low)||!reader.take32(high)||!reader.empty())break;
            const std::uint64_t value=std::uint64_t(low)|std::uint64_t(high)<<32;
            if(!value||value==join_cookie)break;   // a copy of the challenge already answered
            join_cookie=value;send_join_request(now_ms);
            break;
        }
        case LanDatagramKind::JoinReject: {
            if(!pending_join||endpoint_key(endpoint)!=endpoint_key(host_endpoint))break;
            Reader reader(decoded->payload);std::string reason;
            if(reader.take_string(reason)&&reader.empty())set_status(reason.empty()?"LAN join rejected":reason);
            reset_room();break;
        }
        case LanDatagramKind::Ack: {
            Reader reader(decoded->payload);std::uint32_t acknowledged=0;
            if(reader.take32(acknowledged)&&reader.empty()) {
                const auto key=endpoint_key(endpoint);
                if(in_flight.find(key)==in_flight.end())break;   // ignore unsolicited ACKs from unknown/idle endpoints
                // The first acknowledgement after a silence (an outage, a stalled link): the path is back. Whatever
                // backed off meanwhile (up to 1 s between tries) goes again now, not at its next try.
                auto& heard=windows[key].heard_ms;
                const bool back=heard&&now_ms>heard+2*retry_delay(endpoint);
                heard=std::max<std::uint64_t>(1,now_ms);
                pending_reliable.erase(std::remove_if(pending_reliable.begin(),pending_reliable.end(),
                    [&](PendingReliable& item){
                        if(back&&item.retries&&endpoint_key(item.endpoint)==key){item.next_retry_ms=now_ms;item.retries=0;}
                        if(item.sequence!=acknowledged||endpoint_key(item.endpoint)!=key)return false;
                        settled(item);
                        if(!item.retransmitted&&now_ms>=item.sent_ms) {
                            auto& window=windows[key];
                            window.packets=std::min(kWindowMax,window.packets+(window.packets<kWindowSlowStart?1.0:4.0/window.packets));
                            const double sample=double(now_ms-item.sent_ms);
                            auto smoothed=srtt_ms.find(key);
                            if(smoothed==srtt_ms.end())srtt_ms.emplace(key,sample);
                            else smoothed->second=0.875*smoothed->second+0.125*sample;
                        }
                        return true;
                    }),
                    pending_reliable.end());
            }
            break;
        }
        case LanDatagramKind::Heartbeat:
            if(host_role) {
                if(auto peer=peer_at_endpoint(endpoint))peer->last_seen_ms=now_ms;
            } else if(joined&&endpoint_key(endpoint)==endpoint_key(host_endpoint)) {
                last_host_seen_ms=now_ms;
            }
            break;
        case LanDatagramKind::Roster:
            if(!host_role&&joined&&endpoint_key(endpoint)==endpoint_key(host_endpoint))
                install_roster(decoded->payload);
            break;
        case LanDatagramKind::Leave:handle_leave(endpoint,now_ms);break;
        case LanDatagramKind::Start:
            if(!host_role&&joined&&endpoint_key(endpoint)==endpoint_key(host_endpoint)) {
                started_=true;set_status("LAN session started");
            }
            break;
        case LanDatagramKind::UserData: {
            if(!joined)break;
            const auto peer=peer_at_endpoint(endpoint);
            if(peer)packets.push_back({peer->id,decoded->payload,decoded->reliable});
            break;
        }
        }
    }
    void receive_all(std::uint64_t now_ms) {
        std::array<char,64*1024> buffer{};
        for(unsigned count=0;count<1024;++count) {
            sockaddr_in source{};
#ifdef _WIN32
            int source_size=sizeof(source);
#else
            socklen_t source_size=sizeof(source);
#endif
            const int received=recvfrom(socket,buffer.data(),int(buffer.size()),0,
                reinterpret_cast<sockaddr*>(&source),&source_size);
            if(received==SOCKET_ERROR) {
                const int error=WSAGetLastError();
#ifndef _WIN32
                if(error==EINTR)continue;
                if(error==EAGAIN)break;
#endif
                // Windows reports an ICMP port-unreachable from an earlier send as WSAECONNRESET
                // on UDP; the socket stays usable and more datagrams may be queued.
                if(error==WSAECONNRESET)continue;
                if(error!=WSAEWOULDBLOCK)set_status(winsock_error("LAN receive failed"));
                break;
            }
            if(received==0)continue;
            if(received<0)break;
            process_packet(source,{reinterpret_cast<std::uint8_t*>(buffer.data()),
                                  reinterpret_cast<std::uint8_t*>(buffer.data()+received)},now_ms);
        }
    }
    void service_reliable(std::uint64_t now_ms) {
        bool join_timed_out=false;
        for(auto it=pending_reliable.begin();it!=pending_reliable.end();) {
            if(now_ms>=it->expire_ms){
                if(pending_join&&it->bytes.size()>5&&it->bytes[5]==std::uint8_t(LanDatagramKind::JoinRequest))
                    join_timed_out=true;
                settled(*it);
                it=pending_reliable.erase(it);continue;
            }
            if(now_ms>=it->next_retry_ms) {
                send_raw(it->endpoint,it->bytes);
                if(!it->retransmitted) {   // a loss (or a queue past two round trips): halve the window, once per retry interval
                    auto& window=windows[endpoint_key(it->endpoint)];
                    if(now_ms>=window.cut_ms+retry_delay(it->endpoint)){window.packets=std::max(kWindowFloor,window.packets*0.5);window.cut_ms=now_ms;}
                }
                it->retransmitted=true;
                // Back off (x2 per retry, at most 1 s): megabytes of checkpoint must not hammer a peer that went away.
                it->next_retry_ms=now_ms+std::min<std::uint64_t>(1000,retry_delay(it->endpoint)<<std::min(it->retries,5u));
                ++it->retries;
            }
            ++it;
        }
        // Also a join whose request was acknowledged but never answered, or never left this PC.
        if(pending_join&&(join_timed_out||(join_deadline_ms&&now_ms>=join_deadline_ms))){reset_room();set_status("LAN join timed out");}
        // The host answers a new address with an unreliable challenge: ask again if neither it nor an answer came.
        else if(pending_join&&join_sent_ms&&now_ms>=join_sent_ms+kJoinRetryMs)send_join_request(now_ms);
    }
    void service_heartbeats(std::uint64_t now_ms) {
        if(!joined||now_ms<next_heartbeat_ms)return;
        next_heartbeat_ms=now_ms+1000;
        if(host_role) {
            // The roster rides along once a second, so a guest that missed an update heals itself.
            const auto roster_now=roster_payload();
            for(const auto& [slot,peer]:peers)if(slot!=0) {
                send_datagram(peer.endpoint,LanDatagramKind::Heartbeat);
                send_datagram(peer.endpoint,LanDatagramKind::Roster,roster_now);
            }
            std::vector<unsigned> dropped;
            for(const auto& [slot,peer]:peers)
                if(slot!=0&&peer.last_seen_ms&&now_ms>peer.last_seen_ms+8000)dropped.push_back(slot);
            bool changed=false;
            for(unsigned slot:dropped) {
                purge_endpoint(peers[slot].endpoint);hold_off(peers[slot].endpoint,now_ms);
                peers.erase(slot);occupied_players&=std::uint16_t(~(1u<<slot));changed=true;
            }
            if(changed){rebuild_roster();broadcast_roster(now_ms);set_status("LAN player timed out");}
        } else {
            send_datagram(host_endpoint,LanDatagramKind::Heartbeat);
            if(last_host_seen_ms&&now_ms>last_host_seen_ms+15000) {
                reset_room();set_status("LAN host timed out");
            }
        }
    }
    void service_search(std::uint64_t now_ms) {
        if(!searching||joined||now_ms<next_search_ms)return;
        next_search_ms=now_ms+1000;
        sockaddr_in broadcast{};
        broadcast.sin_family=AF_INET;broadcast.sin_port=htons(kLanDefaultPort);
        broadcast.sin_addr.s_addr=htonl(INADDR_BROADCAST);
        std::vector<std::uint8_t> stamp;put32(stamp,std::uint32_t(now_ms));
        send_datagram(broadcast,LanDatagramKind::DiscoveryQuery,std::move(stamp),false,now_ms);
        refresh_public_rooms(now_ms);
    }
};

LanMultiplayer::LanMultiplayer():impl_(std::make_unique<Impl>()){}
LanMultiplayer::~LanMultiplayer()=default;

bool LanMultiplayer::open(const std::string& player_name,const std::string& build_id,std::string& error,
                          std::uint16_t port) {
    auto& self=*impl_;
    if(self.opened){error="LAN transport is already open";return false;}
    const auto trimmed=trim_player_name(player_name);
    if(trimmed.empty()||trimmed.size()>63){error="LAN player name must contain 1 to 63 characters";return false;}
    if(build_id.empty()||build_id.size()>128){error="LAN build ID must contain 1 to 128 characters";return false;}
#ifdef _WIN32
    WSADATA wsa{};
    if(WSAStartup(MAKEWORD(2,2),&wsa)!=0){error="Could not initialize Windows networking";return false;}
    self.wsa_started=true;
#endif
    self.socket=::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if(self.socket==INVALID_SOCKET){error=winsock_error("Could not create LAN socket");self.close_socket();return false;}
    int enabled=1;
#ifdef _WIN32
    // On Windows SO_REUSEADDR lets a second copy of the game (or a hung one) bind the same port; each datagram then
    // reaches only one of them and joins time out with no reason given. Own the port instead.
    setsockopt(self.socket,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&enabled),sizeof(enabled));
#endif
    // No SO_REUSEADDR elsewhere either: on Linux it lets a second copy bind the same UDP port (the same fault), and
    // UDP has no TIME_WAIT to work around. The bind below then fails and falls back to a free port.
    setsockopt(self.socket,SOL_SOCKET,SO_BROADCAST,reinterpret_cast<const char*>(&enabled),sizeof(enabled));
    // Best effort: a system that caps the size keeps its own.
    const int buffer_bytes=kSocketBufferBytes;
    setsockopt(self.socket,SOL_SOCKET,SO_RCVBUF,reinterpret_cast<const char*>(&buffer_bytes),sizeof(buffer_bytes));
    setsockopt(self.socket,SOL_SOCKET,SO_SNDBUF,reinterpret_cast<const char*>(&buffer_bytes),sizeof(buffer_bytes));
    sockaddr_in bind_address{};
    bind_address.sin_family=AF_INET;bind_address.sin_port=htons(port);bind_address.sin_addr.s_addr=htonl(INADDR_ANY);
    // GDL_LAN_BIND=127.0.0.1 (tools/net/party_test.py): this PC only. Windows Firewall never asks about a loopback
    // socket, so unattended tests run without a permission prompt; parties on one PC join by address.
    if(const char *only=std::getenv("GDL_LAN_BIND");only&&*only) {
        in_addr a{};
        if(inet_pton(AF_INET,only,&a)==1)bind_address.sin_addr=a;
    }
    bool shared_port=false;
    if(bind(self.socket,reinterpret_cast<sockaddr*>(&bind_address),sizeof(bind_address))==SOCKET_ERROR) {
        // The port belongs to another copy of the game on this PC: carry on from a free port. This copy can search,
        // join and host by address; LAN searches cannot find a room it hosts.
        bind_address.sin_port=0;
        if(port==0||bind(self.socket,reinterpret_cast<sockaddr*>(&bind_address),sizeof(bind_address))==SOCKET_ERROR) {
            error=winsock_error("Could not bind LAN discovery port");self.close_socket();return false;
        }
        shared_port=true;port=0;
        sockaddr_in bound{};
#ifdef _WIN32
        int bound_len=sizeof(bound);
#else
        socklen_t bound_len=sizeof(bound);
#endif
        if(getsockname(self.socket,reinterpret_cast<sockaddr*>(&bound),&bound_len)==0)port=ntohs(bound.sin_port);
    }
#ifdef _WIN32
    u_long nonblocking=1;
    if(ioctlsocket(self.socket,FIONBIO,&nonblocking)==SOCKET_ERROR) {
        error=winsock_error("Could not set LAN socket nonblocking");self.close_socket();return false;
    }
#else
    const int flags=fcntl(self.socket,F_GETFL,0);
    if(flags<0||fcntl(self.socket,F_SETFL,flags|O_NONBLOCK)<0) {
        error=winsock_error("Could not set LAN socket nonblocking");self.close_socket();return false;
    }
#endif
    self.bind_port=port;self.player_name=trimmed;self.build_id=build_id;self.opened=true;
    self.set_status(shared_port?"Another copy of the game uses the LAN port - this one can join or host by address on port "+std::to_string(port)+", but LAN searches will not find a room it hosts":"LAN transport ready");
    error.clear();return true;
}

bool LanMultiplayer::host() {
    auto& self=*impl_;
    if(!self.opened||self.joined||self.pending_join)return false;
    self.farewells.clear();
    self.reset_room();self.host_role=true;self.joined=true;self.current_room=self.make_room_id();
    self.player_slot=0;self.occupied_players=1;
    sockaddr_in local{};local.sin_family=AF_INET;local.sin_port=htons(self.bind_port);
    self.peers.emplace(0,Peer{0,self.player_name,lan_peer_id(self.current_room,0),local,0});
    self.rebuild_roster();self.searching=false;self.set_status("LAN room online");
    return true;
}

bool LanMultiplayer::search() {
    auto& self=*impl_;
    if(!self.opened||self.host_role)return false;
    self.searching=true;self.next_search_ms=0;self.found.clear();self.public_rooms.clear();
    self.set_status("Searching for LAN rooms...");
    return true;
}

bool LanMultiplayer::join(const std::string& room_id_or_endpoint) {
    auto& self=*impl_;
    if(!self.opened||self.joined||self.pending_join)return false;
    auto found=std::find_if(self.public_rooms.begin(),self.public_rooms.end(),
        [&](const LanRoom& room){return room.id==room_id_or_endpoint;});
    if(found!=self.public_rooms.end())return join(found->endpoint);
    LanEndpoint endpoint;
    if(!split_endpoint(room_id_or_endpoint,endpoint)) {
        self.set_status("LAN room or endpoint was not found");return false;
    }
    return join(endpoint);
}

bool LanMultiplayer::join(const LanEndpoint& endpoint) {
    auto& self=*impl_;
    if(!self.opened||self.joined||self.pending_join)return false;
    const auto resolved=resolve_endpoint(endpoint);
    if(!resolved){self.set_status("LAN host could not be resolved");return false;}
    self.host_endpoint=*resolved;self.pending_join=true;self.searching=false;self.host_role=false;
    self.last_host_seen_ms=0;self.player_slot=0;self.set_status("Joining LAN room...");
    self.cancel_farewells(*resolved);self.join_cookie=0;
    self.join_deadline_ms=self.last_now_ms+6000;
    if(self.send_join_request(self.last_now_ms))return true;
    self.reset_room();self.set_status("LAN host could not be reached");return false;
}

void LanMultiplayer::leave() {
    auto& self=*impl_;
    if(self.opened&&self.joined) {
        if(self.host_role) {
            for(const auto& [slot,peer]:self.peers)if(slot!=0)self.say_farewell(peer.endpoint,self.last_now_ms);
        } else self.say_farewell(self.host_endpoint,self.last_now_ms);
    }
    self.reset_room();self.set_status("Left LAN room");
}

void LanMultiplayer::set_player_name(const std::string& player_name) {
    const auto trimmed=trim_player_name(player_name);
    if(!trimmed.empty()&&trimmed.size()<=63)impl_->player_name=trimmed;
}
void LanMultiplayer::close() {
    leave();impl_->farewells.clear();impl_->packets.clear();impl_->public_rooms.clear();impl_->found.clear();
    impl_->close_socket();impl_->set_status("LAN transport closed");
}

void LanMultiplayer::tick(std::uint64_t now_ms) {
    auto& self=*impl_;
    if(!self.opened)return;
    if(self.last_now_ms==0&&now_ms!=0) {
        // join() ran before the first tick (the caller's clock was unknown, so it stamped
        // times from 0): move those deadlines onto the real clock, or the request would be
        // declared expired at once and the join would time out before the host could answer.
        for(auto& item:self.pending_reliable){item.next_retry_ms+=now_ms;item.expire_ms+=now_ms;item.sent_ms=now_ms;}
        if(self.join_deadline_ms)self.join_deadline_ms+=now_ms;
        if(self.join_sent_ms)self.join_sent_ms=now_ms;
    }
    self.last_now_ms=now_ms;
    self.receive_all(now_ms);
    self.service_farewells(now_ms);
    self.service_search(now_ms);
    self.service_reliable(now_ms);
    self.service_heartbeats(now_ms);
}

bool LanMultiplayer::start() {
    auto& self=*impl_;
    if(!self.opened||!self.host_role||!self.joined||self.started_)return false;
    self.started_=true;
    for(const auto& [slot,peer]:self.peers)if(slot!=0)
        self.send_datagram(peer.endpoint,LanDatagramKind::Start,{},true,self.last_now_ms);
    self.set_status("LAN session started");return true;
}

bool LanMultiplayer::remove_member(const std::string& peer) {
    auto& self=*impl_;
    if(!self.opened||!self.host_role||!self.joined)return false;
    for(auto it=self.peers.begin();it!=self.peers.end();++it) {
        if(it->second.id!=peer||it->first==0)continue;
        self.say_farewell(it->second.endpoint,self.last_now_ms);
        self.purge_endpoint(it->second.endpoint);self.hold_off(it->second.endpoint,self.last_now_ms);
        self.occupied_players&=std::uint16_t(~(1u<<it->first));
        self.peers.erase(it);self.rebuild_roster();self.broadcast_roster(self.last_now_ms);
        return true;
    }
    return false;
}

bool LanMultiplayer::ready() const {
    return impl_->opened&&(!impl_->pending_join);
}
bool LanMultiplayer::hosting() const {return impl_->host_role&&impl_->joined;}
bool LanMultiplayer::started() const {return impl_->started_;}
const std::string& LanMultiplayer::status() const {return impl_->status;}
const std::string& LanMultiplayer::room_id() const {return impl_->current_room;}
const std::vector<LanRoom>& LanMultiplayer::rooms() const {return impl_->public_rooms;}
const std::vector<LanMember>& LanMultiplayer::members() const {return impl_->roster;}
unsigned LanMultiplayer::local_player() const {return impl_->player_slot;}
void LanMultiplayer::set_reserved_players(std::uint16_t mask){impl_->reserved_players=std::uint16_t(mask&0xFu);}

bool LanMultiplayer::send(const std::string& peer,const std::vector<std::uint8_t>& bytes,bool reliable) {
    return impl_->send_user(peer,bytes,reliable,impl_->last_now_ms);
}
bool LanMultiplayer::broadcast(const std::vector<std::uint8_t>& bytes,bool reliable) {
    if(!impl_->joined)return false;
    bool sent=true;
    for(const auto& [slot,peer]:impl_->peers)
        if(slot!=impl_->player_slot)
            sent=impl_->send_datagram(peer.endpoint,LanDatagramKind::UserData,bytes,reliable,
                                      impl_->last_now_ms)&&sent;
    return sent;
}
std::size_t LanMultiplayer::unacknowledged(const std::string& peer) const {
    const auto* found=impl_->find_peer(peer);
    if(!found)return 0;
    const auto count=impl_->in_flight.find(endpoint_key(found->endpoint));
    return count==impl_->in_flight.end()?0:count->second;
}
bool LanMultiplayer::bulk_ready(const std::string& peer) const {
    const auto* found=impl_->find_peer(peer);
    if(!found)return false;
    const auto key=endpoint_key(found->endpoint);
    const auto window=impl_->windows.find(key);
    const auto count=impl_->in_flight.find(key);
    return double(count==impl_->in_flight.end()?0:count->second)<(window==impl_->windows.end()?kWindowStart:window->second.packets);
}
std::vector<LanPacket> LanMultiplayer::take_packets() {
    std::vector<LanPacket> result;result.swap(impl_->packets);return result;
}

} // namespace gdl::net
