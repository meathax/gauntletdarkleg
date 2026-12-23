#pragma once
// Title attract director (PC front end only; docs/pc_front_end.md "Attract fly-overs").
//
// Behind the title the arcade runs its attract sequence (src/ui/attract.h). On the PC only the
// attract demos (state 0x8008, the camera flying over a real level) are shown: every other screen
// (credits, movies, pictures, sweepstakes) is ended at once under black, and each demo is followed by
// the sequence's high-score step whose only job here is the world load behind it (hidden, muted and
// ended as soon as the load is done). The next demo world is a random open realm, never the realm
// just shown, at a random point of that realm's rotation. Demos dip through black with picture and
// sound faded together.
//
// Everything is done with the game's own attract variables, between guest frames, on the
// simulation thread. Tests, replays and online sessions never enable it.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <mutex>
#include <random>

namespace gdl {

// Black over the attract picture (UI thread draws it under the title menu; the audio thread scales
// the game's sound by 1 - value). Smoothstep in wall-clock time, so it is smooth whatever the
// simulation does.
class AttractCurtain {
public:
    using clock=std::chrono::steady_clock;
    float value() const {std::lock_guard<std::mutex> lock(mutex_);return at(clock::now());}
    float target() const {std::lock_guard<std::mutex> lock(mutex_);return to_;}
    void fade_to(float target,double seconds) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now=clock::now();
        if(target==to_&&length_>0)return; // already heading there: keep its pace
        from_=at(now);to_=target;start_=now;length_=std::max(0.0,seconds);
    }
    void set(float v) {std::lock_guard<std::mutex> lock(mutex_);from_=to_=v;length_=0;}
    // Game sound gain: quieter a little ahead of the picture, back a little behind it.
    float audio_gain() const {const float v=value();return std::clamp(1.0f-v,0.0f,1.0f);}
private:
    float at(clock::time_point now) const {
        if(length_<=0)return to_;
        double t=std::chrono::duration<double>(now-start_).count()/length_;
        if(t>=1.0)return to_;
        if(t<=0.0)return from_;
        t=t*t*(3.0-2.0*t);
        return float(from_+(to_-from_)*t);
    }
    mutable std::mutex mutex_;
    float from_=0,to_=0;
    double length_=0;
    clock::time_point start_{};
};
inline AttractCurtain &attract_curtain(){static AttractCurtain curtain;return curtain;}

struct AttractDirector {
    // Guest addresses (src/ui/attract.h, src/game/world.h, src/game/camera.h).
    static constexpr uint32_t kGameState=0x8021CC00u,kAtrState=0x8020170Cu,kAtrStep=0x80201708u,kSequence=0x8012F7A4u,
        kAtrWorld=0x80155618u,kWorldReset=0x8021D024u,kLlAttract=0x8021D048u,kCountdown=0x8021CCACu,kCamIdle=0x8021D040u,
        kHsReady=0x80201724u,kRealms=0x801543E0u,kRealmStride=0x2Cu,kRealmCount=13;
    static constexpr uint32_t kHiscore=0x8007u,kDemo=0x8008u;
    // Timings: fade lengths in seconds, guest fields (60 per second) for the demo's own clocks.
    static constexpr double kFadeIn=1.6,kFadeOut=1.1,kCover=0.15,kRelease=0.25;
    static constexpr int32_t kRevealFields=24;       // fresh fields of a new demo before it fades in
    static constexpr int32_t kDemoEnd=0xE11;         // demo_update: ends at this field count
    static constexpr int32_t kCountLead=150,kCountHold=0xE11-12;
    static constexpr int32_t kIdleLead=8,kIdleHold=20; // G_CAM_IDLE_FIELDS: the demo ends at 31

    using Read=std::function<uint32_t(uint32_t)>;
    using Write=std::function<void(uint32_t,uint32_t)>;

