#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gdl::net {

inline constexpr std::uint16_t kLanDefaultPort=47891;
inline constexpr std::size_t kLanMaxPlayers=4;

struct LanEndpoint {
    std::string address;
    std::uint16_t port=kLanDefaultPort;
};

struct LanMember {
    std::string id,name;
    unsigned player=0;
    bool local=false,owner=false;
};

struct LanRoom {
    std::string id,name;
    LanEndpoint endpoint;
    unsigned members=0,max_members=4;
    bool compatible=false;
    bool in_progress=false; // the host's game is running; joining drops in
    int ping_ms=-1; // discovery round trip, smoothed; -1 until a host echoes a query stamp
};

struct LanPacket {
    std::string from;
    std::vector<std::uint8_t> bytes;
    bool reliable=false;
};

enum class LanDatagramKind : std::uint8_t {
    UserData=0,
    DiscoveryQuery=1,
    DiscoveryReply=2,
    JoinRequest=3,
    JoinAccept=4,
    JoinReject=5,
    Heartbeat=6,
    Roster=7,
    Leave=8,
    Start=9,
    Ack=10,
    // Host -> a new joiner: prove you receive at the address you claim (echo this cookie in the JoinRequest).
    JoinChallenge=11
};

struct LanDatagram {
    LanDatagramKind kind=LanDatagramKind::UserData;
    std::uint32_t sequence=0;
    bool reliable=false;
    std::vector<std::uint8_t> payload;
};

// Packet framing is public so a coordinator can inspect or wrap custom traffic.
std::vector<std::uint8_t> encode_lan_datagram(const LanDatagram& packet);
std::optional<LanDatagram> decode_lan_datagram(const std::vector<std::uint8_t>& bytes);
bool valid_lan_player(unsigned player) noexcept;
std::optional<unsigned> first_free_lan_player(std::uint16_t occupied_players) noexcept;
std::string lan_peer_id(const std::string& room_id,unsigned player);
// This PC's IPv4 address on the network it routes through ("192.168.1.20"); empty if unknown.
std::string lan_local_address();

class LanMultiplayer {
public:
    LanMultiplayer();
    ~LanMultiplayer();
    LanMultiplayer(const LanMultiplayer&)=delete;
    LanMultiplayer& operator=(const LanMultiplayer&)=delete;

    // port: the discovery port for hosts; a guest may use 0 (any free port), which tests
    // use to run a host and a guest on one machine.
    bool open(const std::string& player_name,const std::string& build_id,std::string& error,
              std::uint16_t port=kLanDefaultPort);
    bool host();
    bool search();
    bool join(const std::string& room_id_or_endpoint);
    bool join(const LanEndpoint& endpoint);
    void leave();
    void close();
    // The name later rooms show for this member (the hero's name, docs/save_game.md).
    void set_player_name(const std::string& player_name);
    void tick(std::uint64_t now_ms);
    bool start();
    // Host: remove a guest (sync timeout / lost connection) and tell the others.
    bool remove_member(const std::string& peer);
    // Host: seats held by local guests (docs/multiplayer.md); a joining PC gets another one, or "Room is full".
    void set_reserved_players(std::uint16_t mask);

    bool ready() const;
    bool hosting() const;
    bool started() const;
    const std::string& status() const;
    const std::string& room_id() const;
    const std::vector<LanRoom>& rooms() const;
    const std::vector<LanMember>& members() const;
    unsigned local_player() const;

    bool send(const std::string& peer,const std::vector<std::uint8_t>& bytes,bool reliable);
    bool broadcast(const std::vector<std::uint8_t>& bytes,bool reliable);
    // Bulk data (checkpoint chunks): true while the peer's unacknowledged reliable datagrams are below its
    // congestion window. The window grows with clean acknowledgements and halves when a send has to be repeated.
    bool bulk_ready(const std::string& peer) const;
    // Reliable datagrams sent to the peer and not acknowledged yet (0 for an unknown peer).
    std::size_t unacknowledged(const std::string& peer) const;
    std::vector<LanPacket> take_packets();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gdl::net
