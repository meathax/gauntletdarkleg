#include "multiplayer_service.h"

#include "eos_multiplayer.h"
#include "lan_multiplayer.h"
#include "network_checkpoint.h"
#include "save_profile.h"
#include "user_data_path.h"

#include "perf_hub.h"
// GDL_NET_SOURCE_ID, written at every build by runtime/net_source_id.cmake (network_build_id).
#if __has_include("gdl_net_source_id.h")
#include "gdl_net_source_id.h"
#endif
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace gdl::net {
namespace {

constexpr std::array<std::uint8_t,8> kStartReadyPacket{'G','D','L','R','D','1',0,0};
constexpr std::array<std::uint8_t,8> kStartRequestPacket{'G','D','L','R','Q','1',0,0};
constexpr std::array<std::uint8_t,8> kStartBeginPacket{'G','D','L','B','G','1',0,0};
constexpr std::uint64_t kPingIntervalMs=500;
constexpr std::uint64_t kStallNoticeMs=1500;     // "Waiting for <player>" toast
constexpr std::uint64_t kPeerTimeoutMs=8000;     // host drops a silent player
constexpr std::uint64_t kHostTimeoutMs=15000;    // guest gives up on a silent host
constexpr std::uint64_t kSyncTimeoutMs=60000;    // whole-party checkpoint transfer
constexpr std::uint64_t kSyncReadyMs=30000;      // host removes a guest that has the whole state but never reports Ready
constexpr std::uint64_t kKickRetryMs=3000;       // a removal that did not take is tried again, then done locally
constexpr std::uint64_t kSyncAcceptMs=5000;      // host removes a guest that never answers the sync's Begin (sent each second)
constexpr std::uint64_t kInputTimeoutMs=20000;   // host drops a player whose link answers but whose game sends no input
constexpr std::uint64_t kHostStallMs=30000;      // guest gives up on a host whose link answers but whose game sends no ticks
constexpr std::size_t kMaxOutbound=1024;
// Late input (docs/multiplayer.md): the host waits this long past a tick's due time for a
// guest's input (redundant copies recover a lost packet within one 33 ms frame), then plays
// the tick with that guest's last pad so one bad link does not freeze the party; while it
// stays late, every due tick is filled at once (no new grace each tick). A guest
// filled more than kFillBudget ticks in kFillWindowMs is waited for again, so a guest that
// has really fallen behind re-aligns instead of losing all its input.
constexpr std::uint64_t kFillGraceMs=50,kFillWindowMs=5000,kLagNoticeMs=10000;
constexpr std::size_t kFillBudget=30;
// A player whose PC has sent nothing at all for this long (its game crashed, its cable is out) is filled without
// the budget until the watchdog drops it (kPeerTimeoutMs): the others play on instead of stopping every second.
constexpr std::uint64_t kSilentFillMs=1000;
constexpr std::uint64_t kOverrideHoldMs=2000; // guest: no delay lowering after an overridden input
// Guest: overrides and slow probes this soon after a stall (a long wait for the host, a backlog of ticks) are the
// stall, not the link's round trip: they do not raise the input delay.
constexpr std::uint64_t kStallGraceMs=1500;
// Host: a member's Request that would pause the whole party for a checkpoint (a resync, not a join) is answered at
// most once per this long from the same member.
constexpr std::uint64_t kRequestSyncGapMs=5000;
// Guest clock follow. Slack = how long an authoritative tick had been waiting when the game
// took it. A stall longer than the pacing debt leaves the guest permanently further behind the
// host (its inputs then arrive late for everyone), so the smallest slack of each window is
// steered back to the target by nudging the game clock a little per tick.
constexpr std::int64_t kSlackTargetUs=6000,kSlackDeadbandUs=3000,kSlackLowUs=1500;
constexpr std::int64_t kCatchStepUs=1500,kSlipStepUs=2000,kNudgeLimitUs=20000;
constexpr std::int64_t kTickUs=100000/3;   // one 30 Hz game tick
constexpr unsigned kSlackWindowTicks=20,kSlackShortTicks=6,kSlackLateTicks=3;
std::int64_t steady_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string trimmed(std::string value) {
    while(!value.empty()&&std::isspace(static_cast<unsigned char>(value.front())))value.erase(value.begin());
    while(!value.empty()&&std::isspace(static_cast<unsigned char>(value.back())))value.pop_back();
    return value;
}

std::string default_player_name() {
    const char* value=std::getenv("USERNAME");
#ifndef _WIN32
    if(!value||!*value)value=std::getenv("USER");
    if(!value||!*value)value=std::getenv("LOGNAME");
#endif
    auto result=trimmed(value?value:"Player");
    if(result.empty())result="Player";
    if(result.size()>63)result.resize(63);
    return result;
}

std::filesystem::path eos_config_path() {
    if(const char* override_path=std::getenv("GDL_EOS_CONFIG");override_path&&*override_path)
        return override_path;
    const char* data=std::getenv("GDL_DATA_ROOT");
    if(!data||!*data)data=std::getenv("RECOMPLAUNCHER_DATA");
    if(data&&*data)return std::filesystem::u8path(data)/"eos.ini";
    std::filesystem::path user_config;
    if(const char* app_data=std::getenv("LOCALAPPDATA");app_data&&*app_data) {
        user_config=std::filesystem::path(app_data)/"GauntletDL"/"eos.ini";
        if(std::filesystem::is_regular_file(user_config))return user_config;
    }
#ifndef _WIN32
    // Linux / macOS: the same per-user folder the rest of the game uses (user_data_path.h).
    if(user_config.empty())
        if(const auto user=user_data_path();!user.empty())user_config=user/"eos.ini";
#endif
#ifdef _WIN32
    std::array<wchar_t,32768> executable{};
    const auto length=GetModuleFileNameW(nullptr,executable.data(),
                                         static_cast<DWORD>(executable.size()));
    if(length&&length<executable.size()) {
        const auto bundled=std::filesystem::path(executable.data()).parent_path()/"eos.ini";
        if(std::filesystem::is_regular_file(bundled))return bundled;
    }
#endif
    return user_config;
}

bool same_control(const std::vector<std::uint8_t>& bytes,const std::array<std::uint8_t,8>& control) {
    return bytes==std::vector<std::uint8_t>(control.begin(),control.end());
}
// A control packet with data after it (the LAN start carries the party's seat table).
bool starts_with_control(const std::vector<std::uint8_t>& bytes,const std::array<std::uint8_t,8>& control) {
    return bytes.size()>=control.size()&&std::equal(control.begin(),control.end(),bytes.begin());
}

// Fallback display name the EOS roster uses before a member publishes theirs.
bool placeholder_name(const std::string& id,const std::string& name) {
    return !id.empty()&&name==id.substr(0,std::min<std::size_t>(8,id.size()));
}

}

struct MultiplayerService::Impl {
    enum class Transport {None,Lan,Eos};

    // The service mutex. Its unlock first publishes the flags the game thread asks for many times per host poll
    // (active, synchronizing, launched), so those getters need no lock: the network thread holds it through a whole
    // pump. Every change to these flags happens under this mutex, so a getter returns what one that locked just before
    // the current holder would have. One word, so the flags of one locked section always appear together.
    static constexpr std::uint32_t kActive=1,kSyncing=2,kLaunched=4;
    std::atomic<std::uint32_t> published{0};
    class PublishingMutex {
    public:
        explicit PublishingMutex(Impl& owner):owner_(owner){}
        void lock(){mutex_.lock();}
        bool try_lock(){return mutex_.try_lock();}
        void unlock(){owner_.publish_flags();mutex_.unlock();}
    private:
        Impl& owner_;
        std::mutex mutex_;
    };
    mutable PublishingMutex mutex{*this};
    void publish_flags() noexcept {
        const std::uint32_t now=(runtime.active()?kActive:0u)|(syncing?kSyncing:0u)|(launched_?kLaunched:0u);
        if(published.load(std::memory_order_relaxed)!=now)published.store(now);
    }
    std::string build_id,player_name=default_player_name(),status="Choose LAN or Internet multiplayer";
    std::string error;
    Transport transport=Transport::None;
    LanMultiplayer lan;
#ifdef GDL_HAS_EOS
    std::unique_ptr<EosMultiplayer> eos;
    bool eos_attempted=false;
#endif
    MultiplayerRuntime runtime;
    bool launched_=false,launch_request_=false,launch_waiting_=false;
    bool lan_start_announced_=false,lan_open=false;
    std::unordered_map<std::string,bool> ready_peers;
    // Heroes (docs/save_game.md): this PC's, and each member's as their Request brought it (save_profile.h encode_hero).
    std::vector<std::uint8_t> local_hero;
    std::unordered_map<std::string,std::vector<std::uint8_t>> member_heroes;
    // A LAN peer ID names a room and seat. An empty hero explicitly
    // selects a fresh character, even if that seat was filled before.
    void receive_member_hero(const std::string& peer,const std::vector<std::uint8_t>& payload) {
        if(payload.empty())member_heroes.erase(peer);
        else if(payload.size()<=1024&&profile::decode_hero(payload))member_heroes[peer]=payload;
    }
    std::function<void(const std::vector<std::uint8_t>&)> seat_sink;
    // The seat table of the roster now: every member's hero at their player slot.
    std::vector<std::uint8_t> seat_table() const {
        std::vector<std::pair<int,std::vector<std::uint8_t>>> heroes;
        for(const auto& m:roster_entries()) {
            if(m.local){if(!local_hero.empty())heroes.emplace_back(int(m.player),local_hero);continue;}
            const auto found=member_heroes.find(m.id);
            if(found!=member_heroes.end()&&!found->second.empty())heroes.emplace_back(int(m.player),found->second);
        }
        return profile::encode_seat_table(heroes);
    }
    std::unordered_map<std::string,unsigned> runtime_peers;
    std::vector<MultiplayerPacket> outbound;
    uint64_t last_pump_ms=0;
    std::unordered_map<std::string,std::string> observed_members;
    std::unordered_map<std::string,unsigned> observed_slots; // arcade slot of each remote member
    std::unordered_map<std::string,std::uint64_t> unnamed_since; // joins waiting for a published name
    std::string observed_room,observed_owner;
    std::vector<MultiplayerNotification> notifications;

    // Link quality and liveness. Probes run host<->guest, the same star the input uses.
    struct PeerLink {
        std::uint64_t last_heard=0;
        double srtt=-1,rttvar=0;
    };
    std::unordered_map<std::string,PeerLink> links;
    std::uint64_t next_ping_ms=0;
    std::uint64_t delay_lower_since=0,delay_changed_ms=0;
    std::unordered_map<std::string,std::uint64_t> input_heard; // host: last input of the running epoch per guest
    struct KickTry { std::uint64_t at=0; unsigned count=0; };
    std::unordered_map<std::string,KickTry> kick_tries;   // host: removals asked of the transport and not yet seen in the roster
    std::uint64_t blocked_since=0;   // advance() has refused the next tick since this pump time
    bool stall_notified=false;
    std::unordered_map<std::string,bool> timed_out;
    std::unordered_map<std::string,std::deque<std::uint64_t>> fills; // host: fill times per guest
    std::unordered_map<std::string,std::uint64_t> lag_noticed;
    std::uint64_t overrides_seen=0,override_hold_until=0,last_fill_ms=0;
    bool woke=false;                 // input/ticks arrived during this pump
    std::array<std::int64_t,64> tick_arrival_us{}; // guest: when each tick became playable
    std::uint64_t stamped_until=0;
    std::int64_t slack_min_us=-1,catch_budget_us=0;
    unsigned slack_samples=0,slack_late=0;
    std::atomic<std::int64_t> clock_nudge_us{0};
    std::atomic<std::uint64_t> backlog_ticks{0};   // guest: ticks arrived and not played yet
    std::atomic<bool> caught_up{false};   // guest: take_clock_nudge_us() played a backlog since the last take
    bool short_window=false;              // guest: the first slack window after a catch-up is short
    std::uint64_t guest_stalled_ms=0;   // guest: pump time of the last long wait for the host or of a tick backlog
    std::int64_t guest_blocked_us=0,wait_min_us=-1; // guest: when the due tick was first missing; least wait of the window
    void publish_backlog() {
        const bool guest=runtime.active()&&!runtime.host();
        const auto until=guest?runtime.available_until():0,next=guest?runtime.next_tick():0;
        backlog_ticks.store(until>next?until-next:0,std::memory_order_relaxed);
    }
    // In-session divergence check. Every kStateHashIntervalTicks the simulation thread hashes its guest state at
    // the exact boundary of a tick (report_state). The host sends its sample to the party; a guest compares it
    // with its own sample of the same tick and epoch. A mismatch means the two PCs no longer simulate the same
    // game: the guest asks the host for a fresh checkpoint (the join path). Each further resync without a clean
    // minute in between waits longer (kDesyncGapsMs: a fault that comes straight back must not pause the party every
    // few seconds); after kDesyncLeaveAfter of them this PC leaves the party instead of playing on a different game.
    // A clean minute forgets them.
    struct StateSample { std::uint64_t tick=0,exec=0,game=0,ram=0; };   // ram: the whole guest memory (0: not hashed)
    static bool memory_differs(const StateSample& a,const StateSample& b){return a.ram&&b.ram&&a.ram!=b.ram;}
    static constexpr std::size_t kStateSamples=32;
    static constexpr std::uint64_t kDesyncGapsMs[4]={0,3000,10000,30000};
    static constexpr std::uint64_t kDesyncCleanMs=60000;
    static constexpr unsigned kDesyncLeaveAfter=5;
    std::deque<StateSample> local_states,host_states;
    std::uint64_t state_epoch=0,desync_resync_ms=0,desync_last_ms=0,desyncs_seen=0;
    unsigned desync_resyncs=0;
    unsigned exec_only_logged=0;   // execution-only differences reported (log only, never a resync)
    std::string desync_room;   // the room the counters above belong to (every sync resets the session tracking, not these)
    void stamp_arrivals() {
        if(!runtime.active()||runtime.host())return;
        const auto until=runtime.available_until();
        if(until<=stamped_until)return;
        publish_backlog();
        const auto now=steady_us();
        for(auto tick=std::max(stamped_until,until>tick_arrival_us.size()?until-tick_arrival_us.size():0);tick<until;++tick)
            tick_arrival_us[tick%tick_arrival_us.size()]=now;
        stamped_until=until;
    }
    void nudge(std::int64_t us) {
        // take_clock_nudge_us() exchanges without the mutex: a plain load+store here could put back a nudge the
        // game thread had just taken (applied twice).
        auto current=clock_nudge_us.load(std::memory_order_relaxed);
        while(!clock_nudge_us.compare_exchange_weak(current,std::clamp(current+us,-kNudgeLimitUs,kNudgeLimitUs),std::memory_order_relaxed)){}
    }
    void note_guest_take(std::uint64_t tick) {
        stamp_arrivals();
        if(tick>=stamped_until||tick+tick_arrival_us.size()<stamped_until)return;
        // A backlog was just played back to back: its ticks' slack (they waited for seconds) says nothing about the
        // clock, and a catch budget from it would run this PC ahead of the host. Start measuring afresh, briefly.
        if(caught_up.load(std::memory_order_relaxed)) {
            if(backlog_ticks.load(std::memory_order_relaxed)>=2)return;
            caught_up.store(false,std::memory_order_relaxed);
            catch_budget_us=0;short_window=true;
            slack_min_us=-1;slack_samples=slack_late=0;wait_min_us=-1;return;
        }
        if(catch_budget_us>0) {   // still closing the last measured gap: measure again afterwards
            const auto step=std::min(catch_budget_us,kCatchStepUs);
            catch_budget_us-=step;nudge(step);
            slack_min_us=-1;slack_samples=slack_late=0;wait_min_us=-1;return;
        }
        const auto slack=std::max<std::int64_t>(0,steady_us()-tick_arrival_us[tick%tick_arrival_us.size()]);
        if(slack_min_us<0||slack<slack_min_us)slack_min_us=slack;
        if(slack<=kSlackLowUs)++slack_late;
        if(++slack_samples<(short_window?kSlackShortTicks:kSlackWindowTicks))return;
        short_window=false;
        if(slack_min_us>kSlackTargetUs+kSlackDeadbandUs)catch_budget_us=slack_min_us-kSlackTargetUs;
        // Every tick of the window had to be waited for: this PC's clock runs ahead of the host's ticks by at least
        // the shortest wait. Take that out in one step (2 ms a window took seconds, with a hitch on every tick).
        else if(wait_min_us>kSlackLowUs)nudge(-(wait_min_us+kSlackTargetUs));
        else if(slack_late>=kSlackLateTicks)nudge(-kSlipStepUs); // ticks keep arriving after they are due
        slack_min_us=-1;slack_samples=slack_late=0;wait_min_us=-1;
    }
    std::function<void()> wake;
    int lan_port=-1;                 // tests only: -1 = default discovery port, 0 = any free port

    struct RosterEntry {std::string id,name;unsigned player=0;bool local=false,owner=false;};
    // Under the service mutex, compare the transport's four entries in
    // place. Input polling and the 1 ms service loop normally share exactly
    // the same roster. Only rebuild the owned strings and sync key on change.
    mutable std::vector<RosterEntry> cached_roster;
    mutable uint64_t roster_revision=0;
    uint64_t observed_revision=0;
    mutable std::string cached_key;
    const std::vector<RosterEntry>& roster_entries() const {
        auto refresh=[&](const auto& members){
            if(members.size()==cached_roster.size()&&std::equal(members.begin(),members.end(),cached_roster.begin(),
                [](const auto& m,const RosterEntry& r){
                    return m.player==r.player&&m.local==r.local&&m.owner==r.owner&&m.id==r.id&&m.name==r.name;
                }))return;
            cached_roster.clear();
            for(const auto& m:members)cached_roster.push_back({m.id,m.name,m.player,m.local,m.owner});
            ++roster_revision;
            cached_key.clear();
        };
        if(transport==Transport::Lan)refresh(lan.members());
#ifdef GDL_HAS_EOS
        else if(transport==Transport::Eos&&eos)refresh(eos->members());
#endif
        else refresh(std::array<RosterEntry,0>{});
        return cached_roster;
    }
    std::string member_name(const std::string& id) const {
        for(const auto& m:roster_entries())if(m.id==id)return m.name.empty()?"A player":m.name;
        const auto old=observed_members.find(id);
        return old!=observed_members.end()?old->second:std::string("A player");
    }
    std::string host_peer_id() const {
        for(const auto& m:roster_entries())if(m.owner)return m.id;
        return {};
    }
    int ping_ms(const std::string& id) const {
        const auto found=links.find(id);
        return found==links.end()||found->second.srtt<0?-1:int(found->second.srtt+0.5);
    }
    // Ticks of local input delay that keep a guest ahead of its round trip to the
    // host. Each probe already includes one UI frame of handling on both ends, the
    // same path an input and its authoritative tick take.
    std::uint64_t wanted_input_delay() const {
        if(hosting_unlocked())return kMinInputDelayTicks; // the host's own input needs no round trip
        const auto found=links.find(host_peer_id());
        if(found==links.end()||found->second.srtt<0)return kDefaultInputDelayTicks;
        // Round trip + jitter + the slack the clock follow keeps (kSlackTargetUs + deadband).
        const double budget_ms=found->second.srtt+2*found->second.rttvar+12.0;
        const auto ticks=std::uint64_t(budget_ms*kTicksPerSecond/1000.0)+1;
        return std::clamp<std::uint64_t>(ticks,1,kMaxInputDelayTicks);
    }
    void record_rtt(const std::string& peer,std::uint64_t sent,std::uint64_t now) {
        if(sent>now||now-sent>10000)return;
        auto& link=links[peer];
        const double sample=double(now-sent);
        if(link.srtt<0){link.srtt=sample;link.rttvar=sample/2;}
        else {
            link.rttvar=0.75*link.rttvar+0.25*std::abs(link.srtt-sample);
            link.srtt=0.875*link.srtt+0.125*sample;
        }
    }
    void send_probe(const std::string& peer,bool pong,std::uint64_t stamp) {
        transport_send(peer,encode_sync({pong?SyncMessage::Pong:SyncMessage::Ping,0,0,0,stamp}),false);
    }
    // Transport facade for the shared gameplay-sync handshake.
    std::string transport_room() const {
        if(transport==Transport::Lan)return lan.room_id();
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)return eos->lobby_id();
#endif
        return {};
    }
    bool transport_send(const std::string& peer,const std::vector<std::uint8_t>& bytes,bool reliable) {
        if(transport==Transport::Lan)return lan.send(peer,bytes,reliable);
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)return eos->send(peer,bytes,reliable);
#endif
        return false;
    }
    // Checkpoint chunks: may another one go to this peer now (LAN: its congestion window; EOS paces itself)?
    bool transport_bulk_ready(const std::string& peer) const {
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)return eos->bulk_ready();
#endif
        return transport!=Transport::Lan||lan.bulk_ready(peer);
    }
    std::size_t transport_unacknowledged(const std::string& peer) const {
        return transport==Transport::Lan?lan.unacknowledged(peer):0;
    }
    bool transport_kick(const std::string& peer) {
        if(transport==Transport::Lan)return lan.remove_member(peer);
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)return eos->remove_member(peer);
#endif
        return false;
    }
    void service_links(std::uint64_t now) {
        const auto& roster=roster_entries();
        for(auto it=links.begin();it!=links.end();)
            if(std::none_of(roster.begin(),roster.end(),[&](const RosterEntry& m){return m.id==it->first;}))it=links.erase(it);
            else ++it;
        if(now<next_ping_ms)return;
        next_ping_ms=now+kPingIntervalMs;
        const bool host=hosting_unlocked();
        for(const auto& m:roster)
            if(!m.local&&(host||m.owner))send_probe(m.id,false,now);
    }
    // Guests follow their measured round trip: raise the delay at once, lower it one
    // tick at a time after three seconds of headroom so a jittery link does not flap.
    void adapt_input_delay(std::uint64_t now) {
        if(!runtime.active()||runtime.host())return;
        const auto wanted=wanted_input_delay(),current=runtime.input_delay();
        if(backlog_ticks.load(std::memory_order_relaxed)>=2||(guest_blocked_us&&steady_us()-guest_blocked_us>100000))
            guest_stalled_ms=std::max<std::uint64_t>(1,now);
        const bool stall_echo=guest_stalled_ms&&now-guest_stalled_ms<kStallGraceMs;
        // The host had to fill this PC's input (it arrived too late): one more tick of delay
        // now, whatever the probes say, and no lowering for a while. Inputs sent into an outage arrive
        // late whatever the delay: more of it would not have saved them.
        if(const auto overrides=runtime.local_overrides();overrides>overrides_seen) {
            overrides_seen=overrides;
            if(stall_echo)return;
            override_hold_until=now+kOverrideHoldMs;
            if(current<kMaxInputDelayTicks)runtime.set_input_delay(current+1);
            delay_lower_since=0;delay_changed_ms=now;return;
        }
        if(wanted<current&&now<override_hold_until){delay_lower_since=0;return;}
        if(wanted>current) {
            if(stall_echo)return;   // a probe that sat in a stalled link is not the link's round trip
            runtime.set_input_delay(wanted);delay_lower_since=0;delay_changed_ms=now;
        } else if(wanted<current) {
            if(!delay_lower_since)delay_lower_since=now;
            else if(now-delay_lower_since>=1500&&now-delay_changed_ms>=500&&catch_budget_us==0) {
                runtime.set_input_delay(current-1);delay_changed_ms=now;
            }
        } else delay_lower_since=0;
    }
    void reset_session_tracking() {
        blocked_since=0;stall_notified=false;delay_lower_since=delay_changed_ms=0;timed_out.clear();
        fills.clear();overrides_seen=0;override_hold_until=0;input_heard.clear();kick_tries.clear();
        stamped_until=0;slack_min_us=-1;catch_budget_us=0;slack_samples=slack_late=0;clock_nudge_us.store(0,std::memory_order_relaxed);
        guest_stalled_ms=0;guest_blocked_us=0;wait_min_us=-1;backlog_ticks.store(0,std::memory_order_relaxed);
        caught_up.store(false,std::memory_order_relaxed);short_window=false;
        local_states.clear();host_states.clear();state_epoch=0;   // the resync counters live as long as the room (compare_states)
    }
    void mark_links_alive(std::uint64_t now) {
        for(const auto& m:roster_entries())if(!m.local)links[m.id].last_heard=now;
    }
    // Lockstep stalls on the slowest link: tell the party who it is waiting for, and
    // drop a player (or leave a host) that has gone silent instead of freezing forever.
    void service_watchdogs(std::uint64_t now) {
        if(!launched_||!runtime.active())return;
        if(syncing)return;
        // Filling a late guest keeps the game moving: that is lag, not a stall.
        if(blocked_since&&!stall_notified&&now-blocked_since>=kStallNoticeMs&&(!last_fill_ms||now-last_fill_ms>=500)) {
            std::string names;
            for(const auto& id:runtime.waiting_on())names+=(names.empty()?"":", ")+member_name(id);
            if(!names.empty()){notify("Waiting for "+names+"...",Kind::Warning);stall_notified=true;}
        }
        if(hosting_unlocked()) {
            const auto waiting=runtime.waiting_on();
            std::vector<std::string> stubborn;
            for(const auto& [id,player]:runtime_peers) {
                if(player==local_player_unlocked())continue;
                if(timed_out.count(id)) {
                    // Still seated: the removal failed (an Internet kick reports its error later, or not at all).
                    auto& tried=kick_tries[id];
                    if(now-tried.at<kKickRetryMs)continue;
                    tried.at=now;
                    if(++tried.count<=2)transport_kick(id);else stubborn.push_back(id);
                    continue;
                }
                const auto link=links.find(id);
                const bool silent=link!=links.end()&&link->second.last_heard&&now-link->second.last_heard>=kPeerTimeoutMs;
                // The probes are answered by the peer's network thread: a game that hung (or was stopped) behind a
                // healthy link would be filled for ever at a crawl. No input while the timeline waits on it = gone.
                auto& heard=input_heard[id];if(!heard)heard=now;
                const bool stuck=!silent&&std::find(waiting.begin(),waiting.end(),id)!=waiting.end()&&now-heard>=kInputTimeoutMs;
                if(!silent&&!stuck)continue;
                timed_out[id]=true;
                notify(member_name(id)+(stuck?" stopped responding":" lost connection"),Kind::LostConnection,member_name(id),member_slot(id));
                // Removing the member from the room neutralizes the slot without a resync.
                transport_kick(id);kick_tries[id]={now,0};
            }
            // The room would not let go of it: neutralize the seat in the host's ticks anyway, so play goes on.
            for(const auto& id:stubborn)if(runtime.disconnect(id))runtime_peers.erase(id);
        } else {
            // Host dropped this peer via its stubborn fallback (cleared our slot in authoritative active_players).
            if(!(runtime.active_players()&(1u<<runtime.local_player()))) {
                notify("Removed from the party",Kind::Warning);
                end_session("Removed from the party");
                return;
            }
            const auto link=links.find(host_peer_id());
            if(link!=links.end()&&link->second.last_heard&&now-link->second.last_heard>=kHostTimeoutMs) {
                notify("Lost connection to the host - session ended",Kind::Warning);
                end_session("Lost connection to the host");
            } else if(blocked_since&&now-blocked_since>=kHostStallMs) {
                notify("The host stopped responding - session ended",Kind::Warning);
                end_session("The host stopped responding");
            }
        }
    }
    void end_session(const std::string& reason) {
        sync_cancel();
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)eos->leave();
#endif
        if(transport==Transport::Lan)lan.leave();
        runtime.stop();runtime_peers.clear();outbound.clear();
        guest_seats.clear();apply_guest_seats();
        launched_=false;launch_request_=false;launch_waiting_=false;
        lan_start_announced_=false;ready_peers.clear();member_heroes.clear();reset_session_tracking();
        desync_resyncs=0;desync_room.clear();
        status=reason;
    }

    using Kind=MultiplayerNotification::Kind;
    void notify(std::string message,Kind kind=Kind::Info,std::string name={},int player=-1) {
        if(notifications.size()>=8)notifications.erase(notifications.begin());
        notifications.push_back({kind,std::move(message),std::move(name),player});
    }
    int member_slot(const std::string& id) const {
        for(const auto& m:roster_entries())if(m.id==id)return int(m.player);
        const auto old=observed_slots.find(id);
        return old!=observed_slots.end()?int(old->second):-1;
    }

    void observe_membership(std::uint64_t now) {
        std::string room,owner,owner_name;
        bool local_owner=false;
        if(transport==Transport::Lan)room=lan.room_id();
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)room=eos->lobby_id();
#endif
        const auto& roster=roster_entries();
        // Placeholder EOS names still need their three-second timer.
        if(room==observed_room&&observed_revision==roster_revision&&unnamed_since.empty())return;
        observed_revision=roster_revision;
        std::unordered_map<std::string,std::string> members;
        std::unordered_map<std::string,unsigned> slots;
        for(const auto& member:roster) {
            auto name=member.name.empty()?std::string("Player"):member.name.substr(0,63);
            for(auto& c:name)if(static_cast<unsigned char>(c)<32)c=' ';
            if(member.owner){owner=member.id;owner_name=name;local_owner=member.local;}
            if(!member.local){slots.emplace(member.id,member.player);members.emplace(member.id,std::move(name));}
        }
        if(room!=observed_room) {
            if(!room.empty())notify("Joined multiplayer lobby");
            else if(!observed_room.empty())notify("Left multiplayer lobby");
            observed_room=room;observed_owner=owner;
            observed_members=std::move(members);observed_slots=std::move(slots);unnamed_since.clear();
            return;
        }
        if(room.empty())return;
        // Sort names so simultaneous changes have stable display order.
        std::vector<MultiplayerNotification> changes;
        for(const auto& member:observed_members)
            if(!members.count(member.first)) {
                member_heroes.erase(member.first);
                if(unnamed_since.erase(member.first))continue;
                const auto slot=observed_slots.find(member.first);
                const bool dropped=timed_out.count(member.first)!=0;
                changes.push_back({dropped?Kind::LostConnection:Kind::Left,
                                   member.second+(dropped?" dropped out":" left the party"),member.second,
                                   slot!=observed_slots.end()?int(slot->second):-1});
            }
        bool joined_remote=false;
        for(auto& member:members) {
            const auto pending=unnamed_since.find(member.first);
            if(observed_members.count(member.first)&&pending==unnamed_since.end())continue;
            // A new EOS member shows an ID fragment until its name attribute arrives:
            // announce the real name, or the fragment after three seconds.
            if(placeholder_name(member.first,member.second)) {
                if(pending==unnamed_since.end()){unnamed_since.emplace(member.first,now);continue;}
                if(now-pending->second<3000)continue;
            }
            if(pending!=unnamed_since.end())unnamed_since.erase(pending);
            const auto slot=slots.find(member.first);
            joined_remote=true;
            changes.push_back({launched_?Kind::DroppedIn:Kind::Joined,member.second+(launched_?" dropped in":" joined the party"),
                               member.second,slot!=slots.end()?int(slot->second):-1});
        }
        std::sort(changes.begin(),changes.end(),[](const auto& x,const auto& y){return x.text<y.text;});
        for(auto& change:changes)notify(std::move(change.text),change.kind,std::move(change.name),change.player);
        if(!owner.empty()&&!observed_owner.empty()&&owner!=observed_owner) {
            if(local_owner)notify("You are now the host",Kind::Host);
            else {
                const auto slot=slots.find(owner);
                notify(owner_name+" is now the host",Kind::Host,owner_name,slot!=slots.end()?int(slot->second):-1);
            }
        }
        if(!owner.empty())observed_owner=owner;
        observed_members=std::move(members);observed_slots=std::move(slots);
        // Share existing local couch guests with newly joined pre-launch lobby members.
        if(joined_remote&&!launched_&&hosting_unlocked()&&!guest_seats.empty())broadcast_guest_seats();
    }

