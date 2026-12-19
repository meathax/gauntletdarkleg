#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace gdl::net {

struct EosMember {
    std::string id,name;
    unsigned player=0;
    bool local=false,owner=false;
};

struct EosRoom {
    std::string id,name;
    unsigned members=0,max_members=4;
    bool compatible=false;
    bool in_progress=false; // host reports a running game: joining drops in
    int ping_ms=-1; // round trip to the lobby owner (ping socket probes); -1 until measured
};

struct EosPacket {
    std::string from;
    std::vector<std::uint8_t> bytes;
    bool reliable=false;
};

class EosMultiplayer {
public:
    EosMultiplayer();
    ~EosMultiplayer();
    EosMultiplayer(const EosMultiplayer&)=delete;
    EosMultiplayer& operator=(const EosMultiplayer&)=delete;

    // True when the executable carries the shipped Game Client configuration.
    static bool has_builtin_config();
    // An empty config path opens the built-in configuration.
    bool open(const std::filesystem::path& config,const std::string& player_name,
              const std::string& build_id,std::string& error);
    bool host(const std::string& room_name = {});
    bool busy() const;
    bool search();
    bool join(const std::string& lobby_id);
    bool remove_member(const std::string& peer);
    // Seats held by local guests (docs/multiplayer.md): a member who joins takes another one; with none left the host
    // removes it (the party is full).
    void set_reserved_players(std::uint16_t mask);
    // Host: advertise whether the game is running (shown as "Drop in" in browsers).
    void set_in_game(bool in_game);
    void leave();
    void close();
    // The name later lobbies show for this member (the hero's name, docs/save_game.md).
    void set_player_name(const std::string& name);
    void tick(std::uint64_t now_ms);

    bool ready() const;
    bool hosting() const;
    const std::string& status() const;
    const std::string& lobby_id() const;
    const std::vector<EosRoom>& rooms() const;
    // Completed public lobby searches since open (0 = no answer from EOS yet).
    unsigned search_generation() const;
    const std::vector<EosMember>& members() const;
    unsigned local_player() const;

    bool send(const std::string& peer,const std::vector<std::uint8_t>& bytes,bool reliable);
    // Bulk data (checkpoint chunks): true while the SDK's send queue has room to spare. It holds 5 MiB and
    // refuses everything, control messages too, once full; a checkpoint is about 19 MB.
    bool bulk_ready() const;
    bool broadcast(const std::vector<std::uint8_t>& bytes,bool reliable);
    std::vector<EosPacket> take_packets();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gdl::net
