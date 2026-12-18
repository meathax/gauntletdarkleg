#pragma once
// AI companions never enter an online or LAN party. The first checkpoint of a party is this PC's running game, so
// before the host takes it, the companions' heroes leave the way a dismissed one does (retire_unseated_heroes in
// main.cpp) while nobody's controls reach the game. Simulation thread only.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace gdl {
struct CompanionExit {
    // A fall takes about five seconds. Screens where nobody can fall (level tally, shop, map) can outlast this: the
    // party then starts anyway and left_over() travels with the checkpoint, so no player inherits such a hero.
    static constexpr std::uint64_t kLimitCycles=12ull*250000000ull;
    static constexpr std::uint32_t kState=0x8021CC00u,kInGame=0x8021CC44u,kPlayers=0x8021E3F0u,kStride=0x964u;

    // seats: the companions' game slots. Returns the heroes still leaving; 0 when the checkpoint may be taken.
    template<class Read,class Write>
    unsigned step(unsigned seats,std::uint64_t cycle,Read read,Write write) {
        const unsigned left=(read(kState)&0xC000u)==0x4000u?seats&read(kInGame)&15u:0u;
        if(!running_) {
            left_over_=0;
            if(!left)return 0;
            running_=true;until_=cycle+kLimitCycles;
            for(unsigned p=0;p<4;++p) {
                const float now=playing(p,read)?health(p,read):0.0f;
                kept_[p]=!(seats&(1u<<p))&&now>0.0f?now:0.0f;
            }
        }
        if(!left||cycle>=until_) {
            finish(read,write);
            left_over_=left;
            return 0;
        }
        // The players cannot defend themselves meanwhile: monsters must not cost them health.
        for(unsigned p=0;p<4;++p)
            if(kept_[p]>0.0f&&playing(p,read))set_health(p,std::max(kept_[p],500.0f),write);
        return left;
    }
    // The start was called off half-way: the players get their own health back.
    template<class Read,class Write>
    void finish(Read read,Write write) {
        if(!running_)return;
        for(unsigned p=0;p<4;++p)
            if(kept_[p]>0.0f&&playing(p,read))set_health(p,kept_[p],write);
        running_=false;
    }
    bool running() const {return running_;}
    unsigned left_over() const {return left_over_;}

private:
    static std::uint32_t record(unsigned p) {return kPlayers+p*kStride;}
    template<class Read> static bool playing(unsigned p,Read read) {return read(record(p)+0xC8u)==1u;}
    template<class Read> static float health(unsigned p,Read read) {
        const std::uint32_t bits=read(record(p)+0x758u);
        float value;std::memcpy(&value,&bits,4);
        return value;
    }
    template<class Write> static void set_health(unsigned p,float value,Write write) {
        std::uint32_t bits;std::memcpy(&bits,&value,4);
        write(record(p)+0x758u,bits);
    }
    bool running_=false;
    std::uint64_t until_=0;
    std::array<float,4> kept_{};
    unsigned left_over_=0;
};
}