#include "multiplayer_live_sync.inc"
#include "multiplayer_guest_seats.inc"
    bool presence_watch=false;
    std::uint64_t presence_next_ms=0,presence_seen_ms=0;
    unsigned presence_generation=0;
    MultiplayerPresence presence;
    void service_presence(std::uint64_t now_ms) {
#ifdef GDL_HAS_EOS
        constexpr std::uint64_t kRefreshMs=10000,kRetryMs=60000,kStaleMs=90000;
        if(eos&&eos->search_generation()!=presence_generation) {
            presence_generation=eos->search_generation();presence_seen_ms=now_ms;
            MultiplayerPresence next;next.available=true;
            for(const auto& room:eos->rooms()) {
                next.players+=room.members;
                if(!room.compatible)continue;
                ++next.games;
                if(room.max_members==0||room.members<room.max_members)++next.joinable_games;
            }
            presence=next;
        }
        if(presence.available&&now_ms>presence_seen_ms+kStaleMs)presence=MultiplayerPresence{};
        if(!presence_watch||now_ms<presence_next_ms)return;
        // Only while no party is forming or running: never touch a room the player is in.
        const bool idle=!launched_&&!syncing&&!launch_waiting_&&!runtime.active()&&
            (transport==Transport::None||(transport==Transport::Lan&&lan.room_id().empty())||
             (transport==Transport::Eos&&eos&&eos->lobby_id().empty()));
        if(!idle)return;
        if(transport!=Transport::Eos||!eos) {
            presence_next_ms=now_ms+kRetryMs;
            const auto kept_status=status,kept_error=error;
            if(!ensure_eos()){status=kept_status;error=kept_error;return;} // offline fallback: stay hidden
            if(transport==Transport::Lan)lan.leave();
            transport=Transport::Eos;
            outbound.clear();runtime_peers.clear();ready_peers.clear();reset_session_tracking();
        }
        if(eos->busy()){presence_next_ms=now_ms+1000;return;}
        presence_next_ms=now_ms+kRefreshMs;
        eos->search();
#else
        (void)now_ms;
#endif
    }

    void pump_now(std::uint64_t now_ms) {
        last_pump_ms=now_ms;
        if(transport==Transport::Lan) {
            lan.tick(now_ms);
            if(!syncing)status=lan.status();
            // The host left or timed out: a guest cannot continue without it.
            if((launched_||runtime.active()||launch_waiting_)&&lan.room_id().empty()) {
                const auto reason=lan.status();
                end_session(reason.empty()?"The host ended the session":reason);
                notify("The host ended the session",Kind::Warning);
            }
            flush_outbound();
            for(const auto& packet:lan.take_packets())
                accept_packet(packet.from,packet.bytes);
            sync_pump(now_ms);
        }
#ifdef GDL_HAS_EOS
        if(eos&&(transport==Transport::Eos||eos->busy()||!eos->lobby_id().empty())) {
            eos->tick(now_ms);
            if(transport==Transport::Eos) {
                eos->set_in_game(launched_||syncing);
                if(!syncing)status=eos->status();
                flush_outbound();
                for(const auto& packet:eos->take_packets())
                    accept_packet(packet.from,packet.bytes);
                sync_pump(now_ms);
            }
        }
#endif
        service_presence(now_ms);
        service_links(now_ms);
        adapt_input_delay(now_ms);
        service_watchdogs(now_ms);
        observe_membership(now_ms);
        maintain_guest_seats();
        queue_outbound();
        flush_outbound();
    }

    // Service thread (start_network_thread): transports every ~2 ms.
    std::thread net_thread;
    std::atomic<bool> net_stop{false},net_running{false};
    std::function<std::uint64_t()> net_clock;

    std::optional<TickInputs> advance_slots_unlocked(std::uint64_t tick,const std::array<PadState,kPlayers>& local_pad) {
        const bool due=runtime.active()&&tick==runtime.next_tick();
        auto result=runtime.advance(tick,local_pad);
        if(!result&&due&&may_fill(last_pump_ms)) {
            result=runtime.advance(tick,local_pad,true);
            if(result)record_fills(runtime.last_filled(),last_pump_ms);
        }
        // Send this tick's input (guest) or authoritative tick (host) now, not at the next
        // UI pump: waiting for the pump added up to two frames per network hop.
        queue_outbound();
        flush_outbound();
        if(runtime.active()&&!runtime.host()) {
            if(result) {
                const auto waited=guest_blocked_us?steady_us()-guest_blocked_us:0;
                guest_blocked_us=0;
                if(wait_min_us<0||waited<wait_min_us)wait_min_us=waited;
                note_guest_take(tick);
            } else if(due&&!guest_blocked_us)guest_blocked_us=steady_us();
            publish_backlog();
        }
        if(result&&!runtime.last_filled()) {
            if(stall_notified)notify("Connection recovered",Kind::Recovered);
            blocked_since=0;stall_notified=false;
        } else if(due&&!blocked_since)blocked_since=std::max<std::uint64_t>(1,last_pump_ms);
        return result;
    }

    bool ensure_lan() {
        if(lan_open)return true;
        std::string detail;
        if(!lan.open(player_name,build_id,detail,lan_port<0?kLanDefaultPort:std::uint16_t(lan_port))) {
            error=detail;status=detail;return false;
        }
        lan_open=true;error.clear();return true;
    }