    enum class Phase {Covered,Showing,FadingOut};
    bool started=false,leave_armed=false,in_demo=false,rejected=false;
    Phase phase=Phase::Covered;
    int32_t last_world=-1;
    int last_realm=-1,shown_realm=-1,intended_realm=-1,repeats=0;
    // Realms the rotation walks past (no demo level). Measured on the shipped data (2026-11-28 headless rotation):
    // indices 0-3 (ids 1-4) and 11-12 (ids 0xC, 0) have none and all land on 0x500, which made the first fly-over
    // after boot that one about half the time. Still learned at run time for anything else.
    static constexpr uint32_t kNoDemoRealms=0x0Fu|(1u<<11)|(1u<<12);
    uint32_t bad_realms=kNoDemoRealms;
    // Seeded from the device and the clock: some std::random_device implementations repeat their sequence per run.
    std::mt19937 rng{std::random_device{}()^uint32_t(std::chrono::steady_clock::now().time_since_epoch().count())^
                     uint32_t(std::chrono::system_clock::now().time_since_epoch().count())};
    // Only demos this director sent the attract to are faded in: the arcade's own rotation (cold boot, the castle
    // checkpoint, the title after a game or Exit to Menu) always starts on the same fly-over, so such a demo is passed
    // over in black for a random realm. trust_next: the launch restored a random fly-over checkpoint, show it.
    bool trust_next=false;
    int unpicked_skips=0;
    // Fly-over boot checkpoints (runtime/main.cpp, background preparer only): prepare_mask holds the realms whose fly-over
    // is still wanted. The director then never fades anything in: it sends the attract to a random wanted realm (the
    // rotation may land elsewhere) and sets `prepared` once a demo of any wanted realm has its fresh fields (in black, the
    // moment a player's director would fade it in; shown_realm says which), or `prepare_failed` when none is open.
    uint32_t prepare_mask=0;
    bool prepared=false,prepare_failed=false;
    static bool demo_realm(int i){return i>=0&&i<int(kRealmCount)&&!((kNoDemoRealms>>i)&1u);}
    static bool realm_open(const Read &read,int i){return read(realm_addr(i)+0x10u)!=0;}

