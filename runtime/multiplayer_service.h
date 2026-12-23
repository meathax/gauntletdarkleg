#pragma once

#include "multiplayer_runtime.h"

#include <cstdint>
#include <functional>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gdl::net {

struct MultiplayerServiceRoom {
    std::string id,name;
    unsigned members=0,max_members=4;
    bool compatible=true,lan=false;
    bool in_progress=false; // the game is running; joining drops in
    int ping_ms=-1; // round trip to the host; -1 until measured
};

// What the main menu shows about public Internet play (docs/multiplayer.md). Counts come from
// the public lobby list: players seated in public lobbies (EOS gives clients no wider
// head count) and lobbies of this build with a free seat. available=false hides it: no EOS
// in this build, no configuration, offline, or no search answered in the last 90 s.
struct MultiplayerPresence {
    bool available=false;
    unsigned players=0,games=0,joinable_games=0;
};

struct MultiplayerServiceMember {
    std::string id,name;
    unsigned player=0;
    bool local=false,owner=false;
    int ping_ms=-1; // measured round trip; -1 for the local player or before the first probe
};

// A party event for the in-game pop-ups. `text` is always a complete sentence; player events
// also name the player and the arcade slot they hold.
struct MultiplayerNotification {
    enum class Kind {Info,Joined,DroppedIn,Left,LostConnection,Host,Warning,Recovered};
    Kind kind=Kind::Info;
    std::string text,name;
    int player=-1; // arcade slot 0..3, -1 when unknown or not about a player
};

struct MultiplayerServiceSnapshot {
    std::string player_name,status,room_id;
    std::vector<MultiplayerServiceRoom> rooms;
    std::vector<MultiplayerServiceMember> members;
    bool hosting=false;
    bool busy=false;
    bool in_game=false; // the party's game is running or synchronizing: Start game no longer applies
    bool lan_available=true,eos_available=true;
    unsigned input_delay_ticks=0; // 0 outside a running session
};

// The game rules a party plays by (what network_inputs feeds the game, the netcode's deterministic choices): part
// of every build ID, so builds with different rules never share a room even when their sources match otherwise.
inline constexpr unsigned kNetworkRulesVersion=8; // first-person strafe and charge, sight and sound from the eye
// The ID rooms and lobbies compare (an exact match is required to join). Deterministic: the rules version, the
// source (GDL_NET_SOURCE_ID: commit and a hash of the generated game code, set by the build from a clean
// checkout) and the OS and CPU (cross-platform lockstep is not verified yet). A build without a source ID keeps
// `fallback` (its compile date and time): only the very same executable matches it.
std::string network_build_id(const std::string& fallback);

class MultiplayerService {
public:
    // build_id: the fallback for network_build_id (tests pass a fixed name).
    explicit MultiplayerService(std::string build_id);
    ~MultiplayerService();
    MultiplayerService(const MultiplayerService&)=delete;
    MultiplayerService& operator=(const MultiplayerService&)=delete;

    void set_player_name(std::string name);
    // This PC's hero (save_profile.h encode_hero): sent to the host for the party's seat table.
    void set_local_hero(std::vector<std::uint8_t> hero);
    // Called with the party's seat table whenever one arrives with a checkpoint or the LAN start (and on the
    // host when it sends one); checkpoint tables arrive on the guest thread before play resumes.
    void set_seat_table_sink(std::function<void(const std::vector<std::uint8_t>&)> sink);
    std::string player_name() const;

    bool host_lan();
    bool search_lan();
    bool host_eos(const std::string& room_name = {});
    bool search_eos();
    bool join(const std::string& room_id);
    // Title Quick Join: joins the public game of this build with a free seat and the lowest measured
    // ping (unmeasured rooms after measured ones). False (status says why) when none is open now.
    bool quick_join();
    bool join_endpoint(const std::string& endpoint);
    bool launch();
    void leave();
    void close();