#ifdef GDL_HAS_EOS
    bool ensure_eos() {
        if(eos&&eos_attempted)return true;
        auto config=eos_config_path();
        // A per-user or GDL_EOS_CONFIG file overrides; otherwise use the shipped Game Client.
        if((config.empty()||!std::filesystem::is_regular_file(config))&&EosMultiplayer::has_builtin_config())
            config.clear();
        else if(config.empty()||!std::filesystem::is_regular_file(config)) {
            error="Internet multiplayer needs an EOS configuration file at "+config.string()+
                  " (or set GDL_EOS_CONFIG).";
            status=error;return false;
        }
        eos=std::make_unique<EosMultiplayer>();
        eos_attempted=true;
        std::string detail;
        if(!eos->open(config,player_name,build_id,detail)) {
            error=detail;status=detail;eos.reset();eos_attempted=false;return false;
        }
        error.clear();return true;
    }
#else
    bool ensure_eos() {
        error="This build does not include Epic Online Services.";
        status=error;return false;
    }
#endif

    std::vector<MultiplayerPeer> peers() const {
        std::vector<MultiplayerPeer> result;
        if(transport==Transport::Lan) {
            for(const auto& member:lan.members())
                result.push_back({member.id,member.player,member.owner});
        }
#ifdef GDL_HAS_EOS
        else if(transport==Transport::Eos&&eos) {
            for(const auto& member:eos->members())
                result.push_back({member.id,member.player,member.owner});
        }
#endif
        return result;
    }

    unsigned local_player_unlocked() const {
        if(transport==Transport::Lan)return lan.local_player();
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)return eos->local_player();
#endif
        return 0;
    }

    bool hosting_unlocked() const {
        if(transport==Transport::Lan)return lan.hosting();
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)return eos->hosting();
#endif
        return false;
    }

    bool initialize_runtime() {
        if(runtime.active())return true;
        auto roster=peers();
        if(roster.empty()) {
            status="Waiting for the room roster...";
            return false;
        }
        std::string detail;
        const bool ok=hosting_unlocked()
            ?runtime.begin_host(roster,local_player_unlocked(),kMinInputDelayTicks,&detail)
            :runtime.begin_client(roster,local_player_unlocked(),std::max(wanted_input_delay(),kDefaultInputDelayTicks),&detail);
        if(!ok) {
            error=detail;status=detail;return false;
        }
        for(const auto& peer:roster)runtime_peers.emplace(peer.id,peer.player);
        apply_guest_seats();   // local guests keep their seats in every epoch
        reset_session_tracking();mark_links_alive(last_pump_ms);
        error.clear();return true;
    }

    // Host: may the tick go ahead without the players still missing?
    bool may_fill(std::uint64_t now) {
        if(!runtime.active()||!runtime.host()||syncing||!blocked_since||now<blocked_since+kFillGraceMs)return false;
        const auto missing=runtime.waiting_on();
        if(missing.empty())return false;
        for(const auto& id:missing) {
            auto& times=fills[id];
            while(!times.empty()&&now-times.front()>kFillWindowMs)times.pop_front();
            const auto link=links.find(id);
            const bool silent=link!=links.end()&&link->second.last_heard&&now>=link->second.last_heard+kSilentFillMs;
            if(times.size()>=kFillBudget&&!silent)return false;
        }
        return true;
    }
    void record_fills(std::uint16_t filled,std::uint64_t now) {
        for(unsigned player=0;player<kPlayers;++player) {
            if(!(filled&(1u<<player)))continue;
            const auto id=runtime.peer_for_player(player);
            if(id.empty())continue;
            fills[id].push_back(now);last_fill_ms=std::max<std::uint64_t>(1,now);
            auto& noticed=lag_noticed[id];
            if(!noticed||now-noticed>=kLagNoticeMs) {
                noticed=now;
                notify(member_name(id)+"'s connection is lagging",Kind::Warning,member_name(id),member_slot(id));
            }
        }
    }
    // State sample on the wire: rides as the payload of a SyncMessage::Input packet (which carries the epoch), so
    // it needs no new sync message kind. 40 bytes: "GDLH", version 2, three zero bytes, tick, exec hash, game hash,
    // whole-memory hash.
    static std::vector<std::uint8_t> encode_state(const StateSample& sample) {
        std::vector<std::uint8_t> out{'G','D','L','H',2,0,0,0};
        for(const auto value:{sample.tick,sample.exec,sample.game,sample.ram})
            for(unsigned i=0;i<8;++i)out.push_back(std::uint8_t(value>>(8*i)));
        return out;
    }
    static bool is_state_packet(const std::vector<std::uint8_t>& bytes) {
        return bytes.size()==40&&bytes[0]=='G'&&bytes[1]=='D'&&bytes[2]=='L'&&bytes[3]=='H'&&bytes[4]==2&&
            !bytes[5]&&!bytes[6]&&!bytes[7];
    }
    static StateSample decode_state(const std::vector<std::uint8_t>& bytes) {
        StateSample sample;std::size_t at=8;
        for(auto* value:{&sample.tick,&sample.exec,&sample.game,&sample.ram})
            for(unsigned i=0;i<8;++i)*value|=std::uint64_t(bytes[at++])<<(8*i);
        return sample;
    }
    void state_epoch_check() {
        if(state_epoch==sync_epoch)return;
        local_states.clear();host_states.clear();state_epoch=sync_epoch;
    }
    static void keep_state(std::deque<StateSample>& samples,const StateSample& sample) {
        samples.push_back(sample);
        while(samples.size()>kStateSamples)samples.pop_front();
    }
    void report_state(const StateSample& sample) {
        if(!runtime.active()||syncing||!launched_)return;
        state_epoch_check();
        if(runtime.host()) {
            if(applied_members.size()<2)return;   // nobody to tell
            outbound.push_back({std::string(),encode_state(sample),true,true});
            flush_outbound();
            return;
        }
        keep_state(local_states,sample);
        compare_states(last_pump_ms);
    }
    void receive_state(const std::string& peer,std::uint64_t epoch,const std::vector<std::uint8_t>& bytes,std::uint64_t now) {
        if(hosting_unlocked()||syncing||!launched_||!runtime.active()||runtime.host()||epoch!=sync_epoch||peer!=owner_id())return;
        state_epoch_check();
        keep_state(host_states,decode_state(bytes));
        compare_states(now);
    }
    void compare_states(std::uint64_t now) {
        std::optional<std::pair<StateSample,StateSample>> diverged;
        std::optional<std::uint64_t> settled;
        for(const auto& mine:local_states) {
            for(const auto& theirs:host_states) {
                if(mine.tick!=theirs.tick)continue;
                settled=mine.tick;
                if((mine.exec!=theirs.exec||mine.game!=theirs.game||memory_differs(mine,theirs))&&!diverged)diverged.emplace(mine,theirs);
            }
        }
        if(!settled)return;
        if(const auto room=transport_room();room!=desync_room){desync_room=room;desync_resyncs=0;desync_resync_ms=desync_last_ms=0;}
        if(!diverged&&desync_resyncs&&now>=std::max(desync_resync_ms,desync_last_ms)+kDesyncCleanMs) {
            std::fprintf(stderr,"Multiplayer: in sync for a minute after %u resynchronization(s)\n",desync_resyncs);std::fflush(stderr);
            desync_resyncs=0;
        }
        // GDL_PARTY_TEST (tools/net/party_test.py): a line for every compared sample, so a clean run is evidence too.
        static const bool trace=std::getenv("GDL_PARTY_TEST")!=nullptr;
        if(trace&&!diverged){std::fprintf(stderr,"Multiplayer: in sync with the host at tick %llu\n",static_cast<unsigned long long>(*settled));std::fflush(stderr);}
        const auto drop=[&](std::deque<StateSample>& samples){
            while(!samples.empty()&&samples.front().tick<=*settled)samples.pop_front();
        };
        drop(local_states);drop(host_states);
        if(!diverged)return;
        const auto& [mine,theirs]=*diverged;
        const bool state_differs=mine.game!=theirs.game||memory_differs(mine,theirs);
        if(!state_differs&&exec_only_logged++>=5)return;   // keep the log readable
        ++desyncs_seen;
        const char* what=mine.game!=theirs.game?(mine.exec!=theirs.exec?"execution and game state differ":"game state (player records / game words) differs")
                         :mine.exec!=theirs.exec?"execution (program counter / instruction or cycle count) differs"
                         :"guest memory outside the player records differs";
        std::fprintf(stderr,"Multiplayer: OUT OF SYNC with the host at tick %llu (epoch %llx): %s; local exec %016llx game %016llx memory %016llx, host exec %016llx game %016llx memory %016llx\n",
                     static_cast<unsigned long long>(mine.tick),static_cast<unsigned long long>(sync_epoch),what,
                     static_cast<unsigned long long>(mine.exec),static_cast<unsigned long long>(mine.game),static_cast<unsigned long long>(mine.ram),
                     static_cast<unsigned long long>(theirs.exec),static_cast<unsigned long long>(theirs.game),static_cast<unsigned long long>(theirs.ram));
        std::fflush(stderr);
        // A difference in the game's state or anywhere in its memory pauses the party: memory that differs is a
        // divergence that reaches play sooner or later, and one checkpoint now is cheaper than a visible split. An
        // execution-only difference (same memory) is logged; if it matters, memory follows at a later sample.
        if(!state_differs)return;
        desync_last_ms=std::max<std::uint64_t>(1,now);
        if(desync_resyncs>=kDesyncLeaveAfter) {
            // Every resync came straight back: this PC cannot play the host's game. Leave rather than show this player
            // a different game; the host goes on with the others and the player can drop in again.
            std::fprintf(stderr,"Multiplayer: still out of sync after %u resynchronizations; leaving the party\n",desync_resyncs);
            std::fflush(stderr);
            notify("Could not stay in sync with the host - left the party",Kind::Warning);
            end_session("Out of sync with the host");
            return;
        }
        const auto gap=kDesyncGapsMs[std::min<std::size_t>(desync_resyncs,std::size(kDesyncGapsMs)-1)];
        if(desync_resyncs&&now<desync_resync_ms+gap)return;   // back off
        const auto owner=owner_id();
        if(owner.empty())return;
        ++desync_resyncs;desync_resync_ms=std::max<std::uint64_t>(1,now);
        notify("Out of sync with the host - resynchronizing",Kind::Warning);
        // The guest side of a roster change (sync_pump): stop this epoch and ask the owner for its checkpoint.
        // The owner answers a kRequestStopped Request of the running epoch with a fresh sync for the whole party.
        local_states.clear();host_states.clear();
        sync_started=now;send_request(owner,now);
        syncing=true;sync_guest_ready=sync_have_begin=false;runtime.stop();
    }
    void queue_outbound() {
        auto packets=runtime.take_outbound();
        outbound.insert(outbound.end(),std::make_move_iterator(packets.begin()),
                        std::make_move_iterator(packets.end()));
    }

    // Sends immediately; only packets the transport refused stay queued. Receivers
    // ignore duplicates, and the cap bounds the queue for a peer that is going away.
    void flush_outbound() {
        std::vector<MultiplayerPacket> failed;
        for(auto& packet:outbound) {
            bool sent=false;
            // Every input carries its epoch so a checkpoint never mixes timelines.
            const auto wrapped=encode_sync({SyncMessage::Input,sync_epoch,0,0,0,packet.bytes});
            if(transport==Transport::Lan) {
                sent=packet.broadcast?lan.broadcast(wrapped,packet.reliable)
                                     :lan.send(packet.peer,wrapped,packet.reliable);
            }
#ifdef GDL_HAS_EOS
            else if(transport==Transport::Eos&&eos) {
                sent=packet.broadcast?eos->broadcast(wrapped,packet.reliable)
                                     :eos->send(packet.peer,wrapped,packet.reliable);
            }
#endif
            if(!sent&&packet.reliable)failed.push_back(std::move(packet));
        }
        if(failed.size()>kMaxOutbound)failed.erase(failed.begin(),failed.end()-std::ptrdiff_t(kMaxOutbound));
        outbound.swap(failed);
        if(!outbound.empty())status="Retrying network input...";
    }

    void accept_packet(const std::string& peer,const std::vector<std::uint8_t>& bytes) {
        links[peer].last_heard=last_pump_ms;
        if(const auto decoded=decode_sync(bytes)) {
            if(decoded->kind==SyncMessage::Input&&is_state_packet(decoded->payload)) {
                receive_state(peer,decoded->epoch,decoded->payload,last_pump_ms);
                return;
            }
            if(decoded->kind==SyncMessage::Input)woke=true;
        if(decoded->kind==SyncMessage::Ping)send_probe(peer,true,decoded->hash);
            else if(decoded->kind==SyncMessage::Pong)record_rtt(peer,decoded->hash,last_pump_ms);
            else sync_packet(peer,*decoded,last_pump_ms);
            return;
        }
        if(transport!=Transport::Lan)return;
        // LAN pre-launch start barrier (raw control packets).
        if(same_control(bytes,kStartRequestPacket)) {
            // Only the room's owner asks for a start: another guest's packet must not latch this PC as ready
            // (send_ready would then never answer the host's real request).
            if(!hosting_unlocked()&&peer==host_peer_id())send_ready();
            return;
        }
        if(starts_with_control(bytes,kStartReadyPacket)) {
            // Same bound as every other hero (receive_member_hero): an oversized one would overflow the seat table's
            // 16-bit size in Resume.
            receive_member_hero(peer,{bytes.begin()+std::ptrdiff_t(kStartReadyPacket.size()),bytes.end()});
            if(hosting_unlocked()&&launch_waiting_) {
                ready_peers[peer]=true;
                maybe_begin();
            }
            return;
        }
        if(starts_with_control(bytes,kStartBeginPacket)) {
            // Only the room's owner starts the party: another guest's packet must not launch this PC.
            if(!hosting_unlocked()&&peer==host_peer_id()&&initialize_runtime()) {
                // The party's seat table (docs/save_game.md): every hero, before anyone presses Start.
                const std::vector<std::uint8_t> table(bytes.begin()+std::ptrdiff_t(kStartBeginPacket.size()),bytes.end());
                if(!table.empty()&&seat_sink)seat_sink(table);
                publish_launch();
            }
            return;
        }
    }

    void send_control(const std::vector<std::uint8_t>& bytes,bool broadcast) {
        if(transport==Transport::Lan) {
            if(broadcast)lan.broadcast(bytes,true);
            else lan.send(lan_peer_id(lan.room_id(),0),bytes,true);
        }
#ifdef GDL_HAS_EOS
        else if(transport==Transport::Eos&&eos) {
            if(broadcast)eos->broadcast(bytes,true);
            else {
                for(const auto& member:eos->members())if(member.owner) {
                    eos->send(member.id,bytes,true);
                    break;
                }
            }
        }
#endif
    }

    void send_ready() {
        if(launched_||launch_waiting_)return;
        std::vector<std::uint8_t> ready(kStartReadyPacket.begin(),kStartReadyPacket.end());
        ready.insert(ready.end(),local_hero.begin(),local_hero.end());   // this PC's hero for the seat table
        send_control(ready,false);
        launch_waiting_=true;lan_start_announced_=true;
        status="Ready - waiting for the host...";
    }

    void publish_launch() {
        launched_=true;launch_waiting_=false;launch_request_=true;
        lan_start_announced_=true;
        // LAN start barrier: epoch 0 is the running epoch; later joins rebase from it.
        sync_authority=owner_id();applied_roster_key=roster_key();applied_members.clear();sync_settled_ms=last_pump_ms;
        for(const auto& m:roster_entries())applied_members.emplace(m.id,m.player);
        status="Multiplayer session started";
    }

    void maybe_begin() {
        if(!hosting_unlocked()||!launch_waiting_)return;

        const auto roster=peers();
        const bool everybody_ready=std::all_of(roster.begin(),roster.end(),[&](const MultiplayerPeer& peer){
            return peer.player==0||ready_peers.count(peer.id)!=0;
        });
        if(!everybody_ready)return;
        if(!initialize_runtime())return;
        std::vector<std::uint8_t> begin(kStartBeginPacket.begin(),kStartBeginPacket.end());
        const auto table=seat_table();
        begin.insert(begin.end(),table.begin(),table.end());
        send_control(begin,true);
        if(seat_sink)seat_sink(table);
        publish_launch();
    }

};

