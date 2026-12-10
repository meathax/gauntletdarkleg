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

// Speed governor (2026-12-09). The 60 rate doubles the emulated CPU work in a level; a host CPU with less than about
// twice the needed single-thread speed (measured headroom at 60 on an i9-13900KF: 46%, docs/benchmark.md) cannot hold
// real time, and the game then runs slow (reported: 60% on a Ryzen 7 PRO 3700). The pacing records the real time it
// gives up because the simulation is behind (pacing slips, microseconds). When a level at 60 loses more than 8% of real
// time over two consecutive 3 s windows of board time, the level falls back to the arcade rate (30, unchanged CPU clock),
// which costs half the emulation work. It retries at the next level; after two levels fall back it stays at the arcade
// rate for the session. GDL_GAME_RATE_GOVERNOR=0 turns it off.
struct Governor {
    static constexpr uint64_t kWindow=750000000ull;   // 3 s of 250 MHz board time
    static constexpr double kMinSpeed=0.92,kSlowMotion=0.75;   // below kSlowMotion one window is enough: nobody should play 3 more seconds of that
    static constexpr uint64_t kSettle=750000000ull;   // 3 s of board time after a screen change before anything is measured
    uint64_t start_cycles=0,start_slips=0,screen_cycles=0;
    uint32_t screen_state=0;
    // Every call, before feed(): the game state word (0x8021CC00).
    void screen(uint32_t state,uint64_t board_cycles){if(state!=screen_state){screen_state=state;screen_cycles=board_cycles;}}
    bool armed=false,tripped=false,latched=false;
    int strikes=0,levels_tripped=0;
    double last_speed=1.0;
    // `measuring`: a level runs at 60 (or this governor holds it at 30). `in_level`: a level is in play.
    // Returns true on the call that trips.
    bool feed(bool measuring,bool in_level,uint64_t board_cycles,uint64_t slips_us){
        static const bool off=[]{const char *v=std::getenv("GDL_GAME_RATE_GOVERNOR");return v&&*v=='0';}();
        if(off)return false;
        if(!in_level&&tripped&&!latched)tripped=false;   // the next level tries 60 again
        // The first seconds after a screen change (hero select, map, the level itself) are its load: the picture is held
        // while its textures and models are prepared and the simulation waits for that, which is real time lost to
        // loading, not a slow CPU. Measured 2026-12-09 on an i9-13900KF: a four-player level fell back to 30 within 5 s
        // of its start for that reason alone.
        if(board_cycles<screen_cycles||board_cycles-screen_cycles<kSettle){armed=false;strikes=0;return false;}
        if(tripped||!measuring){armed=false;strikes=0;return false;}
        if(!armed||slips_us<start_slips||board_cycles<start_cycles){armed=true;start_cycles=board_cycles;start_slips=slips_us;return false;}
        const uint64_t span=board_cycles-start_cycles;
        if(span<kWindow)return false;
        const double game_us=double(span)/250.0,lost_us=double(slips_us-start_slips);
        last_speed=game_us/(game_us+lost_us);
        start_cycles=board_cycles;start_slips=slips_us;
        if(last_speed>=kMinSpeed){strikes=0;return false;}
        if(++strikes<2&&last_speed>=kSlowMotion)return false;
        tripped=true;strikes=0;armed=false;
        if(++levels_tripped>=2)latched=true;
        return true;
    }
};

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