    // Called by the UI thread to service asynchronous transports. This is
    // deliberately separate from advance(), which runs on the guest thread.
    void pump(std::uint64_t now_ms);
    // Runs the transports on a service thread every ~2 ms (1 ms in a game) with this clock (the same one the
    // UI passes to pump(), which then does nothing): packets are read and answered within a
    // couple of milliseconds instead of once per rendered frame. Tests keep calling pump().
    void start_network_thread(std::function<std::uint64_t()> clock_ms);
    // Called (from the service thread, no locks held) when input or ticks arrive, so a game
    // thread waiting in advance() can retry at once.
    void set_network_wake(std::function<void()> wake);
    bool take_launch_request();
    // While true (the main menu is up) and no party is active, pump() refreshes the public
    // lobby list every 20 s for presence(). Retries an unavailable service once a minute.
    void set_presence_watch(bool watch);
    MultiplayerPresence presence() const;

    MultiplayerServiceSnapshot snapshot() const;
    // UI-thread consumption; each membership change is delivered once.
    std::vector<MultiplayerNotification> take_notifications();
    bool synchronizing() const;
    bool hosting() const;
    void checkpoint_work(const std::function<std::vector<uint8_t>()>& capture,
                         const std::function<void(const std::vector<uint8_t>&)>& restore);
    bool active() const;
    bool launched() const;
    unsigned local_player() const;
    std::uint64_t next_tick() const;
    std::optional<TickInputs> advance(std::uint64_t tick,const PadState& local_pad);
    // Every local controller's pad (index = local controller: 0 plays this PC's own seat, 1..3 its local guests).
    std::optional<TickInputs> advance(std::uint64_t tick,const std::array<PadState,kPlayers>& controller_pads);
    // Local guests (docs/multiplayer.md): this PC's controller 1..3 takes a further seat of the party / gives it up.
    // The host answers asynchronously (controller_seat() turns >= 0, or a notification says why not).
    bool request_guest_seat(unsigned controller,const std::string& name={});
    bool drop_guest_seat(unsigned controller);
    int controller_seat(unsigned controller) const;   // its player slot, -1 none
    std::uint16_t local_player_mask() const;          // every seat this PC plays (bit n = player n+1)
    std::uint16_t occupied_seats() const;             // every seat currently held in the party (roster + guests)
    // Guest: microseconds the game clock should move (positive = run that much earlier, i.e.
    // briefly faster; negative = later) to stay just behind the host's ticks. Consumed by the
    // caller; 0 on the host. Lock-free.
    std::int64_t take_clock_nudge_us();
    // Guest: authoritative ticks that have arrived and not been played yet (0 on the host). Two or more mean this
    // PC is behind the host; the service then nudges the clock forward until they are played. Lock-free.
    std::uint64_t ticks_waiting() const;
    std::string last_error() const;
    // In-session divergence check. Simulation thread, at the exact boundary of `tick` (every
    // kStateHashIntervalTicks of the running epoch): two hashes of this PC's guest state, one of the execution
    // position and one of the game's own state. The host sends them to the party; a guest whose hashes for the
    // same tick differ logs it and asks the host for a fresh checkpoint (the join path), rate limited.
    void report_state(std::uint64_t tick,std::uint64_t exec_hash,std::uint64_t game_hash,std::uint64_t ram_hash=0);
    // Tests only: bind the LAN transport to another UDP port (0 = any) so a host and a
    // guest can share one machine. Call before the first LAN action.
    void set_lan_port(std::uint16_t port);

private:
    std::optional<TickInputs> advance_slots(std::uint64_t tick,const std::array<PadState,kPlayers>& pads_by_slot);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

inline constexpr std::uint64_t kStateHashIntervalTicks=30;   // one second of ticks
// report_state on the service the game runs (the one whose network thread was started); nothing without one.
void report_state_hash(std::uint64_t tick,std::uint64_t exec_hash,std::uint64_t game_hash,std::uint64_t ram_hash=0);

} // namespace gdl::net