std::string network_build_id(const std::string& fallback) {
#if defined(_WIN32)
    constexpr const char* os="windows";
#elif defined(__APPLE__)
    constexpr const char* os="macos";
#elif defined(__linux__)
    constexpr const char* os="linux";
#else
    constexpr const char* os="other";
#endif
#if defined(__x86_64__)||defined(_M_X64)
    constexpr const char* arch="x64";
#elif defined(__aarch64__)||defined(_M_ARM64)
    constexpr const char* arch="arm64";
#else
    constexpr const char* arch="other";
#endif
#ifdef GDL_NET_SOURCE_ID
    std::string source=GDL_NET_SOURCE_ID;
    (void)fallback;
#else
    std::string source=fallback.empty()?std::string("unknown"):fallback;
#endif
    std::string id="GDL r"+std::to_string(kNetworkRulesVersion)+" "+os+"-"+arch+" ";
    if(id.size()+source.size()>128)source.resize(128-id.size());   // LAN refuses longer IDs
    return id+source;
}

MultiplayerService::MultiplayerService(std::string build_id):impl_(std::make_unique<Impl>()) {
    impl_->build_id=network_build_id(build_id);
}
namespace {
// The service the game runs (Platform's one instance, registered by start_network_thread): where the
// simulation thread's state samples go. Tests call MultiplayerService::report_state directly.
std::mutex g_state_reporter_mutex;
MultiplayerService* g_state_reporter=nullptr;
}
void report_state_hash(std::uint64_t tick,std::uint64_t exec_hash,std::uint64_t game_hash,std::uint64_t ram_hash) {
    std::lock_guard lock(g_state_reporter_mutex);
    if(g_state_reporter)g_state_reporter->report_state(tick,exec_hash,game_hash,ram_hash);
}
void MultiplayerService::report_state(std::uint64_t tick,std::uint64_t exec_hash,std::uint64_t game_hash,std::uint64_t ram_hash) {
    std::lock_guard lock(impl_->mutex);
    impl_->report_state({tick,exec_hash,game_hash,ram_hash});
}
MultiplayerService::~MultiplayerService() {
    {std::lock_guard lock(g_state_reporter_mutex);if(g_state_reporter==this)g_state_reporter=nullptr;}
    impl_->net_stop.store(true,std::memory_order_release);
    if(impl_->net_thread.joinable())impl_->net_thread.join();
}

