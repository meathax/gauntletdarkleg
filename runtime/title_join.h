#ifndef GDL_TITLE_JOIN_H
#define GDL_TITLE_JOIN_H
// One-press couch join from the title screen (docs/pc_front_end.md, "Couch join").
// Pure bookkeeping, no SDL and no game access: which player slot a controller or a
// keyboard player takes, the slot states drawn on the title (open, claimed, joining,
// in game) and the join requests the host turns into that slot's own coin and START
// (LiveInput::inject in main.cpp). The game is never written and nothing here filters
// the arcade's own name / password / character entry: once the arcade shows its
// screens the title is gone and every input reaches the game as before.
//
// Slot choice agrees with the settings' controller assignment (pN_gamepad_device,
// Platform::assign_devices) and the players screen:
//   - a controller selected explicitly for a player joins as that player;
//   - an automatic controller takes the lowest automatic slot nobody has claimed yet
//     (the players screen's "next free slot"), and the host moves it there for this
//     session (swap_assignment); "none" slots (keyboard only) are never given a pad;
//   - a keyboard player joins as the player whose Start key was pressed.
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace gdl {

enum class JoinSlotState { Open, Claimed, Joining, InGame };

struct JoinSlot {
    JoinSlotState state=JoinSlotState::Open;
    uint32_t device=0;      // SDL joystick id of the controller that claimed it (0: keyboard)
    bool keyboard=false;
    std::string name;       // the controller's full name, or "Keyboard"
    std::string short_name; // a short friendly name ("Xbox controller", "DualSense", "Keyboard")
    double since=0;         // when the state last changed (seconds, caller's clock)
};

// The settings' view of the controllers (Platform::assign_devices).
struct JoinDevices {
    std::array<std::string,4> preference{{"auto","auto","auto","auto"}}; // pN_gamepad_device: auto, none or a key
    std::array<uint32_t,4> assigned{};                                   // device driving each player now (0 none)
};

struct JoinRequest { int slot=-1; uint32_t device=0; bool keyboard=false; bool new_hero=false; };

// Swaps `device` into `slot` (session-level): the controller that drove `slot` moves to
// the slot `device` came from (or loses its slot when `device` had none). Returns true
// when anything changed. Explicit reservations are the caller's to respect
// (choose_join_slot never moves a pad into or out of an explicit slot).
inline bool swap_assignment(std::array<uint32_t,4> &assigned,int slot,uint32_t device){
    if(slot<0||slot>3||!device||assigned[size_t(slot)]==device)return false;
    const uint32_t displaced=assigned[size_t(slot)];
    for(auto &a:assigned)if(a==device)a=displaced;
    assigned[size_t(slot)]=device;
    return true;
}

class TitleJoin {
public:
    struct Result { int slot=-1; bool fresh=false; };
    void reset(){slots_={};requests_.clear();}
    const std::array<JoinSlot,4> &slots() const {return slots_;}
    bool any_claimed() const {
        return std::any_of(slots_.begin(),slots_.end(),[](const JoinSlot &s){return s.state==JoinSlotState::Claimed||s.state==JoinSlotState::Joining;});
    }
    // The slot a controller joins as, or -1 (no slot it may take). Already claimed: that slot.
    int choose_pad_slot(const JoinDevices &devices,uint32_t device,const std::string &key) const {
        for(int p=0;p<4;++p)if(slots_[size_t(p)].state!=JoinSlotState::Open&&!slots_[size_t(p)].keyboard&&slots_[size_t(p)].device==device)return p;
        // Explicitly selected for a player: that player only.
        for(int p=0;p<4;++p)if(!key.empty()&&devices.preference[size_t(p)]==key)
            return slots_[size_t(p)].state==JoinSlotState::Open?p:-1;
        // Automatic: the lowest automatic slot nobody claimed.
        for(int p=0;p<4;++p)if(devices.preference[size_t(p)]=="auto"&&slots_[size_t(p)].state==JoinSlotState::Open)return p;
        return -1;
    }
    Result claim_pad(const JoinDevices &devices,uint32_t device,const std::string &key,const std::string &name,double now,const std::string &short_name={},bool new_hero=false){
        for(int p=0;p<4;++p)if(slots_[size_t(p)].state!=JoinSlotState::Open&&!slots_[size_t(p)].keyboard&&slots_[size_t(p)].device==device)return {p,false};
        const int p=choose_pad_slot(devices,device,key);
        if(p<0)return {};
        auto &s=slots_[size_t(p)];
        s.state=JoinSlotState::Claimed;s.device=device;s.keyboard=false;s.name=name.empty()?"Controller":name;s.short_name=short_name.empty()?s.name:short_name;s.since=now;
        requests_.push_back({p,device,false,new_hero});
        return {p,true};
    }
    // A keyboard player's Start key (or Start Game chosen with the keyboard / mouse: player 1).
    Result claim_keyboard(int player,double now,bool new_hero=false){
        if(player<0||player>3)return {};
        auto &s=slots_[size_t(player)];
        if(s.state!=JoinSlotState::Open)return {player,false};
        s.state=JoinSlotState::Claimed;s.device=0;s.keyboard=true;s.name=s.short_name="Keyboard";s.since=now;
        requests_.push_back({player,0,true,new_hero});
        return {player,true};
    }
    std::vector<JoinRequest> take_requests(){auto r=std::move(requests_);requests_.clear();return r;}
    // Host progress: `joining` = the player whose coin / START is being pressed now (-1 none);
    // `status` = Platform::GameStatus. A slot is in the game once that player is playing or
    // the game no longer wants a START from them while it runs.
    void update(int joining,uint32_t status,double now){
        constexpr uint32_t valid=0x80000000u,running=0x200u;
        for(int p=0;p<4;++p){
            auto &s=slots_[size_t(p)];
            if(s.state==JoinSlotState::Open||s.state==JoinSlotState::InGame)continue;
            const bool playing=(status&valid)&&(((status>>(4+p))&1u)||((status&running)&&!((status>>p)&1u)));
            if(playing){s.state=JoinSlotState::InGame;s.since=now;}
            else if(p==joining&&s.state==JoinSlotState::Claimed){s.state=JoinSlotState::Joining;s.since=now;}
            // The host finished pressing this player in (a join it gave up is released first).
            else if(p!=joining&&s.state==JoinSlotState::Joining){s.state=JoinSlotState::InGame;s.since=now;}
        }
    }
    // The host gave up on this player's join (no credit, the game did not take START): open again.
    void release(int player,double now){
        if(player<0||player>3)return;
        slots_[size_t(player)]=JoinSlot{};slots_[size_t(player)].since=now;
    }
private:
    std::array<JoinSlot,4> slots_{};
    std::vector<JoinRequest> requests_;
};

}
#endif