    // One call per simulation poll. `enabled`: the title is up and nothing else owns the attract.
    // start_demo (may be empty): asked in black whether a recorded demo run takes this slot; true = the caller
    // switches to it now and calls poll again only once the attract state is back.
    bool demo_turn=true;
    void poll(bool enabled,bool fast_boot,const Read &read,const Write &write,const std::function<bool()> &start_demo={}) {
        auto &curtain=attract_curtain();
        // The attract was left for a game or a board reset: the fly-over picked last never comes. Kept, the first one of
        // the next attract counted as that pick: it was shown, and every realm between the two was taken off the list
        // as "no demo level" (with a wrap-around: all but one).
        if(!prepare_mask&&read(kGameState)<0x8000u&&(intended_realm>=0||trust_next)){intended_realm=-1;trust_next=false;}
        if(!enabled) {
            if(started){started=false;leave_armed=false;in_demo=false;phase=Phase::Covered;curtain.fade_to(0.0f,kRelease);}
            return;
        }
        if(!started){started=true;phase=Phase::Covered;leave_armed=false;curtain.set(1.0f);}
        const uint32_t game=read(kGameState),atr=read(kAtrState);
        // Start-up, a game, or the step between two screens: leave the arcade alone.
        if(game<0x8000u||game>kDemo||game!=atr)return;
        if(atr==kDemo) {
            const int32_t world=int32_t(read(kAtrWorld)),count=int32_t(read(kCountdown)),idle=int32_t(read(kCamIdle));
            if(!in_demo) {
                // A new demo (always after the hidden world load).
                in_demo=true;leave_armed=false;rejected=false;
                const int realm=realm_of(read,world);
                const bool picked=intended_realm>=0||trust_next;trust_next=false;
                // The rotation walked on from the chosen realm: it and every realm passed over have no demo level.
                if(intended_realm>=0&&realm!=intended_realm&&!prepare_mask) {
                    for(int i=intended_realm,k=0;k<int(kRealmCount)&&i!=realm;i=(i+1)%int(kRealmCount),++k)bad_realms|=1u<<i;
                }
                intended_realm=-1;
                if(!picked&&!prepare_mask&&unpicked_skips<2) {
                    ++unpicked_skips;rejected=true;last_world=world;last_realm=realm;
                    std::cout<<"Attract: level 0x"<<std::hex<<world<<std::dec<<" came from the arcade's own rotation; passed over for a random one"<<std::endl;
                }else if(unpicked_skips=0,world==last_world&&repeats<3&&!fast_boot){++repeats;rejected=true;std::cout<<"Attract: level 0x"<<std::hex<<world<<std::dec<<" again; choosing another"<<std::endl;}
                else{repeats=0;shown_realm=realm;}
            }
            if(rejected){leave(read,write);return;} // the same fly-over again: another one, still in black
            if(prepare_mask) {
                if(count>=kRevealFields){if(shown_realm>=0&&((prepare_mask>>shown_realm)&1u))prepared=true;else leave(read,write);}
                return;
            }
            if(phase==Phase::Covered) {
                if(count>=kRevealFields&&!fast_boot) {
                    if(demo_turn&&start_demo&&start_demo()){demo_turn=false;return;}
                    demo_turn=true;
                    last_world=world;last_realm=shown_realm;
                    std::cout<<"Attract: fly-over of level 0x"<<std::hex<<world<<std::dec<<" fades in"<<std::endl;
                    curtain.fade_to(0.0f,kFadeIn);phase=Phase::Showing;
                }
            }else if(phase==Phase::Showing&&(count>=kDemoEnd-kCountLead||idle>=kIdleLead)) {
                curtain.fade_to(1.0f,kFadeOut);phase=Phase::FadingOut;
            }
            if(phase==Phase::FadingOut) {
                // Keep the demo running (camera at rest) until the picture is black.
                if(idle>kIdleHold)write(kCamIdle,uint32_t(kIdleHold));
                if(count>kCountHold)write(kCountdown,uint32_t(kCountHold));
                if(curtain.value()>=0.999f) {
                    if(demo_turn&&start_demo&&start_demo()){demo_turn=false;return;}
                    leave(read,write);
                }
            }
            return;
        }
        in_demo=false;
        // Any other screen is never seen: cover it (a demo the arcade ended by itself) and end it.
        if(phase!=Phase::Covered){phase=Phase::Covered;curtain.fade_to(1.0f,kCover);}
        if(atr==kHiscore&&leave_armed) {
            // Our world load behind the high scores: done -> straight on to the demo.
            const uint32_t next=read(kAtrStep);
            if(next<18u&&read(kSequence+next*8u)==kDemo){if(read(kHsReady))write(kLlAttract,1u);return;}
        }
        leave(read,write);
    }

private:
    static uint32_t realm_addr(int i){return kRealms+uint32_t(i)*kRealmStride;}
    static int realm_of(const Read &read,int32_t world) {
        if(world<0)return -1;
        const uint32_t id=uint32_t(world)>>8;
        for(int i=0;i<int(kRealmCount);++i)if(read(realm_addr(i))==id)return i;
        return -1;
    }
    // The sequence step that loads the world of the demo after it (a high-score step followed by a demo).
    static int hiscore_step(const Read &read) {
        for(int i=0;i+1<18;++i) {
            const uint32_t s=read(kSequence+uint32_t(i)*8u),n=read(kSequence+uint32_t(i+1)*8u);
            if(int32_t(s)<0||int32_t(n)<0)break;
            if(s==kHiscore&&n==kDemo)return i;
        }
        return -1;
    }
    // End the current screen; the next is the hidden world load, then a demo in a random other realm.
    void leave(const Read &read,const Write &write) {
        const int hs=hiscore_step(read);
        if(hs<0)return;
        if(!leave_armed) {
            leave_armed=true;
            pick_world(read,write);
            if(read(kWorldReset))write(kWorldReset,0u);
        }
        write(kAtrStep,uint32_t(hs));
        write(kLlAttract,1u);
    }
    // WorldAttractNextLevel (0x8004F3A4) takes the next open realm after the one of G_ATR_WORLD, from that
    // realm's rotation position (+0x28). Point it at the realm before the chosen one.
    void pick_world(const Read &read,const Write &write) {
        int choices[kRealmCount];int n=0;
        if(prepare_mask) {
            for(int i=0;i<int(kRealmCount);++i)if(((prepare_mask>>i)&1u)&&realm_open(read,i))choices[n++]=i;
            if(!n){prepare_failed=true;return;}
        }
        for(int pass=0;pass<2&&!n;++pass)
            for(int i=0;i<int(kRealmCount);++i) {
                if(!read(realm_addr(i)+0x10u)||((bad_realms>>i)&1u))continue;
                if(pass==0&&i==last_realm)continue;
                choices[n++]=i;
            }
        if(!n){bad_realms=bad_realms==kNoDemoRealms?0:kNoDemoRealms;intended_realm=-1;return;} // let the arcade's own rotation choose
        const int t=choices[std::uniform_int_distribution<int>(0,n-1)(rng)];
        const int before=(t+int(kRealmCount)-1)%int(kRealmCount);
        write(kAtrWorld,read(realm_addr(before))<<8);
        const int32_t levels=int32_t(read(realm_addr(t)+0x14u));
        if(levels>0) {
            int32_t at=std::uniform_int_distribution<int32_t>(0,levels-1)(rng);
            const int32_t last_level=last_world>=0?(last_world&0xFF):-1;
            if(t==last_realm&&levels>1&&at==last_level)at=(at+1)%levels;
            write(realm_addr(t)+0x28u,uint32_t(at));
        }
        intended_realm=t;
    }
};

}