void MultiplayerService::set_local_hero(std::vector<std::uint8_t> hero) {
    std::lock_guard lock(impl_->mutex);
    impl_->local_hero=std::move(hero);
}
void MultiplayerService::set_seat_table_sink(std::function<void(const std::vector<std::uint8_t>&)> sink) {
    std::lock_guard lock(impl_->mutex);
    impl_->seat_sink=std::move(sink);
}
void MultiplayerService::set_player_name(std::string name) {
    std::lock_guard lock(impl_->mutex);
    auto next=trimmed(std::move(name));
    if(next.empty())next="Player";
    if(next.size()>63)next.resize(63);
    if(next==impl_->player_name)return;
    impl_->player_name=std::move(next);
    // Open transports take the new name for the rooms and lobbies made or joined from now on.
    impl_->lan.set_player_name(impl_->player_name);
#ifdef GDL_HAS_EOS
    if(impl_->eos)impl_->eos->set_player_name(impl_->player_name);
#endif
    impl_->status="Player name updated";
}

std::string MultiplayerService::player_name() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->player_name;
}

bool MultiplayerService::host_lan() {
    std::lock_guard lock(impl_->mutex);
    if(!impl_->ensure_lan())return false;
    if(impl_->transport==Impl::Transport::Lan&&!impl_->lan.room_id().empty())return false;
    impl_->sync_cancel();
#ifdef GDL_HAS_EOS
    if(impl_->transport==Impl::Transport::Eos&&impl_->eos)impl_->eos->leave();
#endif
    impl_->transport=Impl::Transport::Lan;
    impl_->runtime.stop();impl_->runtime_peers.clear();impl_->outbound.clear();
    impl_->launched_=false;impl_->launch_request_=false;impl_->launch_waiting_=false;
    impl_->lan_start_announced_=false;impl_->ready_peers.clear();impl_->member_heroes.clear();impl_->reset_session_tracking();
    return impl_->lan.host();
}

