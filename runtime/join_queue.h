#pragma once
#include "input_state.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <vector>

namespace gdl {
// The host holds both character-select timers indefinitely. Give a departing
// seat a normal confirm edge so PlayerJoinStart can finish and the existing
// retirement path can take over. Online, use only authoritative seat bits
// and guest frame time, which are identical on all peers.
template<class ReadWord>
void finish_abandoned_choices(std::array<std::uint8_t,4>& pressed,unsigned leaving,ReadWord read){
    if(!leaving||(read(0x8021CC00u)&0xC000u)!=0x4000u)return;
    leaving&=read(0x8021CC44u);
    if(!leaving||read(0x8021CC18u)%12>=4)return;
    for(unsigned i=0;i<4;++i)
        if((leaving&(1u<<i))&&read(0x8021E3F0u+i*0x964u+0xC8u)==4u)pressed[i]|=Attack;
}

// Only the UI thread owns the coin/START sequence. Keep its source through
// every phase so a change to the party can cancel just the automated joins.
struct JoinQueue {
    struct Injection {
        int player=-1;
        int controller=-1;
        bool online=false;
        bool start_game=false,force_coin=false,companion=false;
        enum Phase {Wait,Decide,CoinDown,CoinGap,StartDown,Verify} phase=Wait;
        std::uint64_t until=0;
        unsigned coins=0,tries=0;
        bool routed(bool network,int current) const {
            return online==network&&controller>=0&&controller<4&&controller==current;
        }
    } active;
    struct Request {int player;bool companion;};
    std::deque<Request> waiting;
    std::deque<int> profiles;

    // A second START can arrive in the same input sample. Keep it until
    // the preceding player has chosen a profile or cancelled.
    void ask(int player){
        if(player>=0&&player<4&&std::find(profiles.begin(),profiles.end(),player)==profiles.end())
            profiles.push_back(player);
    }
    int next_profile(unsigned joined){
        while(!profiles.empty()){
            const int p=profiles.front();
            profiles.pop_front();
            if(!((joined|humans())&(1u<<p)))return p;
        }
        return -1;
    }
    bool begin(int player,bool start_game,bool online,int controller){
        if(player<0||player>3||controller<0||controller>3||busy())return false;
        active={};
        active.player=player;active.controller=controller;
        active.start_game=start_game;active.online=online;
        return true;
    }

    bool busy() const {return active.player>=0||!waiting.empty();}
    unsigned humans() const {
        unsigned mask=0;
        if(active.player>=0&&active.start_game&&!active.companion)mask|=1u<<active.player;
        for(auto r:waiting)if(!r.companion)mask|=1u<<r.player;
        return mask;
    }
    bool enqueue(int player,bool companion){
        if(player<0||player>3)return false;
        if(active.player==player&&active.start_game){
            if(!companion)active.companion=false;
            return false;
        }
        for(auto& r:waiting)if(r.player==player){
            if(!companion)r.companion=false;
            return false;
        }
        waiting.push_back({player,companion});
        return true;
    }
    void retain_companions(unsigned seats){
        if(active.companion&&!(seats&(1u<<active.player)))active={};
        waiting.erase(std::remove_if(waiting.begin(),waiting.end(),
            [seats](Request r){return r.companion&&!(seats&(1u<<r.player));}),waiting.end());
    }
    void update_companions(unsigned joined,unsigned seats,unsigned leaving,const std::vector<int>& requests){
        // One bot still in play can keep GameRunning set after the last
        // human leaves. Do not spend credits on queued reinforcements.
        if(!(joined&~(seats|leaving)&15u))seats=0;
        retain_companions(seats);
        for(int p:requests)if(p>=0&&p<4&&(seats&(1u<<p)))enqueue(p,true);
    }
    void advance(){
        if(active.player>=0||waiting.empty())return;
        auto r=waiting.front();
        waiting.pop_front();
        active={};
        active.player=active.controller=r.player;
        active.start_game=true;
        active.companion=r.companion;
    }
};
}
