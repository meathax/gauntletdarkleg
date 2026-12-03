// SPDX-License-Identifier: BSD-3-Clause
// Game frame rate (settings game_rate, Display; 2026-12-03). Header only.
//
// The arcade game draws one picture per logic step and never more often than every second video field: its main loop
// waits at 0x800158EC until g_vblCount - g_vblAtLastFrame >= g_minFieldsPerFrame (0x8021CC34 = 60 / rate, set to 2 by
// SetFrameRate(30) 0x800136EC). The game is delta-timed (g_dt from CP0 Count, and integer field counts with a minimum of
// one), so with the minimum at one field it runs its logic and drawing 60 times a second at the same game speed. Measured
// 2026-12-03 in attract gameplay with the unchanged emulated CPU: 58 to 60 pictures a second against 30 (docs/game_rate.md).
// A frame that needs more than one field of emulated CPU time still takes two (or three), as on the arcade.
//
// 60 is the ceiling for real game frames: the swap is issued by the 60 Hz vertical blank interrupt and 118 functions count
// fields as 1/60 s. Above that the pictures come from interpolation (scene source).
//
// Only in a level being played: demos, movies (their own rate table), menus, replays and network play keep the arcade value.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gdl::game_rate {
constexpr uint32_t kMinFields=0x8021CC34u;   // int32 g_minFieldsPerFrame
constexpr uint32_t kGameState=0x8021CC00u;   // (state & 0xC000) == 0x4000: a level in play
constexpr unsigned kDefaultMultiplier=2u;    // emulated CPU clock multiplier in a level at 60 (see clock_multiplier)

// 0 arcade (30), 1 sixty (60 real, presentation capped at 60), 2 uncapped (60 real, interpolated up to the display's rate)
inline uint8_t mode_of(const std::string &name){
    return name=="60"?1u:name=="uncapped"?2u:0u;
}

// Presentation cap of the mode combined with the player's own cap (0 = none).
inline unsigned present_cap(const std::string &name,unsigned render_cap){
    if(name!="60")return render_cap;
    return render_cap&&render_cap<60u?render_cap:60u;
}

// Guest RAM is host-endian words from physical 0. `allowed`: local play outside demos. `ours` remembers that the one-field
// minimum in RAM is this function's, so it is put back once when the level ends (a movie then sets its own rate).
inline void apply(uint8_t *ram,size_t size,bool allowed,bool &ours){
    const size_t at=kMinFields&0x1FFFFFFFu,state_at=kGameState&0x1FFFFFFFu;
    if(at+4u>size||state_at+4u>size)return;
    uint32_t state;int32_t cur;
    std::memcpy(&state,ram+state_at,4);std::memcpy(&cur,ram+at,4);
    const bool want=allowed&&(state&0xC000u)==0x4000u;
    if(want){
        if(cur==2){const int32_t one=1;std::memcpy(ram+at,&one,4);ours=true;}
    }else if(ours){
        if(cur==1){const int32_t two=2;std::memcpy(ram+at,&two,4);}
        ours=false;
    }
}

// Emulated CPU clock while the one-field minimum is ours. The arcade's 250 MHz R5000 needs more than one field for a
// busy frame (four players in a crowd: 1.8 fields, measured 2026-12-03), so 60 needs a faster CPU. The board keeps real
// time (Machine::set_cpu_clock_multiplier); the game reads its CPU clock from g_cpuHz (0x8021D300, measured at boot
// against the board timer, used for every Count to seconds conversion) and the MHz word 0x8021D308, so both are scaled
// with it. GDL_CPU_CLOCK_MULT=1..4 overrides the multiplier (diagnostic).
constexpr uint32_t kCpuHz=0x8021D300u,kCpuMHz=0x8021D308u;
inline unsigned clock_multiplier(bool ours){
    static const unsigned forced=[]{const char *v=std::getenv("GDL_CPU_CLOCK_MULT");return v?unsigned(std::atoi(v)):0u;}();
    if(!ours)return 1u;
    return forced>=1u&&forced<=4u?forced:kDefaultMultiplier;
}
// Rescale the game's clock words from multiplier `from` to `to`.
inline void retune_clock(uint8_t *ram,size_t size,unsigned from,unsigned to){
    if(from==to||!from||(kCpuMHz&0x1FFFFFFFu)+4u>size)return;
    for(const uint32_t a:{kCpuHz,kCpuMHz}){
        uint32_t v;std::memcpy(&v,ram+(a&0x1FFFFFFFu),4);
        v=uint32_t(uint64_t(v)*to/from);std::memcpy(ram+(a&0x1FFFFFFFu),&v,4);
    }
}

// GDL_GAME_RATE_LOG=1 (diagnostic): every 300 fields, the pictures the game drew per second (g_swapDoneCount 0x8021CC80
// against g_vblCount 0x8021CC94) and the game state, on stderr.
inline void log(const uint8_t *ram,size_t size){
    static const bool on=std::getenv("GDL_GAME_RATE_LOG")!=nullptr;
    if(!on||size<0x21CC98u)return;
    static uint32_t swaps0=0,vbl0=0;static float time0=0.0f;
    uint32_t swaps,vbl,state,min_fields,hz;float time;
    std::memcpy(&swaps,ram+0x21CC80u,4);std::memcpy(&vbl,ram+0x21CC94u,4);std::memcpy(&state,ram+0x21CC00u,4);std::memcpy(&min_fields,ram+0x21CC34u,4);
    std::memcpy(&time,ram+0x21CF58u,4);std::memcpy(&hz,ram+(kCpuHz&0x1FFFFFFFu),4);   // g_gameTime: seconds from Count and g_cpuHz
    if(vbl-vbl0<300u)return;
    std::fprintf(stderr,"GAME RATE: %.1f pictures a second (%u in %u fields), state 0x%04X, minimum fields %u, game clock %.3f s in %.3f s of fields, cpu %u Hz\n",
                 double(swaps-swaps0)*60.0/double(vbl-vbl0),swaps-swaps0,vbl-vbl0,state,min_fields,double(time-time0),double(vbl-vbl0)/60.0,hz);
    std::fflush(stderr);
    swaps0=swaps;vbl0=vbl;time0=time;
}
} // namespace gdl::game_rate