bool MultiplayerService::search_lan() {
    std::lock_guard lock(impl_->mutex);
    if(!impl_->ensure_lan())return false;
    if(impl_->transport==Impl::Transport::Lan&&!impl_->lan.room_id().empty())return false;
    impl_->sync_cancel();
#ifdef GDL_HAS_EOS
    if(impl_->transport==Impl::Transport::Eos&&impl_->eos)impl_->eos->leave();
#endif
    impl_->transport=Impl::Transport::Lan;
    impl_->runtime.stop();impl_->runtime_peers.clear();impl_->outbound.clear();
    impl_->launched_=false;impl_->launch_request_=false;impl_->launch_waiting_=false;
    impl_->lan_start_announced_=false;impl_->ready_peers.clear();impl_->member_heroes.clear();impl_->reset_session_tracking();
    return impl_->lan.search();
}

bool MultiplayerService::host_eos(const std::string& room_name) {
    std::lock_guard lock(impl_->mutex);
#ifdef GDL_HAS_EOS
    if(!impl_->ensure_eos())return false;
    if(impl_->transport==Impl::Transport::Eos&&impl_->eos&&!impl_->eos->lobby_id().empty())return false;
    impl_->sync_cancel();
    if(impl_->transport==Impl::Transport::Lan)impl_->lan.leave();
    impl_->transport=Impl::Transport::Eos;
    impl_->runtime.stop();impl_->runtime_peers.clear();impl_->outbound.clear();
    impl_->launched_=false;impl_->launch_request_=false;impl_->launch_waiting_=false;
    impl_->lan_start_announced_=false;impl_->ready_peers.clear();impl_->member_heroes.clear();impl_->reset_session_tracking();
    return impl_->eos->host(room_name);
#else
    return impl_->ensure_eos();
#endif
}

bool MultiplayerService::search_eos() {
    std::lock_guard lock(impl_->mutex);
#ifdef GDL_HAS_EOS
    if(!impl_->ensure_eos())return false;
    if(impl_->transport==Impl::Transport::Eos)return impl_->eos->search();
    impl_->sync_cancel();
    if(impl_->transport==Impl::Transport::Lan)impl_->lan.leave();
    impl_->transport=Impl::Transport::Eos;
    impl_->runtime.stop();impl_->runtime_peers.clear();impl_->outbound.clear();
    impl_->launched_=false;impl_->launch_request_=false;impl_->launch_waiting_=false;
    impl_->lan_start_announced_=false;impl_->ready_peers.clear();impl_->member_heroes.clear();impl_->reset_session_tracking();
    return impl_->eos->search();
#else
    return impl_->ensure_eos();
#endif
}

bool MultiplayerService::join(const std::string& room_id) {
    std::lock_guard lock(impl_->mutex);
    if(impl_->transport==Impl::Transport::Lan)return impl_->lan.join(room_id);
#ifdef GDL_HAS_EOS
    if(impl_->transport==Impl::Transport::Eos&&impl_->eos)return impl_->eos->join(room_id);
#endif
    impl_->status="Search for a room before joining";
    return false;
}

bool MultiplayerService::quick_join() {
    std::lock_guard lock(impl_->mutex);
#ifdef GDL_HAS_EOS
    // Never from inside a party: Quick Join is for a player on the title with nothing open.
    if(impl_->launched_||impl_->syncing||impl_->runtime.active()||
       (impl_->transport==Impl::Transport::Eos&&impl_->eos&&!impl_->eos->lobby_id().empty())) {
        impl_->status="Leave the current party before Quick Join";return false;
    }
    if(impl_->transport!=Impl::Transport::Eos||!impl_->eos) {
        // The title's census had no answer yet: search now; the room list fills in shortly.
        if(!impl_->ensure_eos()){impl_->status="Online play is not available right now";return false;}
        if(impl_->transport==Impl::Transport::Lan)impl_->lan.leave();
        impl_->transport=Impl::Transport::Eos;
        impl_->outbound.clear();impl_->runtime_peers.clear();impl_->ready_peers.clear();impl_->member_heroes.clear();impl_->reset_session_tracking();
        impl_->eos->search();
        impl_->status="No open online games right now - searching";return false;
    }
    const EosRoom* best=nullptr;
    for(const auto& room:impl_->eos->rooms()) {
        if(!room.compatible||room.members>=room.max_members||room.id.empty())continue;
        if(!best){best=&room;continue;}
        const bool a=room.ping_ms>=0,b=best->ping_ms>=0;
        if(a!=b){if(a)best=&room;continue;}               // measured beats unmeasured
        if(a&&room.ping_ms!=best->ping_ms){if(room.ping_ms<best->ping_ms)best=&room;continue;}
        if(room.members<best->members)best=&room;         // tie: the emptier room
    }
    if(!best) {
        if(!impl_->eos->busy())impl_->eos->search();
        impl_->status="No open online games right now - searching";return false;
    }
    const std::string id=best->id,name=best->name;const int ping=best->ping_ms;
    std::printf("Quick Join: %s (%s, %d ms)\n",id.c_str(),name.c_str(),ping);std::fflush(stdout);
    if(!impl_->eos->join(id)) {
        const auto& reason=impl_->eos->status();
        impl_->status=reason.empty()?"That game could not be joined - try again":reason;
        if(!impl_->eos->busy())impl_->eos->search();
        return false;
    }
    impl_->status="Joining "+(name.empty()?std::string("a public game"):name)+"...";
    return true;
#else
    impl_->status="Online play is not available in this build";
    return false;
#endif
}

bool MultiplayerService::join_endpoint(const std::string& endpoint) {
    std::lock_guard lock(impl_->mutex);
    if(!impl_->ensure_lan())return false;
    // Same transport switch as search_lan: leave an Internet lobby and drop its session state,
    // so a stale EOS lobby or runtime does not stay attached to the new LAN room.
    if(impl_->transport==Impl::Transport::Eos) {
        impl_->sync_cancel();
#ifdef GDL_HAS_EOS
        if(impl_->eos)impl_->eos->leave();
#endif
        impl_->runtime.stop();impl_->runtime_peers.clear();impl_->outbound.clear();
        impl_->launched_=false;impl_->launch_request_=false;impl_->launch_waiting_=false;
        impl_->lan_start_announced_=false;impl_->ready_peers.clear();impl_->reset_session_tracking();
    }
    impl_->transport=Impl::Transport::Lan;
    return impl_->lan.join(endpoint);
}

bool MultiplayerService::launch() {
    std::lock_guard lock(impl_->mutex);
    if(!impl_->hosting_unlocked()||impl_->launched_||impl_->launch_waiting_||impl_->syncing)return false;
    // Every start goes through one checkpoint from the host, LAN as well as Internet: PCs that
    // sat on the title for different times hold different machine states (attract timers,
    // random seed), and lockstep from different states shows each player a different game.
    if(impl_->transport==Impl::Transport::Lan&&!impl_->lan.start())return false; // in-game flag for LAN browsers
    if(impl_->transport==Impl::Transport::Lan
#ifdef GDL_HAS_EOS
       ||(impl_->transport==Impl::Transport::Eos&&impl_->eos)
#endif
      ) {
        impl_->sync_begin(impl_->last_pump_ms);
        return true;
    }
    impl_->ready_peers.clear();impl_->launch_waiting_=true;
    // A failed start must not leave launch_waiting_ set: launch() would refuse every retry.
    if(impl_->transport==Impl::Transport::Lan&&!impl_->lan.start()){impl_->launch_waiting_=false;return false;}
#ifdef GDL_HAS_EOS
    if(impl_->transport==Impl::Transport::Eos&&impl_->eos)
        impl_->eos->broadcast(
            std::vector<std::uint8_t>(kStartRequestPacket.begin(),kStartRequestPacket.end()),true);
#endif
    impl_->status="Waiting for players...";
    impl_->maybe_begin();
    return true;
}

void MultiplayerService::leave() {
    std::lock_guard lock(impl_->mutex);
    impl_->sync_cancel();
    if(impl_->transport==Impl::Transport::Lan)impl_->lan.leave();
#ifdef GDL_HAS_EOS
    if(impl_->transport==Impl::Transport::Eos&&impl_->eos)impl_->eos->leave();
#endif
    impl_->runtime.stop();
    impl_->runtime_peers.clear();
    impl_->guest_seats.clear();impl_->apply_guest_seats();
    impl_->outbound.clear();impl_->launched_=false;impl_->launch_request_=false;
    impl_->launch_waiting_=false;impl_->lan_start_announced_=false;impl_->ready_peers.clear();
    impl_->reset_session_tracking();
    impl_->desync_resyncs=0;impl_->desync_room.clear();
    impl_->status="Left multiplayer room";
}

void MultiplayerService::close() {
    std::lock_guard lock(impl_->mutex);
    impl_->sync_cancel();
    impl_->lan.close();
#ifdef GDL_HAS_EOS
    if(impl_->eos)impl_->eos->close();
#endif
    impl_->guest_seats.clear();impl_->apply_guest_seats();
    impl_->lan_open=false;impl_->transport=Impl::Transport::None;
    impl_->runtime.stop();impl_->outbound.clear();
    impl_->runtime_peers.clear();
    impl_->launched_=false;impl_->launch_request_=false;
    impl_->launch_waiting_=false;impl_->lan_start_announced_=false;impl_->ready_peers.clear();
    impl_->reset_session_tracking();
    impl_->desync_resyncs=0;impl_->desync_room.clear();
}

void MultiplayerService::pump(std::uint64_t now_ms) {
    if(impl_->net_running.load(std::memory_order_acquire))return; // the service thread pumps
    std::function<void()> wake;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->pump_now(now_ms);impl_->stamp_arrivals();
        if(std::exchange(impl_->woke,false))wake=impl_->wake;
    }
    if(wake)wake();
}

void MultiplayerService::start_network_thread(std::function<std::uint64_t()> clock_ms) {
    if(!clock_ms||impl_->net_running.exchange(true))return;
#ifdef _WIN32
    if(std::getenv("GDL_PARTY_TEST")) {
        // Party test: where an access violation happened (addresses relative to the executable, for llvm-nm).
        AddVectoredExceptionHandler(1,[](EXCEPTION_POINTERS *info)->LONG {
            static std::atomic<int> shown{0};
            if(info->ExceptionRecord->ExceptionCode==EXCEPTION_ACCESS_VIOLATION&&shown.fetch_add(1)<4) {
                const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
                void *frames[24];const USHORT n=CaptureStackBackTrace(0,24,frames,nullptr);
                std::fprintf(stderr,"PARTY TEST FAULT thread %lu rip exe+%llx address %llx stack",GetCurrentThreadId(),
                    static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress)-base),
                    static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]));
                for(USHORT i=0;i<n;++i)std::fprintf(stderr," %llx",static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(frames[i])-base));
                std::fputc(10,stderr);std::fflush(stderr);
            }
            return EXCEPTION_CONTINUE_SEARCH;
        });
    }
#endif
    {std::lock_guard lock(g_state_reporter_mutex);g_state_reporter=this;}
    impl_->net_clock=std::move(clock_ms);
    impl_->net_thread=std::thread([impl=impl_.get()]{
        gdl::perf::name_thread("network");
#ifdef _WIN32
        // A high-resolution waitable timer: sleep_for(1 ms) can wake only every 15.6 ms.
        HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,0x00000002u/*HIGH_RESOLUTION*/,TIMER_ALL_ACCESS);
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
#endif
        while(!impl->net_stop.load(std::memory_order_acquire)) {
            std::function<void()> wake;
            bool idle=true,playing=false;
            {
                std::lock_guard lock(impl->mutex);
                impl->pump_now(impl->net_clock());impl->stamp_arrivals();
                if(std::exchange(impl->woke,false))wake=impl->wake;
                idle=impl->transport==Impl::Transport::None||impl->transport_room().empty();
                playing=impl->runtime.active();
            }
            if(wake)wake();
            // In a game every millisecond here is input latency on both hops: 1 ms.
            const auto pause=std::chrono::milliseconds(idle?16:playing?1:2);
#ifdef _WIN32
            if(timer) {
                LARGE_INTEGER due;due.QuadPart=-std::chrono::duration_cast<std::chrono::nanoseconds>(pause).count()/100;
                if(SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)){WaitForSingleObject(timer,INFINITE);continue;}
            }
#endif
            std::this_thread::sleep_for(pause);
        }
#ifdef _WIN32
        if(timer)CloseHandle(timer);
#endif
    });
}

void MultiplayerService::set_network_wake(std::function<void()> wake) {
    std::lock_guard lock(impl_->mutex);
    impl_->wake=std::move(wake);
}

std::vector<MultiplayerNotification> MultiplayerService::take_notifications() {
    std::lock_guard lock(impl_->mutex);
    std::vector<MultiplayerNotification> result;
    result.swap(impl_->notifications);
    return result;
}

bool MultiplayerService::take_launch_request() {
    std::lock_guard lock(impl_->mutex);
    const bool result=impl_->launch_request_;
    impl_->launch_request_=false;
    return result;
}

MultiplayerServiceSnapshot MultiplayerService::snapshot() const {
    std::lock_guard lock(impl_->mutex);
    MultiplayerServiceSnapshot result;
    result.player_name=impl_->player_name;
    result.status=impl_->status;
    result.lan_available=true;
#ifdef GDL_HAS_EOS
    result.eos_available=true;
#else
    result.eos_available=false;
#endif
    result.hosting=impl_->hosting_unlocked();
    result.in_game=impl_->launched_||impl_->syncing;
    result.input_delay_ticks=unsigned(impl_->runtime.input_delay());
    if(impl_->transport==Impl::Transport::Lan) {
        result.room_id=impl_->lan.room_id();
        result.busy=impl_->syncing;
        for(const auto& room:impl_->lan.rooms())
            result.rooms.push_back({room.id,room.name,room.members,room.max_members,room.compatible,true,room.in_progress,room.ping_ms});
        for(const auto& member:impl_->lan.members())
            result.members.push_back({member.id,member.name,member.player,member.local,member.owner,
                                      member.local?-1:impl_->ping_ms(member.id)});
    }
#ifdef GDL_HAS_EOS
    if(impl_->transport==Impl::Transport::Eos&&impl_->eos) {
        result.room_id=impl_->eos->lobby_id();
        result.busy=impl_->eos->busy()||impl_->syncing;
        for(const auto& room:impl_->eos->rooms())
            result.rooms.push_back({room.id,room.name,room.members,room.max_members,room.compatible,false,room.in_progress,room.ping_ms});
        for(const auto& member:impl_->eos->members())
            result.members.push_back({member.id,member.name,member.player,member.local,member.owner,
                                      member.local?-1:impl_->ping_ms(member.id)});
    }
#endif
    // local guests (multiplayer_guest_seats.inc): a row each, under the PC that plays them
    const auto me=impl_->local_id();
    for(const auto& g:impl_->guest_seats)
        result.members.push_back({"guest:"+std::to_string(g.slot),g.name,g.slot,g.owner==me,false,-1});
    return result;
}

bool MultiplayerService::hosting() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->hosting_unlocked();
}

bool MultiplayerService::synchronizing() const {
    return (impl_->published.load()&Impl::kSyncing)!=0;   // published at every unlock of the service mutex
}
void MultiplayerService::checkpoint_work(const std::function<std::vector<uint8_t>()>& capture,
                                         const std::function<void(const std::vector<uint8_t>&)>& restore) {
    std::unique_lock lock(impl_->mutex);
    if(!impl_->syncing||impl_->sync_failed||impl_->sync_guest_ready)return;
    const bool host=impl_->hosting_unlocked();
    if(!host&&!impl_->sync_receiver.complete()) {
        if(impl_->sync_receiver.corrupt()){
            impl_->sync_failed=true;impl_->error="The party's game state arrived damaged";
            impl_->notify(impl_->error,Impl::Kind::Warning);
        }
        return;
    }
    const auto epoch=impl_->sync_epoch;
    const auto authority=impl_->sync_authority;
    auto bytes=host?std::vector<uint8_t>{}:impl_->sync_receiver.bytes();
    // The party's seat table rides at the end of the machine state (docs/save_game.md).
    const auto table=host?impl_->seat_table():std::vector<uint8_t>{};
    const auto sink=impl_->seat_sink;
    // Never run guest callbacks while holding the UI service mutex. LiveInput
    // has its own mutex and the UI takes these locks in the opposite order.
    lock.unlock();
    try {
        // The wire carries the run-length stream; the guest unpacks it before restoring.
        if(host) {
            auto raw=capture();
            if(raw.empty()||raw.size()>StateArchive::limit)throw std::runtime_error("Invalid machine checkpoint size");
            profile::append_seat_table(raw,table);
            bytes=compress_checkpoint(raw);
            if(sink)sink(table);
        } else {
            auto raw=decompress_checkpoint(bytes);
            const auto seats=profile::take_seat_table(raw);
            restore(raw);
            if(seats&&sink)sink(*seats);
        }
        if(bytes.empty()||bytes.size()>StateArchive::limit)throw std::runtime_error("Invalid machine checkpoint size");
        lock.lock();
        if(!impl_->syncing||impl_->sync_epoch!=epoch||impl_->sync_authority!=authority)return;
        if(host) {
            impl_->sync_state=std::move(bytes);
            impl_->sync_hash=checkpoint_hash(impl_->sync_state);
            impl_->sync_captured=impl_->sync_guest_ready=true;
        } else impl_->sync_guest_ready=true;
    } catch(const std::exception& ex) {
        if(!lock.owns_lock())lock.lock();
        if(!impl_->syncing||impl_->sync_epoch!=epoch||impl_->sync_authority!=authority)return;
        impl_->sync_failed=true;impl_->error=std::string("State synchronization failed: ")+ex.what();
        impl_->notify(impl_->error,Impl::Kind::Warning);
    }
}
bool MultiplayerService::active() const {
    return (impl_->published.load()&Impl::kActive)!=0;
}

bool MultiplayerService::launched() const {
    return (impl_->published.load()&Impl::kLaunched)!=0;
}

unsigned MultiplayerService::local_player() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->runtime.active()?impl_->runtime.local_player():impl_->local_player_unlocked();
}

std::uint16_t MultiplayerService::local_player_mask() const {
    std::lock_guard lock(impl_->mutex);
    const unsigned own=impl_->runtime.active()?impl_->runtime.local_player():impl_->local_player_unlocked();
    return std::uint16_t((1u<<(own&3u))|impl_->local_guest_mask());
}

std::uint16_t MultiplayerService::occupied_seats() const {
    std::lock_guard lock(impl_->mutex);
    return std::uint16_t((impl_->roster_mask()|impl_->guest_mask())&0xFu);
}

int MultiplayerService::controller_seat(unsigned controller) const {
    std::lock_guard lock(impl_->mutex);
    return impl_->controller_slot(controller);
}

bool MultiplayerService::request_guest_seat(unsigned controller,const std::string& name) {
    std::lock_guard lock(impl_->mutex);
    if(impl_->transport_room().empty()||controller==0||controller>=kPlayers)return false;
    if(impl_->controller_slot(controller)>=0)return true;
    const auto me=impl_->local_id();
    if(me.empty())return false;
    if(impl_->hosting_unlocked()) {
        const auto refused=impl_->host_add_guest(me,controller,name);
        if(!refused.empty()){impl_->notify(refused,Impl::Kind::Warning);return false;}
        return true;
    }
    impl_->send_control(encode_sync({SyncMessage::Seat,impl_->next_seat_serial(),controller,kPlayers,Impl::kSeatAdd,{name.begin(),name.end()}}),false);
    return true;
}

bool MultiplayerService::drop_guest_seat(unsigned controller) {
    std::lock_guard lock(impl_->mutex);
    if(controller==0||controller>=kPlayers||impl_->transport_room().empty())return false;
    // A guest can cancel while its reliable SeatAdd is still in flight.
    // The command number protects the cancellation if it arrives first.
    if(impl_->hosting_unlocked()&&impl_->controller_slot(controller)<0)return false;
    const auto me=impl_->local_id();
    if(impl_->hosting_unlocked())impl_->host_drop_guest(me,controller);
    else impl_->send_control(encode_sync({SyncMessage::Seat,impl_->next_seat_serial(),controller,kPlayers,Impl::kSeatDrop,{}}),false);
    return true;
}

std::optional<TickInputs> MultiplayerService::advance(std::uint64_t tick,const std::array<PadState,kPlayers>& controller_pads) {
    std::lock_guard lock(impl_->mutex);
    std::array<PadState,kPlayers> by_slot{};
    for(unsigned c=0;c<kPlayers;++c) {
        const int slot=impl_->controller_slot(c);
        if(slot>=0&&slot<int(kPlayers))by_slot[size_t(slot)]=controller_pads[c];
    }
    return impl_->advance_slots_unlocked(tick,by_slot);
}

std::uint64_t MultiplayerService::next_tick() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->runtime.next_tick();
}

std::optional<TickInputs> MultiplayerService::advance(std::uint64_t tick,const PadState& local_pad) {
    std::array<PadState,kPlayers> pads{};
    pads[0]=local_pad;
    return advance(tick,pads);
}

std::optional<TickInputs> MultiplayerService::advance_slots(std::uint64_t tick,const std::array<PadState,kPlayers>& local_pad) {
    std::lock_guard lock(impl_->mutex);
    return impl_->advance_slots_unlocked(tick,local_pad);
}

void MultiplayerService::set_presence_watch(bool watch) {
    std::lock_guard lock(impl_->mutex);
    if(watch&&!impl_->presence_watch)impl_->presence_next_ms=0; // back on the menu: refresh now
    impl_->presence_watch=watch;
}

MultiplayerPresence MultiplayerService::presence() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->presence;
}

void MultiplayerService::set_lan_port(std::uint16_t port) {
    std::lock_guard lock(impl_->mutex);
    impl_->lan_port=port;
}

std::uint64_t MultiplayerService::ticks_waiting() const {
    return impl_->backlog_ticks.load(std::memory_order_relaxed);
}

std::int64_t MultiplayerService::take_clock_nudge_us() {
    if((impl_->published.load(std::memory_order_relaxed)&Impl::kActive)==0)return 0;
    auto nudge=impl_->clock_nudge_us.exchange(0,std::memory_order_relaxed);
    // Guest catch-up: the game thread takes this once per tick, before it paces that tick. Two or more ticks already
    // waiting then mean this PC is behind the host (after an outage or a hitch), and its own pacing never repays
    // that (main.cpp keeps at most 35 ms of debt). Bring the clock forward one tick per tick played, so the waiting
    // ticks play back to back until one is left; the slack follow above settles the rest. Asked here, not in the
    // pump: a late tick and the next arriving together while the game thread already waits for the first is
    // jitter, not a backlog (nudging there ran the clock ahead and stalled every few ticks on a jittery link).
    if(impl_->backlog_ticks.load(std::memory_order_relaxed)>=2) {
        nudge=std::max<std::int64_t>(nudge,0)+kTickUs;impl_->caught_up.store(true,std::memory_order_relaxed);
    }
    return nudge;
}

std::string MultiplayerService::last_error() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->error;
}

} // namespace gdl::net
