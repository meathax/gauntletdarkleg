#include "gdl_runtime.h"
#include <atomic>
#include <random>
#include <cstring>
#include <cctype>
#include <deque>
#include "settings.h"
#include "perf_hub.h"
#include "hardware_profile.h"
#include "cheats.h"
#include "code_characters.h"
#include "bestiary/enemy_forms.h"
#include "bestiary/journal.h"
#include "companions.h"
#include "companion_exit.h"
#include "join_queue.h"
#include "splitscreen.h"
#include "first_person.h"
#include "ui/split_hud.h"
#include "boss_pace.h"
#include "enemy_contact.h"
#include "console_play.h"
#include "arcade_play.h"
#include "profile_play.h"
#include "save_profile.h"
#include "save_backups.h"
#include "achievements/achievements.h"
#include "combat_audio.h"
#include "fsys.h"
#include "protected_outputs.h"
#include "audio_output.h"
#include "audio_enhance.h"
#include "sound_events.h"
#include "sound_engine.h"
#include "save_writer.h"
#include "save_health.h"
#include "video_output.h"
#include "hardware.h"
#include "voodoo_device.h"
#include "dcs_stems.h"
#include "input_replay.h"
#include "native_boot.h"
#include "attract_boot.h"
#include "attract_director.h"
#include "attract_demos.h"
#include "title_theme.h"
#include "audio_remaster.h"
#include "network_checkpoint.h"
#include "castle_boot_cache.h"
#include "native_renderer.h"
#ifdef GDL_HAVE_IMPORT
#include "import/game_data.h"
#endif
#ifdef GDL_HAS_SDL
#include "platform.h"
#include "bestiary/companion_forms.h"
#include "bestiary/scripted_forms.h"
#include "hero_roster.h"
#include "arcade_outfits.h"
#include "code_char_art.h"
#include "ui/hero_overlay.h"
#include "ui/hall_of_heroes_screen.h"
#include "select3d/select3d_overlay.h"   // select3d hook
#include "ui/profile_screen.h"
#include "input_adapter.h"
#include "netplay.h"
#include "network_analog.h"
#include "multiplayer_service.h"   // gdl::net::report_state_hash (in-session divergence check)
// Online party hold of widescreen gameplay (see hold_widescreen_gameplay below). Weak: resolved only when
// runtime/widescreen_gameplay.cpp is in the build and defines it.
#ifndef __APPLE__   // only the Windows build has it; a Mac cannot link a weak name that no file defines
namespace gdl::widescreen { void party_hold(uint8_t *rdram,size_t size,bool hold) __attribute__((weak)); }
#endif
#include "host_pause.h"
#include "audio_pacing.h"
#include "gamepad_bindings.h"
#include "pc_menu.h"
#ifdef GDL_HAVE_IMPORT
#include "ui/import_screen.h"
#include "ui/players_screen.h"
#endif
#include <SDL3/SDL.h>
#endif
#include <algorithm>
#include <sstream>
#include <ctime>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <vector>
#include "user_data_path.h"
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameW(void *module,wchar_t *name,unsigned long size);
// Scene source entry points: start_scene_source() after the settings have been
// written to the GDL_SCENE_* / GDL_HUD_* variables, set_scene_disk_path() before
// the window exists.
#include "gpu/scene_source.h"
#ifdef _MSC_VER
namespace gdl::gpu { void install_device_provider_early(); }
#else
namespace gdl::gpu { void install_device_provider_early() __attribute__((weak)); }
#endif
#ifdef _MSC_VER
namespace gdl::gpu {
void prewarm_shared_context();
bool query_hardware_info_raw(std::string &adapter_name,uint32_t &vendor_id,uint32_t &device_id,
                             uint64_t &dedicated_vram_mb,uint64_t &shared_sys_mb,
                             bool &is_uma,bool &is_software,bool &dxr_supported);
}
#else
namespace gdl::gpu {
void prewarm_shared_context() __attribute__((weak));
bool query_hardware_info_raw(std::string &adapter_name,uint32_t &vendor_id,uint32_t &device_id,
                             uint64_t &dedicated_vram_mb,uint64_t &shared_sys_mb,
                             bool &is_uma,bool &is_software,bool &dxr_supported) __attribute__((weak));
}
#endif
#endif
// Option preview capture child runs (GDL_PREVIEW_JOB, runtime/gpu/scene_preview_capture.h) hold the guest paused on
// the picture they render; always false in every other run.
static bool preview_capture_pause() {
#ifdef _WIN32
    return gdl::gpu::scene_preview_pause_requested();
#else
    return false;
#endif
}
#include "ui/option_previews.h"
#include "pc_menu.h"
#include <iostream>
#include <iomanip>
#include <thread>
// --generate-option-previews: the menu's "Generate preview images" job from the command line (docs/option_previews.md);
// waits for it and prints its progress. Exit 0 when every picture exists, 1 otherwise.
static int run_option_preview_job(const gdl::PcMenuHostInfo &about) {
    gdl::previews::JobConfig c;
    c.executable=about.executable;c.settings_file=about.settings_file;c.build=about.build;
    if(const char *root=std::getenv("GDL_DATA_ROOT"))c.data_root=root;
    c.disk_image=about.disk_image;c.rom_archive=about.rom_archive;
    std::string error;
    const auto t0=std::chrono::steady_clock::now();
    if(!gdl::previews::start_job(c,&error)){std::cerr<<"option previews: "<<error<<"\n";return 1;}
    std::string last;
    for(;;){
        const auto s=gdl::previews::job_status();
        const std::string line=s.message+" ("+std::to_string(s.done)+"/"+std::to_string(s.total)+")";
        if(line!=last){std::cout<<"option previews: "<<line<<"\n";last=line;}
        if(s.state!=gdl::previews::JobState::Running&&s.state!=gdl::previews::JobState::Cancelling) {
            std::cout<<"option previews: finished in "<<std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count()
                     <<" s in "<<gdl::previews::cache_folder(c.settings_file).string()<<"\n";
            return s.state==gdl::previews::JobState::Finished?0:1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}
#include <memory>
#include <filesystem>
#include <string>
#include <atomic>
#include <streambuf>
#include <chrono>
#include <exception>
#include <future>
#include <mutex>
#include <condition_variable>
#include <bit>
#include <bitset>
#include <thread>
#include <array>
#include <fstream>
#if defined(__linux__)
#include <unistd.h>
#endif
#include "isa_variant.h"

namespace {
// Explicit diagnostic only. Installing the DSP trace hook selects scalar DSP
// execution, so its elapsed wall time must never be used as a speed benchmark.
class DspProfile {
    gdl::Machine &machine;
    uint64_t first_cycle,total=0,changes=0;
    std::array<uint64_t,0x4000> counts{};
    std::array<uint32_t,0x4000> opcodes{};
public:
    DspProfile(gdl::Machine &owner,uint64_t start):machine(owner),first_cycle(start){
        gdl_hardware_set_dcs_instruction_callback([](uint16_t pc,uint32_t opcode,void* opaque){
            auto &self=*static_cast<DspProfile*>(opaque);
            if(self.machine.ctx.cycles<self.first_cycle)return;
            pc&=0x3fff;
            if(self.counts[pc]&&self.opcodes[pc]!=opcode)++self.changes;
            ++self.counts[pc];self.opcodes[pc]=opcode;++self.total;
        },this);
    }
    ~DspProfile(){gdl_hardware_set_dcs_instruction_callback(nullptr,nullptr);}
    void save(const std::string &path,const gdl::OutputPathGuard &guard){
        gdl_hardware_set_dcs_instruction_callback(nullptr,nullptr);
        std::array<uint32_t,0x4000> program{};
        if(!gdl_hardware_copy_dcs_program(program.data(),program.size()))
            throw std::runtime_error(gdl_hardware_last_error());
        guard.validate_output(path,"DSP profile");
        if(std::filesystem::exists(path))throw std::runtime_error("DSP profile output already exists");
        std::ofstream out(path,std::ios::binary);
        if(!out)throw std::runtime_error("cannot create DSP profile");
        out<<"{\"format\":\"GDL_DSP_PC_PROFILE_V1\",\"start_cpu_cycle\":"<<first_cycle
           <<",\"end_cpu_cycle\":"<<machine.ctx.cycles<<",\"instructions\":"<<total
           <<",\"opcode_changes_observed\":"<<changes<<",\"pcs\":[";
        bool first=true;
        for(unsigned pc=0;pc<counts.size();++pc)if(counts[pc]){
            if(!first)out<<',';first=false;
            out<<"{\"pc\":"<<pc<<",\"count\":"<<counts[pc]<<",\"last_opcode\":"<<opcodes[pc]<<'}';
        }
        out<<"],\"final_program_words\":[";
        for(unsigned pc=0;pc<program.size();++pc){if(pc)out<<',';out<<program[pc];}
        out<<"]}\n";
        out.close();
        if(!out)throw std::runtime_error("cannot write DSP profile");
    }
};
// Fast boot (setting skip_boot): while set, the window run does not pace the game
// to real time and does not play its picture or sound, so the arcade's start-up
// screens pass in a moment. The game itself runs exactly as always.
static std::atomic<bool> g_fast_boot{false};
// Fast loading (setting fast_loading, default ON; GDL_FAST_LOADING=0/1 overrides; GDL_FAST_LOADING_LOG=1 logs each load).
// Between the journey hub and a level the arcade shows the map screen (0x400E: the world load plus a fixed countdown), the
// level's intro movie (0x400D) and one long first frame (0x400B): about 10.5 s of which the load itself is a fraction.
// Keep the map paced for reading and narration. Fast loading skips the level movie through its own end path and
// runs ahead during that movie, the first frame and any non-gameplay, non-map frame unfinished for six
// fields (a synchronous load: the picture is frozen), runs ahead of real time: the simulation runs unpaced with
// the same re-anchoring of the pacing origin as fast boot, ending when the state changes. Never in online play, the stock
// arcade view (its settings turn it off), the attract demos, castle preparation, or while the game is paused / a menu is open.
// Audio: the arcade-exact capture is untouched. The host playback of the DCS layer fades out over 30 ms when the run-ahead starts,
// the blocks produced meanwhile are discarded on the host side (silence is queued at the rate real time would have played it,
// so the host queue keeps its depth and never runs dry), and it fades back in over 30 ms when pacing returns to 1:1 (AudioRoute::block).
// Nothing is ever played sped up or chopped.
static std::atomic<bool> g_fast_loading_pref{false};   // the player's setting, written by the UI thread (LiveInput::shape_inputs) and at start
static const int g_fast_loading_env=[]{const char *v=std::getenv("GDL_FAST_LOADING");return v&&*v?(*v=='0'?0:1):-1;}();
static const bool g_fast_loading_log=std::getenv("GDL_FAST_LOADING_LOG")!=nullptr;
// What the DCS board has been outputting (simulation thread: AudioRoute::block writes, host_poll reads).
struct DcsActivity {
    static constexpr int kQuietPeak=3;            // 16-bit sample peak at or below this counts as silence (-80 dBFS); log only
    uint64_t quiet_us=0;                           // audio time since the last block with sound; log only
    bool forward=false;                            // fast loading is running ahead
    int fade_mode=0;double gain=1.0;               // host playback: 0 normal, 1 fading out, 2 muted, 3 fading in
    uint64_t forward_us=0;                         // audio time queued since forward began (the muted stretch is paced to real time)
    std::chrono::steady_clock::time_point forward_since{};
    int log_peak=0,win_peak=0;uint64_t log_loud_blocks=0,log_blocks=0,win_us=0;   // GDL_FAST_LOADING_LOG: the load's own statistics
};
static DcsActivity g_dcs_activity;
// State of the fast-loading run-ahead through a level-load screen (host_poll).
struct FastLoad {
    static constexpr uint32_t kLoadingState=0x400Du,kSoundLogPos=0x801540FCu;
    bool on=false;uint64_t begin_cycles=0;
    std::chrono::steady_clock::time_point begin_wall{};uint32_t loads=0;uint64_t total_cycles=0;double total_wall=0;
    uint32_t log_state=~0u;uint64_t log_state_cycles=0;uint64_t why_polls[7]={};   // polls in the load state: 0 run ahead, 1 not allowed
    bool paused_now=false;   // the game was paused (menu, focus) since the last poll: no run-ahead for this poll
    bool allowed=false;      // the last poll's outside conditions (setting, no party, no demo, no replay)
    // True while this poll runs unpaced. `allowed`: every outside condition holds (setting, no party, no demo ...).
    // `level_movie`: the movie of state 0x400D is a level's intro (not a story movie). `stalled`: a frozen loading frame.
    bool decide(uint32_t state,bool allowed,bool level_movie,bool stalled) {
        unsigned why=0;
        if(!allowed||paused_now)why=1;else if(!(state==0x400Bu||(state==kLoadingState&&level_movie)||(stalled&&state!=0x400Eu)))why=2;
        if(state==kLoadingState)++why_polls[why];
        return why==0;
    }
    void begin(uint64_t cycles){
        on=true;begin_cycles=cycles;begin_wall=std::chrono::steady_clock::now();
        g_dcs_activity.forward=true;g_dcs_activity.forward_us=0;g_dcs_activity.forward_since=begin_wall;
    }
    void end(uint64_t cycles,const char *why){
        on=false;g_dcs_activity.forward=false;
        const double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin_wall).count(),game=double(cycles-begin_cycles)/250e6;
        ++loads;total_cycles+=cycles-begin_cycles;total_wall+=wall;
        if(g_fast_loading_log)std::cout<<"Fast loading: ran "<<game<<" game s in "<<wall<<" wall s ("<<why<<"), game time "<<double(cycles)/250e6<<" s"<<std::endl;
    }
};
// GDL_UNPACED=1 (scripted runs: demo recording and preparation): never wait for real time.
static const bool g_unpaced=[]{const char *v=std::getenv("GDL_UNPACED");return v&&*v=='1';}();
// GDL_UNPACED_UNTIL=SECONDS: unpaced until that much game time, then real-time pacing from there (benchmark lead-in).
static const uint64_t g_unpaced_until=[]{const char *v=std::getenv("GDL_UNPACED_UNTIL");return v&&*v?uint64_t(std::max(0.0,std::atof(v))*250e6):uint64_t(0);}();
// The attract sequence's current game state (G_ATR_STATE, src/ui/attract.h);
// 0x8000 is the credits scroll; fast boot finishes at the following attract screen.
static constexpr uint32_t kAttractStateAddress=0x8020170Cu,kAttractCredits=0x8000u;
static uint32_t guest_word(const gdl::Machine &machine,uint32_t address) {
    const size_t offset=address&0x1FFFFFFFu;uint32_t value=0;
    if(offset+4<=machine.ram.size())std::memcpy(&value,machine.ram.data()+offset,4);
    return value;
}
static uint32_t guest_half(const gdl::Machine &machine,uint32_t address) {
    const size_t offset=address&0x1FFFFFFFu;uint16_t value=0;
    if(offset+2<=machine.ram.size())std::memcpy(&value,machine.ram.data()+offset,2);
    return value;
}
// The arcade's start-up (GameInit, src/game/game_main.c) has listed the realms' data files: WorldDataOpen 0x8004E868
// allocated their buffer (G_WORLD_DATA_BUF, 0 from a board reset on). START held before that makes GameInit's own
// AttractStart(0x8000) go to the high scores, which loads the next demo's world at once: the game stops with
// "No world data: test" until the watchdog reboots the board, 13 s later.
static bool board_started(const gdl::Machine &machine) {return guest_word(machine,0x80191E0Cu)!=0;}
// The PC title menu draws the logo itself: while it shows, the attract's own LOGO_B blit (AttractLogoShow
// 0x80080B70, G_ATR_LOGO 0x80155638, hidden byte +4 as the game's own HUD toggles use) is hidden and the
// "FREE"/"PLAY" strings CreditsDraw 0x80018530 prints read empty. Both come back the moment the menu is gone
// (idle fly-overs, character select, play). The blit is touched only while it still sits at AttractLogoShow's
// position: its pool slot is reused once the logo is freed.
// Wanted by the UI thread (the title menu shows); applied by the simulation thread at a host poll, never while a
// party runs: a write from the UI thread landed at a different instruction on every PC.
static std::atomic<bool> g_hide_attract_extras{false};
static void hide_attract_extras(gdl::Machine &machine,bool hide) {
    static constexpr uint32_t kLogo=0x80155638u,kFree=0x80126550u,kPlay=0x80126558u;
    static uint8_t saved[2]={0,0};
    static uint32_t hidden_logo=0;
    const auto byte=[&](uint32_t a){const size_t o=a&0x1FFFFFFFu;return o<machine.ram.size()?machine.ram[o]:uint8_t(0);};
    const auto is_logo=[&](uint32_t b){
        if(!b||(b&0x1FFFFFFFu)+0x10u>machine.ram.size())return false;
        const int16_t x=int16_t(guest_half(machine,b+8u)),y=int16_t(guest_half(machine,b+0xAu));
        return x==0x170&&(y==-0xEC||y==-0x130);
    };
    const uint32_t strings[2]={kFree,kPlay};const char *words[2]={"FREE","PLAY"};
    for(int i=0;i<2;++i) {
        const uint8_t first=byte(strings[i]);
        if(hide&&first==uint8_t(words[i][0])&&byte(strings[i]+1)==uint8_t(words[i][1])){saved[i]=first;machine.write(strings[i],1,0);}
        else if(!hide&&saved[i]&&first==0){machine.write(strings[i],1,saved[i]);saved[i]=0;}
    }
    const uint32_t logo=guest_word(machine,kLogo);
    if(hide&&is_logo(logo)){if(byte(logo+4u)==0){machine.write(logo+4u,1,1);hidden_logo=logo;}}
    else if(hidden_logo){if(hidden_logo==logo&&is_logo(logo)&&byte(logo+4u)==1)machine.write(logo+4u,1,0);hidden_logo=0;}
    if(hide&&hidden_logo&&hidden_logo!=logo)hidden_logo=0;
}
// Online drop-out (docs/multiplayer.md): a hero whose seat is empty in the authoritative
// tick (its player left or lost connection) dies the way the autoplay "die" end does:
// health to 1, and the game's own drain ends it, runs the continue countdown and frees
// the slot for the next player to coin in. Every peer applies it at the same tick from
// the same guest state and seat mask, so the lockstep timeline stays identical.
static void retire_unseated_heroes(gdl::Machine &machine,std::uint16_t unseated) {
    if(!(unseated&0xFu))return;
    const uint32_t state=guest_word(machine,0x8021CC00u),in_game=guest_word(machine,0x8021CC44u);
    if((state&0xC000u)!=0x4000u)return;
    for(unsigned p=0;p<4;++p) {
        if(!((unseated>>p)&1u)||!((in_game>>p)&1u))continue;
        const uint32_t base=0x8021E3F0u+p*0x964u;
        const uint32_t pstate=guest_word(machine,base+0xC8u);
        if(pstate==11u) { // unseated player in continue countdown: expire immediately so a drop-in cannot hijack them
            const size_t sec_off=(base+0x94Cu)&0x1FFFFFFFu,fld_off=(base+0x950u)&0x1FFFFFFFu;
            if(sec_off+4<=machine.ram.size()&&fld_off+4<=machine.ram.size()) {
                const uint32_t zero=0;
                std::memcpy(machine.ram.data()+sec_off,&zero,4);
                std::memcpy(machine.ram.data()+fld_off,&zero,4);
            }
            continue;
        }
        if(pstate!=1u)continue; // only a hero in play
        const size_t offset=(base+0x758u)&0x1FFFFFFFu;
        if(offset+4>machine.ram.size())continue;
        float health;std::memcpy(&health,machine.ram.data()+offset,4);
        if(!std::isfinite(health)||health<=1.0f)continue;
        const float one=1.0f;std::memcpy(machine.ram.data()+offset,&one,4);
        std::cout<<"Multiplayer: player "<<p+1<<" left; their hero falls"<<std::endl;
    }
}
#ifdef GDL_HAS_SDL
// What the front end and the controller remap need to know about the game,
// read from guest RAM (never written). docs/pc_front_end.md has the sources:
// g_gameState 0x8021CC00 and the players-in-game bits 0x8021CC44
// (src/game/camera.h), player state +0xC8 of the 0x964-byte records at
// 0x8021E3F0 (docs/game_state_map.md), and the I/O ASIC library's coin
// counters (0x8020E1E8 ready, 0x8020E200 six coin counters, 0x8020E20C their
// mask, 0x8020E214 pricing word: bit 0 free play, bits 5-8 coins per credit
// minus one; ioasic_800d1d08 / 800d1c5c in the original program).
static uint32_t game_status(const gdl::Machine &machine,bool booting,unsigned departing=0) {
    const uint32_t state=guest_word(machine,0x8021CC00u),in_game=guest_word(machine,0x8021CC44u);
    // GameInit already runs in state 0x8002, before there is an attract: START must wait for the end of the start-up.
    const bool attract=state>=0x8000u&&state<=0x8008u&&board_started(machine);
    uint32_t status=gdl::Platform::StatusValid;
    for(unsigned p=0;p<4;++p) {
        const uint32_t player=guest_word(machine,0x8021E3F0u+p*0x964u+0xC8u);
        const bool joined=(in_game>>p)&1u;
        // START is read only to take a credit: to start a game (attract, game
        // over), to join one, to continue (state 11) and to buy health. The
        // first three need it from a player who is not playing.
        const bool route=state!=0x8009u&&(attract||state==0x4014u||!joined||player==0||player==11);
        if(joined&&((departing>>p)&1u))continue;   // an AI hero still leaving: its seat's player joins once it is out
        if(route)status|=1u<<p;
        if(joined&&player==1&&(state&0xC000u)==0x4000u)status|=0x10u<<p;
    }
    if(attract&&!booting)status|=gdl::Platform::StatusAttractReady;
    if(booting)status|=gdl::Platform::StatusBooting;
    if(in_game&&(state&0xC000u)==0x4000u)status|=gdl::Platform::StatusGameRunning;
    if(guest_word(machine,0x8020E1E8u)&0xFFu) {
        const uint32_t pricing=guest_word(machine,0x8020E214u),mask=guest_word(machine,0x8020E20Cu);
        if(pricing&1u)status|=gdl::Platform::StatusFreePlay|(255u<<gdl::Platform::StatusCreditsShift);
        else {
            uint32_t coins=0;
            for(unsigned k=0;k<6;++k)if(!((mask>>k)&1u))coins+=guest_half(machine,0x8020E200u+2u*k);
            const uint32_t whole=std::min<uint32_t>(255u,coins/(((pricing>>5)&0xFu)+1u));
            status|=whole<<gdl::Platform::StatusCreditsShift;
        }
    }
    return status;
}
// Hero panels and the title's saved heroes (runtime/hero_roster.*): guest RAM and a copy of the
// battery-backed NVRAM (re-read twice a second), read on the simulation thread, never written.
static void hero_roster_poll(const gdl::Machine &machine) {
    static std::vector<uint8_t> nvram(32768);
    // The copy brings every device up to date, so it is taken at fixed game times (twice a game second), never
    // at wall-clock times: every PC of a party then does it at the same instruction.
    static uint64_t next_cycle=0,last_cycle=0;
    const auto now=std::chrono::steady_clock::now();
    const uint64_t cycle=machine.ctx.cycles;
    if(cycle<last_cycle)next_cycle=0;   // an earlier state was loaded
    last_cycle=cycle;
    const bool fresh=cycle>=next_cycle&&gdl_hardware_copy_nvram(nvram.data(),nvram.size());
    if(fresh)next_cycle=(cycle/125000000ull+1ull)*125000000ull;
    gdl::hero_roster::poll({machine.ram.data(),machine.ram.size()},fresh?nvram.data():nullptr,nvram.size(),
                           std::chrono::duration<double>(now.time_since_epoch()).count());
    gdl::code_char_art::poll({machine.ram.data(),machine.ram.size()});   // code characters' HD select columns
}
// Cabinet volume lock (play mode; the cabinet volume buttons are not bound): operator adjustment 0x4A
// (low byte game volume 0-255, high byte attract volume) is held at 0xFFFF, full game volume with attract
// at 100% of it; the PC master volume does the adjusting. It is written into the game's decoded EEPROM
// image in RAM the way eeprom_write_field (0x800CB050, src/os/eeprom.c) places a field, without marking
// the record dirty: every later read (the 0x55AA volume sends, ioasic_800d30e8) and the operator
// menu's Adjust Volume see it, and it reaches the CMOS file whenever the game rewrites that record.
static void lock_cabinet_volume(gdl::Machine &machine) {
    constexpr uint32_t kLayout=0x8013DF68u,kNibbles=0x8020D7C0u,kLowBytes=0x8020D848u,kField=0x4Au,kValue=0xFFFFu;
    const uint32_t layout=guest_word(machine,kLayout+4u*kField);
    if(!layout)return;                                   // game image not loaded yet
    auto byte=[&](uint32_t a)->uint8_t*{const size_t o=a&0x1FFFFFFFu;return o<machine.ram.size()?machine.ram.data()+o:nullptr;};
    uint32_t value=kValue;
    if(const unsigned low=layout&31u){if(auto *b=byte(kLowBytes+low-1u))*b=uint8_t(value);value>>=8;}
    unsigned pos=(layout>>5)&0x1ffu,count=((layout>>14)&7u)+1u;
    uint32_t at=kNibbles+(pos>>1);
    if(pos&1u){if(auto *b=byte(at))*b=uint8_t((*b&15u)|(value<<4));++at;value>>=4;--count;}
    for(;count>=2;count-=2,++at,value>>=8)if(auto *b=byte(at))*b=uint8_t(value);
    if(count)if(auto *b=byte(at))*b=uint8_t((*b&0xf0u)|(value&15u));
}
// Help message 0x0C ("insert coins to buy health") speaks S_INSERTCOINS (0x100F8); buying health is on a button now,
// so its sound field (HelpMessage.sound, table 0x80156010, stride 0x1C) is cleared; the text still shows.
static void silence_insert_coins_voice(gdl::Machine &machine) {
    const size_t offset=(0x80156010u+0x0Cu*0x1Cu+0x18u)&0x1FFFFFFFu;
    if(offset+4>machine.ram.size())return;
    uint32_t value=0;std::memcpy(&value,machine.ram.data()+offset,4);
    if(value==0x100F8u){value=0;std::memcpy(machine.ram.data()+offset,&value,4);}
}
// Skip through the normal movie end path (src/game/movie.c MoviePlayFrame / MovieUpdate).
// - level intro movie (0x400D, G_RUNE_MOVIE_MODE 1 only: the story movies 0x27 / 0x28 are never touched): its soundtrack
//   is not started when that is still ahead, and the play time is moved past the last frame and the fade-out, so the next
//   MovieUpdate reports the end exactly as after the last frame. Looping movies and odd table values are left alone.
static void fast_load_skip(gdl::Machine &machine) {
    const auto rd=[&](uint32_t a){return int32_t(guest_word(machine,a));};
    const uint32_t state=guest_word(machine,0x8021CC00u);
    if(state!=0x400Du||rd(0x801923D8u)!=1||rd(0x801923B8u)!=0)return;   // G_RUNE_MOVIE_MODE, G_RUNE_MOVIE_DONE
    const int32_t movie=rd(0x8021CEA0u);                                // G_MOVIE
    if(movie<0||movie>=64)return;
    const uint32_t def=0x8015463Cu+uint32_t(movie)*0x28u;               // G_MOVIES[movie]
    const int32_t first=rd(def+4),last=rd(def+8),rate=rd(def+0xC),fade_in=rd(def+0x18),fade_out=rd(def+0x1C);
    if((uint32_t(rd(def+0x10))&0x10000u)||rate<=0||rate>120||last<first||last-first>100000||fade_in<0||fade_in>3600||fade_out<0||fade_out>3600)return;
    if(rd(0x801923D4u)>=0)machine.write(0x801923D4u,4,0xFFFFFFFFu);     // G_MOVIE_SOUND_DELAY: soundtrack not started yet
    const int32_t end=fade_in+((last-first)*60)/rate+fade_out+2;
    if(rd(0x80192500u+8)<end)machine.write(0x80192500u+8,4,uint32_t(end));   // G_MOVIE_PLAY.elapsed
}
// RuneMapScreenUpdate counts down in fields while animating the route and loading the world.
// Allow for the incoming dissolve when fast loading goes straight from the map into play.
static void hold_map_for_announcer(gdl::Machine &machine, bool fast_loading) {
    constexpr uint32_t kGameState = 0x8021CC00u;
    constexpr uint32_t kQueue1Count = 0x801916CCu; // G_GS_QUEUE_COUNTS + 4 (announcer queue 1)
    constexpr uint32_t kMapCount = 0x80191F5Cu;    // G_MAP_COUNT (fields left on the map screen)
    constexpr uint32_t kMapTime = 0x80191F60u;     // G_MAP_TIME (fields elapsed on the map screen)
    constexpr int32_t kTailFields = 12;            // 0.2 s natural beat after speech finishes
    constexpr int32_t kMaxMapFields = 720;         // 12 s safety cap
    if (guest_word(machine, kGameState) != 0x400Eu) return;
    const int32_t q1 = int32_t(guest_word(machine, kQueue1Count));
    const int32_t elapsed = int32_t(guest_word(machine, kMapTime));
    if (elapsed < 0 || elapsed >= kMaxMapFields) return;
    constexpr int32_t kFastMapFields = 3 * 60;
    const int32_t tail = q1 > 0 && q1 <= 16 ? kTailFields : 0;
    const int32_t minimum = fast_loading ? std::max(tail, kFastMapFields - elapsed) : tail;
    if (!minimum) return;
    const size_t off = kMapCount & 0x1FFFFFFFu;
    if (off + 4 > machine.ram.size()) return;
    int32_t left = 0;
    std::memcpy(&left, machine.ram.data() + off, 4);
    if (left < minimum) {
        left = minimum;
        std::memcpy(machine.ram.data() + off, &left, 4);
    }
}
// The same message's text still says "insert coins to buy health"; the hint now names the real buttons (Y on a controller,
// H on the keyboard). The string is rewritten in place (same length, so every offset stays valid) in the game's text data:
// G_TEXT_MESSAGES 0x8021CE00 {lines, first line, ...} (0x14 bytes), TOFF 0x8021CE04, TEXT 0x8021CE0C (src/ui/text.c).
static void retitle_insert_coins_text(gdl::Machine &machine) {
    const auto rd=[&](uint32_t guest,uint32_t &out){const size_t at=guest&0x1FFFFFFFu;if(at+4>machine.ram.size())return false;std::memcpy(&out,machine.ram.data()+at,4);return true;};
    uint32_t help_text=0,messages=0,offsets=0,data=0;
    if(!rd(0x80156010u+0x0Cu*0x1Cu+0x10u,help_text)||!rd(0x8021CE00u,messages)||!rd(0x8021CE04u,offsets)||!rd(0x8021CE0Cu,data))return;
    if(int32_t(help_text)<0||help_text>100000u||!messages||!offsets||!data)return;
    uint32_t lines=0,line0=0;
    if(!rd(messages+help_text*0x14u,lines)||!rd(messages+help_text*0x14u+4u,line0)||lines==0||lines>4u||line0>100000u)return;
    for(uint32_t k=0;k<lines;++k) {
        uint32_t off=0;
        if(!rd(offsets+(line0+k)*4u,off))return;
        const size_t at=size_t(data+off)&0x1FFFFFFFu;
        if(at+32>machine.ram.size())return;
        char *text=reinterpret_cast<char*>(machine.ram.data()+at);
        if(text[0]!='i'&&text[0]!='I')continue;   // rewritten already (every poll after the first), or another line
        std::string have;for(int n=0;n<31&&text[n];++n)have+=text[n];
        std::string lower=have;for(char &c:lower)c=char(std::tolower(static_cast<unsigned char>(c)));
        if(lower!="insert coins to buy health")continue;
        const bool upper=have.find_first_of("abcdefghijklmnopqrstuvwxyz")==std::string::npos;
        const std::string hint=upper?"PRESS Y OR H TO BUY HEALTH":"Press Y or H to buy health";
        std::memcpy(text,hint.c_str(),hint.size()+1);   // 26 characters, as the original
        return;
    }
}
#endif
class AudioRoute {
public:
    explicit AudioRoute(gdl::Machine &owner):machine(owner){}
    ~AudioRoute(){gdl_hardware_set_dcs_stem_callback(nullptr,nullptr);gdl_hardware_set_dcs_stems(nullptr,0);gdl_hardware_set_dcs_pcm_callback(nullptr,nullptr);}
    gdl::Machine &machine;
    std::unique_ptr<gdl::PcmCapture> capture;
    // Music/voice stems (docs/audio/STEMS.md): roles requested of the board (one shadow each) and the previous request,
    // because a request takes effect at the board's next call and a block in flight still has the old shadows.
    std::vector<uint8_t> roles_now,roles_before;
    // Diagnostics: GDL_STEM_CAPTURE=prefix writes prefix.<role>.gdlpcm for the roles in GDL_STEM_ROLES (default
    // "music,voice"; identity and rest are self-test roles) in headless runs.
    std::vector<std::unique_ptr<gdl::PcmCapture>> stem_capture;
    bool stems_forced=false;
    // A fast-boot start (skip_boot) runs the arcade start-up unseen and unpaced, so it goes without the shadow stem boards;
    // block() asks for them when the game becomes visible (a shadow can start on a running board, Dcs2::apply_roles).
    bool fast_boot=false;
    // Diagnostics: GDL_STEM_DELAY_BLOCKS=N asks for the forced stems only at block N (a clone from a running board).
    std::vector<uint8_t> forced_roles;unsigned delay_blocks=0,blocks_seen=0;bool forced_sent=true;
    void request_roles(std::vector<uint8_t> roles) {
        if(roles==roles_now)return;
        roles_before=roles_now;roles_now=std::move(roles);
        gdl_hardware_set_dcs_stems(roles_now.data(),unsigned(roles_now.size()));
    }
    // Which stem is which in a delivered block: the new request once its shadows exist, else the old one.
    const std::vector<uint8_t> *roles_for(unsigned count) const {
        if(count==roles_now.size())return &roles_now;
        if(count==roles_before.size())return &roles_before;
        return nullptr;
    }
#ifdef GDL_HAS_SDL
    gdl::Platform *platform=nullptr;
#endif
#ifdef GDL_HAS_SDL
    // reverb=realm: acoustic character of the current realm (docs/game_state_map.md:
    // 0x8021CE90 current realm, 0x8021CC00 game state, 0x400F = in play). Read-only
    // guest access on the simulation thread, only for host playback.
    void update_room() const {
        if(gdl::host_audio_enhancement().reverb!=gdl::AudioEnhanceOptions::Reverb::Realm)return;
        using R=gdl::AudioRoom;
        R room=R::Unknown;
        if(guest_word(machine,0x8021CC00u)==0x400Fu) {
            static constexpr R by_realm[13]={R::Unknown,R::Hall,R::Cavern,R::OpenAir,R::OpenAir,R::Hall,R::Cavern,
                                             R::OpenAir,R::OpenAir,R::Cavern,R::Hall,R::OpenAir,R::Chamber};
            const uint32_t realm=guest_word(machine,0x8021CE90u);
            if(realm<13)room=by_realm[realm];
        }
        gdl::set_host_audio_room(room);
    }
    // The music file the game hands to the stream driver (G_GS_PATH_BUF): the music remaster reads the same one from the
    // disk (audio_remaster.h). Read-only guest access on the simulation thread, only for host playback.
    std::string music_track;
    void update_music_track() {
        static constexpr char folder[]="/d0/audio/streams/";
        static constexpr size_t at=0x0022BA50u,longest=64,skip=sizeof folder-1;
        std::string name;
        if(gdl::host_audio_enhancement().music!=gdl::AudioEnhanceOptions::Music::Original&&machine.ram.size()>=at+longest) {
            const char *path=reinterpret_cast<const char*>(machine.ram.data()+at);
            if(!std::memcmp(path,folder,skip))name.assign(path+skip,strnlen(path+skip,longest-skip));
        }
        if(name==music_track)return;
        music_track=name;gdl::set_host_music_track(name.c_str());
    }
#endif
    // One DCS block. stems: one block per shadow board (count of them), null when none run.
    void block(const int16_t *samples,size_t frames,uint32_t numerator,uint32_t denominator,const int16_t *const *stems,unsigned count) {
        try {
            if(capture)capture->write(samples,frames,numerator,denominator);
            // Silence tracking for fast loading (read only; costs one pass over the block).
            bool silent_block=true;
            {
                int peak=0;
                for(size_t i=0,n=frames*2;i<n;++i){const int v=samples[i]<0?-int(samples[i]):int(samples[i]);if(v>peak)peak=v;}
                auto &act=g_dcs_activity;
                silent_block=peak<=DcsActivity::kQuietPeak;
                const uint64_t us=numerator?uint64_t(frames)*1000000ull*denominator/numerator:0ull;
                if(silent_block)act.quiet_us+=us;else act.quiet_us=0;
                if(g_fast_loading_log) {
                    act.log_peak=std::max(act.log_peak,peak);++act.log_blocks;if(!silent_block)++act.log_loud_blocks;
                    act.win_peak=std::max(act.win_peak,peak);act.win_us+=us;
                    if(act.win_us>=500000){std::cout<<"DCS level at game time "<<double(machine.ctx.cycles)/250e6<<" s: peak "<<act.win_peak<<" in the last "<<act.win_us/1000<<" ms of sound, state 0x"<<std::hex<<guest_word(machine,0x8021CC00u)<<std::dec<<std::endl;act.win_peak=0;act.win_us=0;}
                }
            }
            gdl::sound_events_poll(machine.ram.data(),machine.ram.size());
            gdl::sound_engine_poll(machine.ram.data(),machine.ram.size());
            gdl::stems_poll(machine.ram.data(),machine.ram.size());
            if(!forced_sent&&++blocks_seen>=delay_blocks){forced_sent=true;request_roles(forced_roles);}
            const std::vector<uint8_t> *roles=stems&&count?roles_for(count):nullptr;
            if(roles&&!stem_capture.empty()&&stem_capture.size()==roles->size())
                for(unsigned i=0;i<count;++i)stem_capture[i]->write(stems[i],frames,numerator,denominator);
            const int16_t *music=nullptr,*voice=nullptr;
            if(roles)for(unsigned i=0;i<count&&i<roles->size();++i) {
                if((*roles)[i]==uint8_t(gdl::StemRole::Music))music=stems[i];
                else if((*roles)[i]==uint8_t(gdl::StemRole::Voice))voice=stems[i];
            }
#ifdef GDL_HAS_SDL
            if(platform&&!stems_forced&&g_fast_boot.load(std::memory_order_relaxed))request_roles({});   // a board reset boots unseen again
            if(platform&&!g_fast_boot.load(std::memory_order_relaxed)) {
                update_room();
                update_music_track();
                if(!stems_forced) {
                    request_roles(roles_from_settings());
                }
                // Fast loading fades (see g_fast_loading_pref): host playback only; the capture above is untouched.
                auto &act=g_dcs_activity;
                if(act.forward){if(act.fade_mode==0||act.fade_mode==3)act.fade_mode=1;}
                else if(act.fade_mode==1||act.fade_mode==2)act.fade_mode=3;
                if(act.fade_mode==0)platform->submit_dcs_audio(samples,frames,numerator,denominator,music,voice);
                else {
                    const uint64_t us=numerator?uint64_t(frames)*1000000ull*denominator/numerator:0ull;
                    const double step=numerator?double(denominator)/(double(numerator)*0.030):1.0;   // 30 ms ramp
                    bool queue_it=true;
                    if(act.fade_mode==2) {
                        // muted: silence at the rate real time would have played it, so the host queue keeps its depth
                        const auto wall_us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-act.forward_since).count());
                        if(act.forward_us>wall_us)queue_it=false;else act.forward_us+=us;
                    }
                    if(queue_it) {
                        std::vector<float> g(frames);
                        for(size_t i=0;i<frames;++i) {
                            if(act.fade_mode==1)act.gain=std::max(0.0,act.gain-step);
                            else if(act.fade_mode==3)act.gain=std::min(1.0,act.gain+step);
                            g[i]=float(act.gain);
                        }
                        if(act.fade_mode==1){act.forward_us+=us;if(act.gain<=0.0)act.fade_mode=2;}
                        else if(act.fade_mode==3&&act.gain>=1.0)act.fade_mode=0;
                        auto faded=[&](const int16_t *src)->std::vector<int16_t>{
                            std::vector<int16_t> out(frames*2);
                            for(size_t i=0;i<frames*2;++i)out[i]=int16_t(std::lround(float(src[i])*g[i/2]));
                            return out;
                        };
                        const auto main_mix=faded(samples);
                        std::vector<int16_t> music_fade,voice_fade;
                        if(music)music_fade=faded(music);
                        if(voice)voice_fade=faded(voice);
                        platform->submit_dcs_audio(main_mix.data(),frames,numerator,denominator,music?music_fade.data():nullptr,voice?voice_fade.data():nullptr);
                    }
                }
            }
#endif
            (void)music;(void)voice;
            machine.trace_event("dcs_pcm",machine.ctx.pc,numerator,frames);
        }catch(const std::exception &e){throw gdl::Stop("audio_output",e.what(),machine.ctx.pc,0);}
    }
    // The roles the settings ask for now (music and voice stems).
    static std::vector<uint8_t> roles_from_settings() {
        const auto options=gdl::host_audio_enhancement();
        std::vector<uint8_t> want;
        if(options.wants_music_stem())want.push_back(uint8_t(gdl::StemRole::Music));
        if(options.wants_voice_stem())want.push_back(uint8_t(gdl::StemRole::Voice));
        return want;
    }
    void install() {
        if(const char *prefix=std::getenv("GDL_STEM_CAPTURE");prefix&&*prefix) {
            std::string list=std::getenv("GDL_STEM_ROLES")?std::getenv("GDL_STEM_ROLES"):"music,voice";
            std::vector<uint8_t> roles;
            for(size_t at=0;at<=list.size();) {
                size_t end=list.find(',',at);if(end==std::string::npos)end=list.size();
                const std::string name=list.substr(at,end-at);at=end+1;
                const char *roles_names[4]={"identity","music","voice","rest"};
                for(unsigned r=0;r<4;++r)if(name==roles_names[r]) {
                    roles.push_back(uint8_t(r));
                    stem_capture.push_back(std::make_unique<gdl::PcmCapture>(std::string(prefix)+"."+name+".gdlpcm",uint64_t(1)<<26,nullptr));
                }
            }
            stems_forced=true;
            if(const char *d=std::getenv("GDL_STEM_DELAY_BLOCKS");d&&*d){forced_roles=roles;delay_blocks=unsigned(std::strtoul(d,nullptr,10));forced_sent=false;}
            else request_roles(roles);
        }
#ifdef GDL_HAS_SDL
        // From the settings, before the board runs; a fast boot asks later, in block().
        if(platform&&!stems_forced&&!fast_boot)request_roles(roles_from_settings());
#endif
        gdl_hardware_set_dcs_pcm_callback([](const int16_t *samples,size_t frames,uint32_t numerator,uint32_t denominator,void *opaque){
            static_cast<AudioRoute*>(opaque)->block(samples,frames,numerator,denominator,nullptr,0);
        },this);
        gdl_hardware_set_dcs_stem_callback([](const int16_t *mix,const int16_t *const *stems,unsigned count,size_t frames,uint32_t numerator,uint32_t denominator,void *opaque){
            static_cast<AudioRoute*>(opaque)->block(mix,frames,numerator,denominator,stems,count);
        },this);
    }
    void finish() {
        for(auto &c:stem_capture)c->finish();
        if(!stem_capture.empty()||!roles_now.empty()) {
            uint64_t blocks=0,desyncs=0,overflow=0;double seconds=0;const unsigned shadows=gdl_hardware_dcs_stem_state(&blocks,&desyncs,&seconds,&overflow);
            std::fprintf(stderr,"DCS stems: shadow boards used about %.1f s of wall time (every 64th call sampled); shadow FIFO pushes past the real capacity: %llu\n",seconds,(unsigned long long)overflow);
            auto &t=gdl::dcs_stem_stats;
            std::fprintf(stderr,"DCS stems: %u shadows, %llu blocks, %llu lock-step losses; plays %llu muted %llu replies %llu volume cmds %llu muted %llu "
                "stream volume cmds %llu muted %llu unsynced %llu narrator plays %llu\n",
                shadows,(unsigned long long)blocks,(unsigned long long)desyncs,(unsigned long long)t.plays.load(),(unsigned long long)t.muted.load(),
                (unsigned long long)t.replies.load(),(unsigned long long)t.volume_cmds.load(),(unsigned long long)t.volume_muted.load(),
                (unsigned long long)t.stream_starts.load(),(unsigned long long)t.stream_muted.load(),(unsigned long long)t.unsynced.load(),
                (unsigned long long)t.narrator_plays.load());
        }
    }
};
class VideoRoute {
public:
    gdl::FrameStore frames;
    explicit VideoRoute(gdl::Machine &owner,gdl::FrameGallery *gallery=nullptr):machine(owner),gallery_(gallery){
        gdl_hardware_set_frame_callback([](const uint32_t *pixels,uint32_t width,uint32_t height,
            uint64_t sequence,uint64_t ticks,uint64_t period,void *opaque){
            static_cast<VideoRoute*>(opaque)->deliver([&](gdl::FrameStore &frames){frames.publish(pixels,width,height,sequence,ticks,period);},width,height,sequence);
        },this);
        // GPU renderer frames: the store takes the pixel vector (no per-scanout copy) and hands back a retired buffer.
        try{
            gdl_hardware_set_frame_take_callback([](void *rgba,uint32_t width,uint32_t height,
                uint64_t sequence,uint64_t ticks,uint64_t period,void *opaque){
                auto &pixels=*static_cast<std::vector<uint32_t>*>(rgba);
                static_cast<VideoRoute*>(opaque)->deliver([&](gdl::FrameStore &frames){frames.publish_swap(pixels,width,height,sequence,ticks,period);},width,height,sequence);
            },this);
        }catch(...){gdl_hardware_set_frame_callback(nullptr,nullptr);throw;}
    }
    ~VideoRoute(){gdl_hardware_set_frame_take_callback(nullptr,nullptr);gdl_hardware_set_frame_callback(nullptr,nullptr);}
private:
    template<class Publish> void deliver(Publish &&publish,uint32_t width,uint32_t height,uint64_t sequence){
        // The first published picture must come from a scanout after the reveal.
        if(g_fast_boot.load(std::memory_order_acquire)&&!gallery_)return;
        try{
            publish(frames);
            if(gallery_)gallery_->observe(frames.latest());
        }
        catch(const std::exception &e){throw gdl::Stop("video_output",e.what(),machine.ctx.pc,0);}
        machine.trace_event("gpu_frame",machine.ctx.pc,width,(uint64_t(height)<<32)|uint32_t(sequence));
    }
    gdl::Machine &machine;
    gdl::FrameGallery *gallery_;
};
class ReplayInput {
    gdl::Machine &machine;
    gdl::InputReplay replay;
    uint64_t origin;
public:
    ReplayInput(gdl::Machine &owner,const std::string &path,bool axes):
        machine(owner),replay(gdl::InputReplay::load(path,axes)),origin(owner.ctx.cycles){
        gdl_hardware_set_ioasic_input_callback([](unsigned port,void *opaque){
            auto &self=*static_cast<ReplayInput*>(opaque);
            return self.sample().port(port);
        },this);
        try{
            gdl_hardware_set_sio_input_callback([](unsigned port,void *opaque){
                auto &self=*static_cast<ReplayInput*>(opaque);
                return self.sample().sio_ports()[port];
            },this);
        }catch(...){gdl_hardware_set_ioasic_input_callback(nullptr,nullptr);throw;}
    }
    ~ReplayInput(){
        gdl_hardware_set_sio_input_callback(nullptr,nullptr);
        gdl_hardware_set_ioasic_input_callback(nullptr,nullptr);
    }
    uint64_t origin_cycle()const{return origin;}
    void set_origin(uint64_t cycle){origin=cycle;}   // GDL_REPLAY_RESUME: the replay continues from its checkpoint
    const gdl::GauntdlInputs &sample(){
        if(machine.ctx.cycles<origin)throw std::runtime_error("input replay clock precedes origin");
        return replay.sample(machine.ctx.cycles-origin);
    }
    void finish(const std::string &path,const gdl::OutputPathGuard &guard){
        std::cout<<"Input replay applied "<<replay.applied().size()<<"/"<<replay.events().size()
                 <<" events at actual guest input reads\n";
        if(path.empty())return;
        guard.validate_output(path,"input replay audit");
        if(std::filesystem::exists(path))throw std::runtime_error("input replay audit output already exists");
        std::ofstream out(path,std::ios::binary);
        if(!out)throw std::runtime_error("cannot create input replay audit");
        out<<"{\"schema\":\"GDL_INPUT_REPLAY_AUDIT_V1\",\"origin_cpu_cycle\":"<<origin
           <<",\"end_cpu_cycle\":"<<machine.ctx.cycles<<",\"event_count\":"<<replay.events().size()
           <<",\"applied_count\":"<<replay.applied().size()<<",\"sampled\":"<<(replay.sampled()?"true":"false")
           <<",\"last_sample_cycle\":"<<replay.last_sample_cycle()<<",\"events\":[";
        bool first=true;
        for(const auto &applied:replay.applied()){
            const auto &event=replay.events()[applied.index];
            if(!first)out<<',';first=false;
            out<<"{\"index\":"<<applied.index<<",\"cycle\":"<<event.cycle
               <<",\"sampled_cycle\":"<<applied.sampled_cycle<<",\"player\":"<<(event.player+1)
               <<",\"buttons\":"<<event.buttons<<",\"x\":"<<event.x<<",\"y\":"<<event.y<<'}';
        }
        out<<"]}\n";out.close();
        if(!out)throw std::runtime_error("cannot write input replay audit");
    }
};
// Output boost (host makeup gain, audio_output.h) from the settings, at start and
// whenever the applied settings change. GDL_AUDIO_GAIN_DB in the environment wins.
void apply_audio_boost(const gdl::PcSettings &settings) {
    // Host-only enhancement chain (audio_enhance.h); all defaults = not invoked.
    gdl::set_host_audio_enhancement(gdl::AudioEnhanceOptions::from_settings(
        settings.audio_resampler,settings.audio_dynamics,settings.audio_spatial,settings.audio_reverb,
        settings.audio_music,settings.audio_voice,settings.audio_ducking,settings.audio_effects));
    gdl::set_host_music_volume(settings.audio_music_volume);
    gdl::sound_engine_set_ambience_volume(settings.audio_ambience_volume);
    static float applied=-1.0f;
    if(settings.audio_boost_db==applied)return;
    applied=settings.audio_boost_db;
    if(const char *env=std::getenv("GDL_AUDIO_GAIN_DB");env&&*env)return;
    gdl::set_host_output_gain_db(settings.audio_boost_db);
}
static std::atomic<bool> g_online_saves_held{false};    // never persist a party's board as this PC's save
static bool g_saves_before_profile=false;              // game saves from before named heroes
#ifdef GDL_HAS_SDL
// Cabinet switches held right now (bit n = gdl::OperatorSwitch n), for the
// PC menu's live input test only. The game reads Platform::operator_switches(),
// which is zero while the menu is open; this reads SDL's current key and
// button state so the test can still show a held switch.
class OperatorSwitches {
    std::array<std::string,gdl::OperatorSwitchCount> names;
    std::array<SDL_Scancode,gdl::OperatorSwitchCount> codes{};
    bool compiled=false;
public:
    unsigned read(const gdl::Platform &platform,bool keyboard_allowed,bool pads_allowed) {
        const auto &settings=platform.settings();
        unsigned held=0;int count=0;const bool *keyboard=SDL_GetKeyboardState(&count);
        std::vector<gdl::ControllerInfo> pads;bool pads_read=false;
        for(unsigned n=0;n<gdl::OperatorSwitchCount;++n) {
            if(!compiled||names[n]!=settings.operator_keys[n]) {
                names[n]=settings.operator_keys[n];
                codes[n]=names[n].empty()?SDL_SCANCODE_UNKNOWN:SDL_GetScancodeFromName(names[n].c_str());
            }
            if(keyboard_allowed&&keyboard&&codes[n]!=SDL_SCANCODE_UNKNOWN&&int(codes[n])<count&&keyboard[codes[n]])held|=1u<<n;
            const auto &token=settings.operator_pad[n];
            if(token.empty()||!pads_allowed)continue;
            if(!pads_read){pads=platform.controllers();pads_read=true;}
            for(const auto &controller:pads) {
                SDL_Gamepad *pad=SDL_GetGamepadFromID(controller.instance_id);
                if(!pad)continue;
                if(token=="left_trigger"||token=="right_trigger") {
                    if(SDL_GetGamepadAxis(pad,token=="left_trigger"?SDL_GAMEPAD_AXIS_LEFT_TRIGGER:SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)>16000)held|=1u<<n;
                } else {
                    const int button=gdl::gamepad_binding_button(token);
                    if(button!=SDL_GAMEPAD_BUTTON_INVALID&&SDL_GetGamepadButton(pad,static_cast<SDL_GamepadButton>(button)))held|=1u<<n;
                }
            }
        }
        compiled=true;
        return held;
    }
};
// Play style of the latest input snapshot (simulation thread: written by poll_guest, read by console_play_poll).
struct ConsoleStyle {
    bool free_play=false,continue_countdown=true,saves=false,ingame_notifications=true;
    float health_gold=0.0f;
    uint8_t boss_pace=0;
    gdl::arcade::Overrides arcade{};
};
static ConsoleStyle g_console_style;
// The save (docs/save_game.md).
static std::atomic<uint32_t> g_players_joined{0};      // guest 0x8021CC44 & 0xF, published by the simulation thread
static std::string g_new_game_hero;                      // written before g_new_game_wipe is set: the hero named after the erase (made again once the save is blank)
static std::atomic<bool> g_new_game_wipe{false};        // New Game over a save: the next board reset starts from blank saves
// Widescreen gameplay (runtime/widescreen_gameplay.cpp, Windows builds) rewrites the game's 4:3 screen rules from
// this PC's own window aspect and settings. A party must play one rule set: while held, that module leaves the
// arcade rules in guest memory (and takes its own writes out before the party's checkpoint is captured). Weak:
// builds without the module, or with a module that does not have the hold yet, link and run unchanged.
// (declared at file scope, after the includes).
static void hold_widescreen_gameplay(gdl::Machine &machine,bool hold) {
#ifndef __APPLE__
    if(&::gdl::widescreen::party_hold)::gdl::widescreen::party_hold(machine.ram.data(),machine.ram.size(),hold);
#endif
}
class LiveInput {
    gdl::Platform &platform;
    bool use_49way;
    bool external_input;
    bool input_without_focus=false;
    OperatorSwitches switches;
    // What the player's settings turn the raw pads into: the 49-way dead zone,
    // hold-to-attack and the cabinet switches on the SYSTEM port.
    std::optional<gdl::GauntdlInputs> shape_inputs() {
        if(platform.multiplayer_synchronizing())return std::nullopt;
        auto pads=platform.pads();
        const auto &settings=platform.settings();
        const auto state=platform.input_diagnostics();
        const bool pads_live=state.focused||input_without_focus;
        // The game takes the platform layer's reading (gated by focus, the
        // open menu and the release latch); the menu's live test reads SDL.
        const unsigned held=state.settings_open?switches.read(platform,state.focused,pads_live):platform.operator_switches();
        gdl::publish_operator_inputs(held);
        const uint64_t cycles=guest_cycles.load(std::memory_order_relaxed);
        const bool network=platform.multiplayer_active();
        g_fast_loading_pref.store(settings.fast_loading&&!network,std::memory_order_relaxed);   // F10 stock view: its settings carry fast_loading=false
        const unsigned players=4;   // online too: controllers 2..4 can play local guests' seats (docs/multiplayer.md)
        std::array<int,4> seat_of_pad{0,1,2,3};
        std::array<uint8_t,4> commands{};
        unsigned ai_seats=0;
        for(unsigned p=0;p<players;++p) {
            const unsigned c=platform.config_player(p);   // whose settings slot p plays with (a player who changed slot keeps theirs)
            if(network)seat_of_pad[p]=platform.seat_of_controller(p);
            if(!settings.smooth_analog&&(use_49way||network)&&settings.axis_deadzone[c]>0) {
                const int64_t x=pads[p].x,y=pads[p].y,zone=settings.axis_deadzone[c];
                if(x*x+y*y<zone*zone){pads[p].x=0;pads[p].y=0;}
            }
            commands[p]=gdl::CompanionOrders::sample(pads[p],settings.analog_deadzone[c]);
            if(settings.hold_to_attack[c]&&(pads[p].buttons&gdl::Attack)) {
                // Game time, not wall time: the repeat keeps its rate when the
                // game runs slow and stands still while the game is paused.
                const uint64_t half_period=250000000ull/(2ull*settings.hold_to_attack_rate[c]);
                if((cycles/half_period)&1u){pads[p].buttons&=~uint32_t(gdl::Attack);pads[p].digital_buttons&=~uint32_t(gdl::Attack);}
            }
        }
        if(static const char *solo=std::getenv("GDL_PARTY_TEST_HOST_PLAYERS");!network&&solo&&*solo) {
            // Headless party test (tools/net/party_test.py --host-companions): the host first plays its own game with
            // AI companions, so the party starts from a game they have to leave. Game time only.
            auto &pad=pads[0];
            pad=gdl::PadState{};pad.connected=true;
            if((cycles/60000000ull)&1u)pad.buttons|=gdl::Attack;
            pad.digital_buttons=pad.buttons;
            // Player 1 is pressed in the way the title's Start Game does it, again every few seconds until it plays.
            static uint64_t asked=0;
            const uint32_t now_status=platform.game_status();
            if((now_status&gdl::Platform::StatusValid)&&!(now_status&gdl::Platform::StatusGameRunning)&&cycles>=asked) {
                asked=cycles+5ull*250000000ull;
                joins.begin(0,true,false,0);
            }
        }
        if(network) {
            // AI team-mates are for offline play: none is driven here, and a join still waiting for one is dropped.
            joins.update_companions(0u,0u,0u,{});
            companion_forms_.refresh({},0,{});
            shaped_leaving_=0;
            shaped_teleports_.clear();
            platform.set_ai_seats(0);
            gdl::splitscreen::set_ai_players(0);
        } else if(companions_&&!external_input) {
            // AI team-mates (runtime/companions.h): they replace the pads they play before the couch-join filter, so
            // their in-game presses behave like a player's and their joins go through the same sequence.
            const std::array<std::string,4> slots={settings.companion_p1,settings.companion_p2,settings.companion_p3,settings.companion_p4};
            gdl::CompanionActions act;
            gdl::CompanionOrders orders;
            orders.by_seat=commands;
            unsigned reserved=joins.humans();
            for(unsigned p=0;p<4;++p)
                if(slots[p]!="off"&&gdl::profile_play::seated(p))reserved|=1u<<p;
            companions_->update(cycles,slots,pads,act,reserved,orders);
            ai_seats=act.seats;
            if(gdl::pc_menu_host_info().gpu_pipeline)
                companion_forms_.refresh(slots,ai_seats,gdl::pc_menu_host_info().disk_image,act.leaving);
            // When smooth analog is on, let AI companions' continuous 360-degree stick
            // vectors drive movement (analog_movement ignores stick axes if digital
            // directional bits remain set). Menu/select states keep x=y=0.
            if(settings.smooth_analog)
                for(unsigned p=0;p<4;++p)
                    if((ai_seats&(1u<<p))&&(pads[p].x||pads[p].y))
                        pads[p].digital_buttons&=~uint32_t(gdl::Up|gdl::Down|gdl::Left|gdl::Right);
            const bool running=platform.game_status()&gdl::Platform::StatusGameRunning;
            joins.update_companions(running?g_players_joined.load(std::memory_order_relaxed):0u,
                                    act.seats,act.leaving,act.join);
            shaped_leaving_=act.leaving;
            shaped_teleports_=std::move(act.teleports);
            offline_companions_.store(uint8_t((act.seats|act.leaving)&15u),std::memory_order_relaxed);
            // A dismissed hero is still on the tracking list until the game retires it.
            platform.set_ai_seats(act.seats|act.leaving);
            if(act.rally||act.victory)platform.companion_cues(act.rally,act.victory,act.directed);
            gdl::splitscreen::set_ai_players(act.seats|act.leaving);
        }
        if(!network)intercept_joins(pads);
        inject(pads);
        if(network) {
            // The game time is read again together with the origin, under the lock reset_network_clock holds: a
            // checkpoint restored between the read at the top of this function and here would otherwise pair the old
            // game time with the new timeline (an origin thousands of ticks ahead: this PC would replay tick 0 for ever).
            std::uint64_t absolute_tick,origin;
            {
                std::lock_guard lock(pending_mutex);
                absolute_tick=gdl::net::tick_for_cycle(guest_cycles.load(std::memory_order_relaxed));
                shaped_generation_=network_generation_;
                origin=network_origin_.load(std::memory_order_acquire);
                if(origin==std::numeric_limits<std::uint64_t>::max()) {
                    origin=absolute_tick;
                    network_origin_.store(origin,std::memory_order_release);
                }
            }
            if(absolute_tick<origin)return std::nullopt;
            std::uint16_t seated=0;
            // This PC's per-player choices ride with its player's input (PadState::flags), so every peer
            // simulates the same ones at the same tick: code characters and smooth analog movement.
            if(static const char *party_test=std::getenv("GDL_PARTY_TEST");party_test&&*party_test) {
                // Headless party test (tools/net/party_test.py): this PC's player mashes its own pattern, a new one every
                // 200 ms of wall time, so the two PCs feed the party different, unsynchronized input.
                // GDL_PARTY_TEST_GUESTS=N: controllers 2..N+1 mash too (local guests, docs/multiplayer.md).
                static std::mt19937 rng{std::random_device{}()};
                static const unsigned guests=[]{const char *g=std::getenv("GDL_PARTY_TEST_GUESTS");return g?std::min(3u,unsigned(std::atoi(g))):0u;}();
                static const bool aim=std::getenv("GDL_PARTY_TEST_AIM")!=nullptr;
                static std::array<gdl::PadState,4> held{};static auto next=std::chrono::steady_clock::time_point{};
                if(const auto now=std::chrono::steady_clock::now();now>=next) {
                    next=now+std::chrono::milliseconds(200);
                    for(unsigned c=0;c<=guests;++c) {
                        const uint32_t r=rng();
                        auto &h=held[c];
                        h=gdl::PadState{};h.connected=true;
                        if(aim && (r&0x30000u))h.eye_heading=uint16_t(1+r%65535u);
                        if(r&1u)h.buttons|=gdl::Attack;
                        if((r&0x0Eu)==0x0Eu)h.buttons|=gdl::Start;
                        if((r&0x30u)==0x30u)h.buttons|=gdl::Magic;
                        if((r&0xC0u)==0xC0u)h.buttons|=gdl::Turbo;
                        static const int16_t dir[3]={-32000,0,32000};
                        h.x=dir[(r>>8)%3u];h.y=dir[(r>>12)%3u];
                        if(h.x<0)h.buttons|=gdl::Left;if(h.x>0)h.buttons|=gdl::Right;
                        if(h.y<0)h.buttons|=gdl::Up;if(h.y>0)h.buttons|=gdl::Down;
                        h.digital_buttons=h.buttons;
                    }
                }
                for(unsigned c=0;c<=guests;++c)pads[c]=held[c];
            }
            // Every local controller (0: this PC's seat, 1..3: its local guests, docs/multiplayer.md); the service
            // sends the pads of the seats this PC plays.
            for(unsigned c=0;c<4;++c) {
                const unsigned cfg=platform.config_player(c);
                pads[c].flags=(settings.code_characters?gdl::kPadCodeCharacters:0)|(settings.smooth_analog?gdl::kPadSmoothAnalog:0);
                if(settings.smooth_analog&&pads[c].connected&&settings.analog_deadzone[cfg]>0) {
                    // Pre-apply this PC's analog deadzone so every peer computes the exact same smooth
                    // analog vector from pads[p] with deadzone=0.
                    const float fx=pads[c].x/(pads[c].x<0?32768.f:32767.f);
                    const float fy=pads[c].y/(pads[c].y<0?32768.f:32767.f);
                    const float radius=std::hypot(fx,fy);
                    const float zone=std::clamp(settings.analog_deadzone[cfg],0,30000)/32767.f;
                    if(radius<=zone) {
                        pads[c].x=0;pads[c].y=0;
                    } else {
                        const float strength=(std::min(radius,1.f)-zone)/(1.f-zone);
                        const float scale=strength/radius;
                        pads[c].x=int16_t(std::clamp(std::lround(fx*scale*32767.f),-32768l,32767l));
                        pads[c].y=int16_t(std::clamp(std::lround(fy*scale*32767.f),-32768l,32767l));
                    }
                }
            }
            // The guest thread advances the network timeline itself with these pads the moment a
            // tick is due or input arrives (poll_guest), instead of once per rendered frame.
            {
                std::lock_guard lock(pending_mutex);
                if(shaped_generation_!=network_generation_)return std::nullopt;
                net_pads_=pads;has_net_pad_=true;
            }
            const auto tick=absolute_tick-origin;
            const auto authoritative=platform.multiplayer_inputs(tick,pads,&seated);
            if(!authoritative)return std::nullopt;
            shaped_network_tick_=tick;
            shaped_seated_=seated;
            shaped_pads_=*authoritative;
            return network_inputs(*authoritative);
        }
        auto next=gdl::map_pad_inputs(pads,use_49way);
        for(unsigned p=0;p<4;++p) {
            const int dz=(ai_seats&(1u<<p))?0:settings.analog_deadzone[platform.config_player(p)];
            next.analog[p]=gdl::analog_movement(pads[p],settings.smooth_analog&&!network,dz);
        }
        // Same isolation as the player controls: nothing while the PC menu is
        // open or while a control held at its closing is still down.
        if(!network&&!state.settings_open&&!state.gameplay_release_pending)next.system&=uint16_t(~gdl::operator_system_mask(held));
        // Cheats tab: local play only. Peers do not exchange settings, so an online or
        // LAN session always runs the original roster rule (docs/cheats.md).
        next.unlock_characters=settings.cheat_unlock_characters&&!network;
        // Code characters: locally every player follows this PC's setting; online / LAN each player follows the
        // setting of the PC they sit at, carried in the synced input (PadState::flags), never a session rule.
        next.code_characters=0;
        for(unsigned p=0;p<4;++p)
            if(network?(pads[p].flags&gdl::kPadCodeCharacters)!=0:settings.code_characters)next.code_characters|=uint8_t(1u<<p);
        // Play style (docs/console_play.md): local play only, for the same reason.
        next.free_play=settings.free_play&&!network;
        next.continue_countdown=settings.continue_countdown||network;
        next.console_saves=settings.console_saves&&!network;
        next.ingame_notifications=settings.ingame_notifications||network;
        next.health_gold=network?0.0f:settings.health_gold_cost;
        next.boss_pace=network?0u:gdl::boss_pace::mode_of(settings.boss_pace);   // peers keep the arcade table
        if(!network){
            const auto options=gdl::arcade::encode(settings);
            next.arcade_mask=options.mask;next.arcade_bits=options.bits;
        }
        return next;
    }
    // Start Game and Add Health (docs/pc_front_end.md): the presses a player
    // would make, on that player's own inputs, timed in game time: a coin while
    // the game shows no credit, then START, and for Start Game a check that the
    // player joined (else another coin and START, at most three tries). UI thread.
    using Injection=gdl::JoinQueue::Injection;
    gdl::JoinQueue joins;
    // Joining (docs/save_game.md): a player's coin or START reaches the game only for a player in the game or with a hero
    // (a seat). Anyone else asks for a hero first (queued for the front end), and nobody's coin or START does
    // anything outside a game: the title is P1's menu.
    std::array<bool,4> start_held_{};
    void intercept_joins(std::array<gdl::PadState,4> &pads) {
        const uint32_t status=platform.game_status(),joined=g_players_joined.load(std::memory_order_relaxed);
        const bool running=(status&gdl::Platform::StatusValid)&&(status&gdl::Platform::StatusGameRunning);
        for(int p=0;p<4;++p) {
            auto &pad=pads[size_t(p)];
            constexpr uint32_t keys=gdl::Start|gdl::Coin;
            const bool press=((pad.buttons|pad.digital_buttons)&keys)!=0;
            const bool edge=press&&!start_held_[size_t(p)];
            start_held_[size_t(p)]=press;
            if(!press)continue;
            if(running&&((joined>>p)&1u))continue;                       // in the game: continue, buy in, as the arcade
            if(running&&gdl::profile_play::seated(p))continue;           // their hero is known: they join with it
            // Out of a game a coin stays the cabinet's (a credit and the battery-backed coin counters); only START is
            // held back so the arcade never starts a game past the hero flow. The title, when shown, blocks all input.
            const uint32_t held_back=running?keys:uint32_t(gdl::Start);
            pad.buttons&=~held_back;pad.digital_buttons&=~held_back;
            if(edge&&running)joins.ask(p);
        }
    }
    // Couch join (docs/pc_front_end.md): players who claimed a slot on the title, in order.
    // Each gets the same coin / START / verify sequence on its own inputs, one after the other.
    std::vector<int> failed_joins;
    void inject(std::array<gdl::PadState,4> &pads) {
        joins.advance();
        auto &j=joins.active;
        if(j.player<0)return;
        const uint64_t now=guest_cycles.load(std::memory_order_relaxed)/250000u;
        const uint32_t status=platform.game_status();
        const unsigned credits=(status>>gdl::Platform::StatusCreditsShift)&0xFFu;
        // Bind the entire sequence to the requesting controller. A guest
        // leaving mid-purchase must never redirect START to another player.
        const bool network=platform.multiplayer_active();
        if(!j.routed(network,network?platform.controller_of_seat(unsigned(j.player)):j.player)||
           (!j.start_game&&!(status&(0x10u<<j.player)))){
            j={};
            return;
        }
        auto finish=[&](const char *how){
            std::ostringstream line;  // one write: the simulation thread logs at the same time
            line<<(j.start_game?"Start Game: ":"Add health: ")<<how<<" (player "<<j.player+1<<", "<<j.coins<<" coin(s) inserted)\n";
            std::cout<<line.str()<<std::flush;
            if(j.start_game&&std::strstr(how,"given up"))failed_joins.push_back(j.player);
            j=Injection{};};
        switch(j.phase) {
        case Injection::Wait:
            if(j.start_game&&(status&gdl::Platform::StatusGameRunning)) {
                // A game is already running (multiplayer drop-in, or a party formed from a solo
                // game): join it instead of waiting for an attract screen that never comes.
                if(!(status&gdl::Platform::StatusValid))return;
                if((status>>(4+j.player))&1u){finish("already playing");return;}
                if(!((status>>j.player)&1u))return; // this player's START cannot take a credit yet
            } else if(j.start_game&&!(status&gdl::Platform::StatusAttractReady))return;
            j.phase=Injection::Decide;[[fallthrough]];
        case Injection::Decide:
            if(!(status&gdl::Platform::StatusValid))return;
            if(!j.force_coin&&credits>=1){j.phase=Injection::StartDown;j.until=now+150;std::cout<<"Start Game: START for player "<<j.player+1<<" ("<<(status&gdl::Platform::StatusFreePlay?"free play":std::to_string(credits)+" credit(s)")<<")"<<std::endl;}
            else if(j.coins>=16){finish("no credit after 16 coins; given up");return;}
            else{j.phase=Injection::CoinDown;j.until=now+120;++j.coins;j.force_coin=false;std::cout<<"Start Game: coin "<<j.coins<<" for player "<<j.player+1<<" (credits "<<credits<<")"<<std::endl;}
            break;
        case Injection::CoinDown:if(now>=j.until){j.phase=Injection::CoinGap;j.until=now+300;}break;
        case Injection::CoinGap:if(now>=j.until)j.phase=Injection::Decide;break;
        case Injection::StartDown:
            if(now>=j.until) {
                if(!j.start_game){finish("START pressed");return;}
                j.phase=Injection::Verify;j.until=now+2500;
            }
            break;
        case Injection::Verify:
            if(!((status>>j.player)&1u)){finish("player joined");return;}
            if(now>=j.until) {
                if(++j.tries>=3){finish("the game did not start; given up");return;}
                j.phase=Injection::Decide;j.force_coin=true;
            }
            break;
        }
        static constexpr uint32_t coin=gdl::Coin,start=gdl::Start;
        const auto input_player=std::size_t(j.controller);
        if(j.phase==Injection::CoinDown)pads[input_player].buttons|=coin;
        if(j.phase==Injection::StartDown)pads[input_player].buttons|=start;
    }
    gdl::GauntdlInputs input;
    gdl::GauntdlInputs pending;
    std::mutex pending_mutex;
    std::condition_variable pending_ready;
    std::array<gdl::PadState,4> net_pads_{};bool has_net_pad_=false; // this PC's latest shaped pads for the network (pending_mutex)
    std::array<gdl::PadState,4> shaped_pads_{},pending_pads_{}; // the authoritative pads behind `pending`
    // The multiplayer service wakes the guest thread when input or ticks arrive; the link
    // outlives this object, so a wake racing the destructor finds no owner instead of a dangling one.
    struct WakeLink {std::mutex mutex;LiveInput* owner=nullptr;};
    std::shared_ptr<WakeLink> wake_link_=std::make_shared<WakeLink>();
    // Online/LAN play: everything the game gets is a function of the host's authoritative pads,
    // never of this PC's local settings, or peers would simulate different games. Use the same
    // deterministic home-play defaults as single player (smooth analog per-player via PadState::flags,
    // free play, gold health, no continue countdown, balanced boss pace) across all peers.
    // Online stick vector (smooth analog): integers only, the same bits on every peer and in every FPU rounding
    // mode (network_analog.h).
    static gdl::AnalogMovement network_analog(const gdl::PadState &pad) {return gdl::net::network_analog(pad);}
    static gdl::GauntdlInputs network_inputs(const std::array<gdl::PadState,4> &pads) {
        auto next=gdl::map_pad_inputs(pads,true);
        for(unsigned p=0;p<4;++p)next.analog[p]=network_analog(pads[p]);
        next.unlock_characters=false;
        next.code_characters=0;
        for(unsigned p=0;p<4;++p)if(pads[p].flags&gdl::kPadCodeCharacters)next.code_characters|=uint8_t(1u<<p);
        next.free_play=true;next.continue_countdown=false;next.console_saves=false;next.ingame_notifications=false;
        next.health_gold=0.5f;next.boss_pace=gdl::boss_pace::mode_of("balanced");
        return next;
    }
    std::atomic<std::uint64_t> network_origin_{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t pending_network_tick_=0;
    bool has_pending_network_=false;
    // Online drop-out: the authoritative seat mask of the tick in `input` (guest thread),
    // of `pending` (under pending_mutex) and of the last shaped tick (UI thread).
    static constexpr std::uint16_t kAllSeated=0xF;
    std::uint16_t guest_seated_=kAllSeated,pending_seated_=kAllSeated,shaped_seated_=kAllSeated;
    std::uint64_t shaped_network_tick_=0;
    // Counts checkpoints (reset_network_clock, pending_mutex): the UI thread's shaped tick names the one it belongs to.
    std::uint64_t network_generation_=0,shaped_generation_=0;
    // Guest thread: the network tick whose pads are in `input`, and whether this poll_guest applied it for the
    // first time (the divergence check hashes the guest state exactly there, once per tick).
    std::uint64_t applied_network_tick_=0;
    bool applied_network_valid_=false,applied_network_fresh_=false;
    gdl::HostPause pause;
    uint32_t render_options=~0u;
    // Guest-side audit, owned by the simulation thread: every IOASIC input read
    // and every change of the value the game was given.
    struct Change {uint64_t cycle;unsigned port;uint32_t value;};
    std::array<uint64_t,4> reads{};
    std::array<uint32_t,4> last_value{};
    std::array<bool,4> seen{};
    std::vector<Change> changes;
    uint32_t read_port(unsigned port) {
        if(demo_port)return demo_port(port); // a recorded attract demo run is playing (runtime/attract_demos.h)
        const uint32_t value=input.port(port);
        if(port<4) {
            ++reads[port];
            if((!seen[port]||last_value[port]!=value)&&changes.size()<65536)changes.push_back({guest_cycles.load(std::memory_order_relaxed),port,value});
            seen[port]=true;last_value[port]=value;
        }
        return value;
    }
public:
    std::atomic<uint64_t> guest_cycles{0}; // published by the simulation thread at each host poll
    // Attract demo runs: the recorded inputs replace the live ones (set and cleared between guest runs).
    std::function<uint32_t(unsigned)> demo_port,demo_sio;
    LiveInput(gdl::Platform &host,bool axes,bool replay_input=false):platform(host),use_49way(axes),external_input(replay_input),input(gdl::map_pad_inputs(host.pads(),axes)),pending(input) {
        if(!external_input) {
            gdl_hardware_set_ioasic_input_callback([](unsigned port,void *opaque){return static_cast<LiveInput*>(opaque)->read_port(port);},this);
            gdl_hardware_set_sio_input_callback([](unsigned port,void *opaque)->uint16_t{auto &self=*static_cast<LiveInput*>(opaque);return self.demo_sio?uint16_t(self.demo_sio(port)):self.input.sio_ports().at(port);},this);
        }
        wake_link_->owner=this;
        platform.set_multiplayer_wake([link=wake_link_]{std::lock_guard lock(link->mutex);if(link->owner)link->owner->pending_ready.notify_all();});
    }
    // Call after the simulation thread has stopped.
    void report(const std::string &audit_path,const gdl::OutputPathGuard &guard) const {
        if(external_input)return;
        std::cout<<"Live input: guest IOASIC reads dips="<<reads[0]<<" system="<<reads[1]<<" p1p2="<<reads[2]<<" p3p4="<<reads[3]
                 <<"; value changes seen by the game="<<changes.size()<<"\n";
        if(audit_path.empty())return;
        guard.validate_output(audit_path,"live input audit");
        std::ofstream out(audit_path,std::ios::binary);
        if(!out)throw std::runtime_error("cannot create live input audit");
        out<<"{\"schema\":\"GDL_LIVE_INPUT_AUDIT_V1\",\"reads\":["<<reads[0]<<','<<reads[1]<<','<<reads[2]<<','<<reads[3]<<"],\"changes\":[";
        bool first=true;
        for(const auto &change:changes){if(!first)out<<',';first=false;out<<"{\"cycle\":"<<change.cycle<<",\"port\":"<<change.port<<",\"value\":"<<change.value<<'}';}
        out<<"]}\n";out.close();
        if(!out)throw std::runtime_error("cannot write live input audit");
    }
    ~LiveInput(){platform.set_multiplayer_wake({});{std::lock_guard lock(wake_link_->mutex);wake_link_->owner=nullptr;}if(!external_input){gdl_hardware_set_ioasic_input_callback(nullptr,nullptr);gdl_hardware_set_sio_input_callback(nullptr,nullptr);}}
    void request_stop(){pause.request_stop();}
    bool quit_saving_=false,pause_seen_=false;  // UI thread (poll_host)
    std::chrono::steady_clock::time_point quit_deadline_{},quit_settled_{},pause_hold_{};
    // UI thread. False while one is still running.
    bool request_start(int player,bool start_game) {
        if(player<0||player>3||external_input)return false;
        const bool network=platform.multiplayer_active();
        return joins.begin(player,start_game,network,network?platform.controller_of_seat(unsigned(player)):player);
    }
    // Couch join: queue a player's start (false: already queued or being pressed in).
    bool queue_start(int player) {
        return !external_input&&joins.enqueue(player,false);
    }
    // Guest thread, after poll_guest: seats empty in the tick just applied (0 offline).
    std::uint16_t unseated_players() const {return std::uint16_t((~guest_seated_&kAllSeated)|left_over_);}
    // Guest thread: before the party's first checkpoint the host's AI heroes leave (companion_exit.h); the ones that
    // could not travel with it as a mask, the same on every peer.
    void dismiss_companions(unsigned seats){dismissed_=uint8_t(seats&15u);}
    // The seats this PC's companions played in its own game, until a party's checkpoint replaces that game.
    unsigned offline_companions() const {return offline_companions_.load(std::memory_order_relaxed);}
    void clear_offline_companions(){offline_companions_.store(0,std::memory_order_relaxed);}
    bool companions_dismissed() const {return dismissed_!=0;}
    void set_left_over_companions(unsigned seats){left_over_=uint8_t(seats&15u);}
    unsigned left_over_companions() const {return left_over_;}
    int joining_player() const {return joins.active.start_game?joins.active.player:-1;}
    bool join_busy() const {return joins.busy();}
    std::vector<int> take_failed_joins(){auto failed=std::move(failed_joins);failed_joins.clear();return failed;}
    int next_join_ask(){
        if(platform.multiplayer_active()||!(platform.game_status()&gdl::Platform::StatusGameRunning)){
            joins.profiles.clear();
            return -1;
        }
        return joins.next_profile(g_players_joined.load(std::memory_order_relaxed));
    }
    std::atomic<bool> join_screen_open{false};   // a joining player names their hero: the game holds still
    void cancel_injection(){joins={};}
    void set_input_without_focus(bool enabled){input_without_focus=enabled;}
    std::unique_ptr<gdl::Companions> companions_;   // UI thread (shape_inputs)
    gdl::bestiary::CompanionForms companion_forms_;
    // Publish offline dismissals together with the pads that relinquish the seat.
    std::uint8_t shaped_leaving_=0,pending_leaving_=0,guest_leaving_=0;
    std::vector<gdl::companion_teleport::Request> shaped_teleports_,pending_teleports_;
    std::vector<gdl::companion_teleport::Request> take_teleports() {
        std::lock_guard<std::mutex> lock(pending_mutex);
        auto out=std::move(pending_teleports_);
        pending_teleports_.clear();
        return out;
    }
    std::uint16_t companion_leaving() const {return guest_leaving_;}
    std::uint8_t dismissed_=0,left_over_=0;   // guest thread
    std::atomic<std::uint8_t> offline_companions_{0};
    void retire_companions(const gdl::Machine &machine) {
        guest_leaving_=dismissed_;
        // Every player's controls released; the cabinet switches and play style stay as they were.
        const auto idle=gdl::map_pad_inputs({},use_49way);
        input.pressed=idle.pressed;input.axis_x=idle.axis_x;input.axis_y=idle.axis_y;input.analog=idle.analog;
        input.companion_choices={};
        input.system|=uint16_t(0x0001|0x0002|0x0080|0x0100|0x0004|0x0020|0x0200|0x0400);   // coin and START up
        gdl::finish_abandoned_choices(input.pressed,dismissed_,[&](uint32_t a){return guest_word(machine,a);});
        gdl::set_analog_movement(input.analog);
        auto ports=input.sio_ports();
        if(!gdl_hardware_set_sio_8way_inputs(ports.data(),ports.size()))throw std::runtime_error(gdl_hardware_last_error());
    }
    void set_companions(std::unique_ptr<gdl::Companions> c){companions_=std::move(c);}
    bool stopped() const{return pause.stopped();}
    std::chrono::steady_clock::duration wait_until_running() {
        return pause.wait([this](bool paused){platform.set_audio_paused(paused);});
    }
    bool poll_host() {
        // Closing the window (docs/console_play.md): with "Save progress automatically" the game first
        // saves the heroes in play with its own commit; the window goes at once, the stop follows when
        // the commit has returned and its disk writes have had a moment (at most 4 s).
        if(!platform.pump()||quit_saving_) {
            using clock=std::chrono::steady_clock;
            const auto now=clock::now();
            if(!quit_saving_) {
                // Neither seen nor heard from here on: the hidden game used to play on with sound while it saved (up to 4 s),
                // and its music and ambience until the program had ended.
                platform.leave();
                quit_saving_=true;quit_deadline_=now+std::chrono::seconds(4);quit_settled_=clock::time_point{};
                const auto &s=platform.settings();
                if(s.console_saves&&!g_online_saves_held.load()&&!platform.multiplayer_active()&&(platform.game_status()&gdl::Platform::StatusGameRunning)) {
                    gdl::console::request_save(15u);
                    std::cout<<"Play saves: saving the heroes in play before closing"<<std::endl;
                }
            }
            if(gdl::console::save_busy())quit_settled_={};
            else if(quit_settled_==clock::time_point{})quit_settled_=now+std::chrono::milliseconds(400);
            if(now>=quit_deadline_||(quit_settled_!=clock::time_point{}&&now>=quit_settled_)){request_stop();return false;}
            pause.set_paused(false);
            return true;
        }
        apply_audio_boost(platform.settings());
        gdl::set_pc_menu_multiplayer(platform.multiplayer_active()); // the Cheats tab's online note
        if(!platform.multiplayer_active()) {
            std::lock_guard lock(pending_mutex);
            network_origin_.store(std::numeric_limits<std::uint64_t>::max(),std::memory_order_release);
            has_pending_network_=has_net_pad_=false;
        }
        auto next=shape_inputs();
        if(next) {
            {
                std::lock_guard<std::mutex> lock(pending_mutex);
                if(platform.multiplayer_active()) {
                    // A tick shaped for the timeline before the last checkpoint is not this timeline's tick.
                    if(shaped_generation_==network_generation_&&(!has_pending_network_||shaped_network_tick_>=pending_network_tick_)) {
                        pending=std::move(*next);
                        pending_network_tick_=shaped_network_tick_;
                        has_pending_network_=true;
                        pending_seated_=shaped_seated_;
                        pending_pads_=shaped_pads_;
                    }
                } else {
                    pending=std::move(*next);
                    pending_leaving_=shaped_leaving_;
                    if(!shaped_teleports_.empty()) {
                        pending_teleports_.insert(pending_teleports_.end(),shaped_teleports_.begin(),shaped_teleports_.end());
                        shaped_teleports_.clear();
                    }
                }
            }
            pending_ready.notify_one();
        }
        bool paused=preview_capture_pause()||platform.bestiary_open()||(!platform.multiplayer_launched()&&!platform.multiplayer_synchronizing()&&(platform.settings_open()||platform.front_end_screen()==gdl::FrontEndScreen::Pause||join_screen_open.load(std::memory_order_relaxed)||(platform.settings().pause_unfocused&&!platform.waiting_for_first_frame()&&!platform.input_diagnostics().focused)));
        // Pausing saves first (setting console_saves): the game runs on for the commit, at most 0.6 s.
        const auto now=std::chrono::steady_clock::now();
        if(paused&&!pause_seen_) {
            pause_hold_=now+std::chrono::milliseconds(600);
            if(platform.settings().console_saves&&!g_online_saves_held.load()&&!platform.multiplayer_active()&&(platform.game_status()&gdl::Platform::StatusGameRunning))
                gdl::console::request_save(15u);
        }
        pause_seen_=paused;
        if(paused&&gdl::console::save_busy()&&now<pause_hold_)paused=false;
        pause.set_paused(paused);
        return true;
    }
    void reset_network_clock() {
        std::lock_guard lock(pending_mutex);
        network_origin_.store(std::numeric_limits<uint64_t>::max(),std::memory_order_release);
        guest_cycles.store(0,std::memory_order_relaxed);has_pending_network_=has_net_pad_=false;++network_generation_;
        gdl::fp::party_aim={};
        applied_network_valid_=applied_network_fresh_=false;   // guest thread (the checkpoint work runs on it)
    }
    // Guest thread, after poll_guest: the tick this poll applied for the first time, when it is one the party
    // compares guest state at (every gdl::net::kStateHashIntervalTicks; never tick 0, the checkpoint itself).
    std::optional<std::uint64_t> state_check_tick() const {
        if(!applied_network_fresh_||!applied_network_tick_||applied_network_tick_%gdl::net::kStateHashIntervalTicks)return std::nullopt;
        return applied_network_tick_;
    }
    bool poll_guest(const gdl::Machine& machine,bool boot_skip=false) {
        if(stopped())return false;
        // Only a completed poll can publish departures or a fresh state hash.
        applied_network_fresh_=false;
        guest_seated_=kAllSeated;
        guest_leaving_=0;
        if(platform.multiplayer_synchronizing()) {
            if(dismissed_)retire_companions(machine);
            return true;
        }
        dismissed_=0;
        const auto next_render=platform.requested_render_options();
        // Not while a party runs: the change brings every device up to date at an instruction only this PC picks.
        if(next_render!=render_options&&!(platform.multiplayer_active()||platform.multiplayer_launched()||platform.multiplayer_synchronizing())){
            if(!gdl_hardware_set_render_options(next_render>>8,next_render&255u))throw std::runtime_error(gdl_hardware_last_error());
            render_options=next_render;
        }
        if(external_input)return true;
        if(platform.multiplayer_active()) {
            const auto target=absolute_network_tick();
            std::unique_lock lock(pending_mutex);
            while((!has_pending_network_||pending_network_tick_<target)&&!stopped()) {
                // Disconnect clears has_pending_network_. No further tick
                // will arrive on this timeline to release the guest thread.
                if(!platform.multiplayer_active()||platform.multiplayer_synchronizing())return true;
                // Advance the timeline here as soon as the tick can be played (inputs/ticks
                // arrived: the service wakes this wait), not at the next UI frame.
                if(has_net_pad_&&network_origin_.load(std::memory_order_acquire)!=std::numeric_limits<std::uint64_t>::max()) {
                    const auto pad=net_pads_;
                    lock.unlock();
                    std::uint16_t seated=kAllSeated;
                    const auto authoritative=platform.multiplayer_inputs(target,pad,&seated);
                    lock.lock();
                    if(has_pending_network_&&pending_network_tick_>=target)break; // the UI thread got it
                    if(authoritative&&platform.multiplayer_active()) {
                        pending=network_inputs(*authoritative);pending_network_tick_=target;
                        pending_pads_=*authoritative;
                        has_pending_network_=true;pending_seated_=seated;break;
                    }
                }
                pending_ready.wait_for(lock,std::chrono::milliseconds(2));
            }
            if(stopped())return false;
            if(!platform.multiplayer_active()||platform.multiplayer_synchronizing())return true;
            input=pending;
            guest_seated_=pending_seated_;
            // Fresh only when this very tick's authoritative pads were applied (not when the wait ended because a
            // party synchronization began).
            applied_network_fresh_=has_pending_network_&&pending_network_tick_==target&&
                (!applied_network_valid_||applied_network_tick_!=target);
            if(applied_network_fresh_){
                applied_network_tick_=target;applied_network_valid_=true;
            }
            // Every peer: an AI hero the first checkpoint still held gets nobody's controls until it is out.
            auto pads=pending_pads_;
            if(left_over_&=uint8_t(guest_word(machine,0x8021CC44u)&15u)) {
                for(unsigned p=0;p<4;++p)if((left_over_>>p)&1u)pads[p]={};
                input=network_inputs(pads);
            }
            input.code_characters=gdl::code_characters::network_mask(gdl::code_characters::state(),pads);
            // Nobody's buttons reach a board that is still starting (board_started): a player pressing START while the
            // party loads crashed and rebooted the game on every PC. Every peer reads the same memory at this tick.
            if(!board_started(machine))input=network_inputs({});
            gdl::fp::party_aim.apply(pending_pads_,guest_seated_ & ~left_over_);
        } else {
            gdl::fp::party_aim={};
            std::lock_guard<std::mutex> lock(pending_mutex);
            input=pending;
            guest_leaving_=pending_leaving_;
            applied_network_valid_=applied_network_fresh_=false;
            // The party is over: its AI heroes' seats are ordinary again (a seat left here had Attack pressed for it).
            if(left_over_&&!platform.multiplayer_launched()&&!platform.multiplayer_synchronizing())left_over_=0;
        }
        const bool unlock_characters=input.unlock_characters; // kept through the fast-boot input below
        uint8_t code_characters=input.code_characters;
        // Enable the select and model hooks for AI seats even when human code picks are off.
        gdl::code_characters::companion_choices=input.companion_choices;
        gdl::bestiary::party.poll(gdl::scene::GuestRam(machine.ram.data()),
            platform.multiplayer_active()||platform.multiplayer_launched()||platform.multiplayer_synchronizing(),offline_companions());
        gdl_bestiary_active=gdl::bestiary::party.any();
        for(unsigned p=0;p<4;++p)if(gdl::code_characters::companion_choices[p])code_characters|=uint8_t(1u<<p);
        g_console_style={input.free_play,input.continue_countdown,input.console_saves,input.ingame_notifications,
                         input.health_gold,input.boss_pace,{input.arcade_mask,input.arcade_bits}};
        if(g_fast_boot.load(std::memory_order_relaxed)&&!platform.multiplayer_active()) {
            // Use the arcade's own skip input, never coin/start or guest RAM writes.
            // Read the state on this thread so the button releases before gameplay.
            std::array<gdl::PadState,4> boot_pads{};
            if(boot_skip)boot_pads[0].buttons=gdl::Attack;
            input=gdl::map_pad_inputs(boot_pads,use_49way); // cached: Platform::apply may replace settings on another thread
        }
        if(!demo_port)gdl::finish_abandoned_choices(input.pressed,unseated_players()|guest_leaving_,
            [&](uint32_t a){return guest_word(machine,a);});
        auto ports=input.sio_ports();
        gdl::set_analog_movement(input.analog);
        {   // Turning the cheat off restores the arcade rule at once: only twins the
            // passport itself unlocked (class level >= 10) stay, through held Turbo.
            const uint8_t on=unlock_characters&&!platform.multiplayer_active();
            if(gdl_cheat_unlock_characters&&!on)gdl_cheat_turbo_reset();
            gdl_cheat_unlock_characters=on;
            // Code characters (runtime/code_characters.h): bit per player, from the synced input online; a
            // player whose bit is off forgets the choice at once (the same tick on every peer).
            gdl::code_characters::allow(gdl::code_characters::state(),code_characters);
            gdl_code_characters=code_characters&0xFu;
        }
        if(!gdl_hardware_set_sio_8way_inputs(ports.data(),ports.size()))throw std::runtime_error(gdl_hardware_last_error());
        return true;
    }
    std::uint64_t absolute_network_tick() const {
        const auto origin=network_origin_.load(std::memory_order_acquire);
        if(origin==std::numeric_limits<std::uint64_t>::max())return 0;
        const auto absolute=gdl::net::tick_for_cycle(guest_cycles.load(std::memory_order_relaxed));
        return absolute>=origin?absolute-origin:0;
    }
};
#endif
uint64_t number(const std::string &s) {if(s.empty()||s.front()=='-')throw std::runtime_error("invalid nonnegative number: "+s);size_t n=0;uint64_t v=std::stoull(s,&n,0);if(n!=s.size())throw std::runtime_error("invalid number: "+s);return v;}
unsigned bounded(const std::string &s,unsigned limit) {auto v=number(s);if(v>limit)throw std::runtime_error("value outside supported bounds: "+s);return (unsigned)v;}
// Options that select a bounded or instrumented diagnostic run. When none of
// them is given (or --play is), the executable starts the game for playing.
bool diagnostic_option(const std::string &arg) {
    static const char *const names[]={"--help","-h","--elf","--entry","--ram-image","--cpu-state","--nile-state","--uart-state",
        "--native-boot","--elf-from-disk","--dcs-rom","--steps","--cycle-budget","--trace","--trace-events","--trace-registers",
        "--snapshot","--stop-before-pc","--stop-before-pc-after-cycle","--diagnostic-clock","--mame-interpreter-costs","--dispatch-exceptions","--steps","18446744073709551615",
        "--no-idle-fast-forward","--no-idle-loop-runner","--eager-cpu-clock","--eager-bus-clock","--no-native-arithmetic-prefixes",
        "--no-quiet-instruction-hooks","--disk-info","--dsp-profile","--dsp-profile-start-cycle","--audio-capture","--audio-capture-frames",
        "--frame-capture","--frame-gallery","--input-replay","--input-replay-audit","--save-settings","--settings-menu","--window",
        "--virtual-pad-script","--live-input-audit","--input-without-focus","--menu-save-test","--list-settings",
        "--headless","--menu-render-test","--title-screen","--ui-capture","--import-roms","--import-disk","--import-screen","--virtual-pads",
        "--prepare"};
    for(const char *name:names)if(arg==name)return true;
    return false;
}
void set_process_environment(const std::string &name,const std::filesystem::path &path) {
    const auto value=path.string();
#ifdef _WIN32
    if(_putenv_s(name.c_str(),value.c_str()))throw std::runtime_error("cannot set "+name);
#else
    if(setenv(name.c_str(),value.c_str(),1))throw std::runtime_error("cannot set "+name);
#endif
}
// RecompLauncher needs a real log it can attach to a crash report. Tee the
// console to the current data folder; normal launches keep their old console.
class TeeBuffer final:public std::streambuf {
public:
    TeeBuffer(std::streambuf *console,std::ofstream &file,std::mutex &mutex):console_(console),file_(file),mutex_(mutex){}
protected:
    int_type overflow(int_type value) override {
        if(traits_type::eq_int_type(value,traits_type::eof()))return traits_type::not_eof(value);
        std::lock_guard lock(mutex_);
        const char byte=traits_type::to_char_type(value);
        line_+=byte;
        if(byte!='\n'&&line_.size()<kLongest)return traits_type::not_eof(value);
        return emit()?traits_type::not_eof(value):traits_type::eof();
    }
    std::streamsize xsputn(const char *text,std::streamsize count) override {
        std::lock_guard lock(mutex_);
        line_.append(text,size_t(count));
        if(std::memchr(text,'\n',size_t(count))||line_.size()>=kLongest)emit();
        return count;
    }
    int sync() override {
        std::lock_guard lock(mutex_);
        const bool written=line_.empty()?bool(file_):emit();
        console_->pubsync();
        return written?0:-1;
    }
private:
    static constexpr size_t kLongest=8192;
    // A whole line goes out in one console write and one file write, not one per "<<": much of this text is printed by
    // the game thread. The file write stays on the calling thread: once it returns the line is in the system's hands and
    // survives any crash of this process, and the two streams (one mutex, cerr tied to cout) keep their order.
    bool emit() {
        console_->sputn(line_.data(),std::streamsize(line_.size()));   // a console that is gone must not end the log
        console_->pubsync();   // a pipe or file buffers in the C library: a launcher must see the line now
        file_.write(line_.data(),std::streamsize(line_.size()));file_.flush();
        line_.clear();
        return bool(file_);
    }
    std::string line_;
    std::streambuf *console_;
    std::ofstream &file_;
    std::mutex &mutex_;
};
class SessionLog {
public:
    explicit SessionLog(const std::filesystem::path &root) {
        const auto folder=root/"logs";
        std::filesystem::create_directories(folder);
        for(int n=3;n>=1;--n) {
            const auto from=folder/(n==1?"gdl.log":"gdl."+std::to_string(n-1)+".log");
            const auto to=folder/("gdl."+std::to_string(n)+".log");
            std::error_code ec;std::filesystem::remove(to,ec);ec.clear();
            if(std::filesystem::exists(from,ec))std::filesystem::rename(from,to,ec);
        }
        const auto path=folder/"gdl.log";
        file_.open(path,std::ios::binary|std::ios::trunc);
        if(!file_)throw std::runtime_error("cannot create game log "+path.string());
        out_ =std::cout.rdbuf();err_=std::cerr.rdbuf();
        cout_=std::make_unique<TeeBuffer>(out_,file_,mutex_);
        cerr_=std::make_unique<TeeBuffer>(err_,file_,mutex_);
        std::cout.rdbuf(cout_.get());std::cerr.rdbuf(cerr_.get());
        std::cout<<std::nounitbuf;   // main() asked for a flush after every "<<": the tee sends each line at its end, once
    }
    ~SessionLog() {
        std::cout.flush();std::cerr.flush();   // a last line without an end
        if(cout_)std::cout.rdbuf(out_);
        std::cout<<std::unitbuf;
        if(cerr_)std::cerr.rdbuf(err_);
    }
private:
    std::ofstream file_;
    std::streambuf *out_=nullptr,*err_=nullptr;
    std::mutex mutex_;
    std::unique_ptr<TeeBuffer> cout_,cerr_;
};
#ifdef GDL_HAVE_IMPORT
double prepare_progress(gdl::import::Stage stage,uint64_t done,uint64_t total) {
    using Stage=gdl::import::Stage;
    double base=0,span=0;
    switch(stage) {
        case Stage::CheckingRoms:base=0.01;span=0.04;break;
        case Stage::CheckingDisk:base=0.05;span=0.05;break;
        case Stage::Decompressing:case Stage::Copying:case Stage::Hashing:base=0.10;span=0.65;break;
        case Stage::Extracting:base=0.75;span=0.05;break;
        case Stage::Writing:base=0.97;span=0.02;break;
        case Stage::Done:return 1;
        default:return 0;
    }
    const double part=total?std::min(1.0,double(done)/double(total)):0;
    return base+span*part;
}
#endif
std::filesystem::path executable_path(const char *argv0) {
#ifdef _WIN32
    std::vector<wchar_t> buffer(32768);
    const unsigned long length=GetModuleFileNameW(nullptr,buffer.data(),(unsigned long)buffer.size());
    if(length&&length<buffer.size())return std::filesystem::path(std::wstring(buffer.data(),length));
#elif defined(__APPLE__)
    uint32_t length=0;
    _NSGetExecutablePath(nullptr,&length);
    std::vector<char> buffer(length);
    if(length && _NSGetExecutablePath(buffer.data(),&length)==0)
        return std::filesystem::weakly_canonical(buffer.data());
#elif defined(__linux__)
    std::array<char,4096> buffer{};
    const auto length=::readlink("/proc/self/exe",buffer.data(),buffer.size()-1);
    if(length>0)return std::filesystem::path(std::string(buffer.data(),size_t(length)));
#endif
    std::error_code ec;
    const auto absolute=std::filesystem::absolute(argv0?argv0:"",ec);
    return ec?std::filesystem::current_path()/"gdl_port":absolute;
}
std::filesystem::path executable_directory(const char *argv0) {return executable_path(argv0).parent_path();}
std::filesystem::path portable_data_root(const char *argv0) {
    auto folder=executable_directory(argv0);
#ifdef __APPLE__
    if(folder.filename()=="MacOS" && folder.parent_path().filename()=="Contents" &&
       folder.parent_path().parent_path().extension()==".app")
        folder=folder.parent_path().parent_path().parent_path();
#elif defined(__linux__)
    const char *appdir=std::getenv("APPDIR"), *image=std::getenv("APPIMAGE");
    std::error_code ec;
    if(appdir&&image&&std::filesystem::path(image).is_absolute()&&
       std::filesystem::equivalent(folder,appdir,ec))
        folder=std::filesystem::path(image).parent_path();
#endif
    return std::filesystem::is_regular_file(folder/"portable.txt")?folder:std::filesystem::path{};
}
// Folders that may hold "roms": the working directory, the executable's folder,
// and up to four folders above it (build/native/gdl_port.exe -> project root).
std::vector<std::filesystem::path> asset_roots(const char *argv0) {
    std::vector<std::filesystem::path> roots;
    std::error_code ec;
    roots.push_back(std::filesystem::current_path(ec));
    auto dir=executable_directory(argv0);
    for(unsigned up=0;up<5&&!dir.empty();++up){roots.push_back(dir);const auto parent=dir.parent_path();if(parent==dir)break;dir=parent;}
    return roots;
}
// First existing roots[i]/relative; empty when none exists.
std::filesystem::path locate(const std::vector<std::filesystem::path> &roots,const char *relative) {
    for(const auto &root:roots){std::error_code ec;const auto candidate=root/relative;if(std::filesystem::is_regular_file(candidate,ec))return candidate;}
    return {};
}
// Play-mode saves: the board's battery-backed memories and the sectors the game
// wrote to its hard disk, kept in one folder between sessions. The original disk
// image is never written. Called on the simulation thread at host-poll boundaries.
struct PlaySaves {
    std::string cmos,pic,overlay;
    std::string journal_path;
    void open_journal(const std::filesystem::path& root) {
        const auto file=root/"bestiary.txt";
        std::error_code ec;
        if(std::filesystem::exists(file,ec)) {
            std::ifstream input(file,std::ios::binary);
            if(!gdl::bestiary::journal.load(input)) {
                std::cerr<<"Bestiary records unreadable, leaving the file untouched\n";
                return;
            }
        }
        if(!ec) {
            const auto path=file.u8string();
            journal_path.assign(path.begin(),path.end());
        }
    }
    void save_journal() {
        if(journal_path.empty() || !gdl::bestiary::journal.take_changes())return;
        gdl::SaveWriter::get().submit("bestiary:"+journal_path,
            [path=journal_path,text=gdl::bestiary::journal.snapshot()]{
                gdl::write_file_atomically(path,std::vector<uint8_t>(text.begin(),text.end()));
            });
    }
    std::vector<uint8_t> last_cmos,last_pic;   // what the files hold (confirmed written, or read at start)
    std::chrono::steady_clock::time_point next=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    uint64_t writes=0,failures=0;
    bool active()const{return !cmos.empty();}
    // The disk overlay (saved heroes, high scores) is checked every 2 s: a hero the game saved at an
    // exit or a game over reaches the file within 2 s. Unchanged, the check writes nothing and (IdeController::save_overlay)
    // touches no file.
    std::chrono::steady_clock::time_point next_overlay=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    // The writes themselves run on the SaveWriter thread (runtime/save_writer.h): this thread copies the bytes. A NVRAM image
    // in flight is kept until the writer reports it, because only then is it "the file's content" for the exit-time check.
    struct Sub {uint64_t ticket;std::shared_ptr<const std::vector<uint8_t>> bytes;};
    std::vector<Sub> subs_cmos,subs_pic;
    std::vector<uint8_t> scratch_cmos,scratch_pic;
    void report(const std::string &error,unsigned part=gdl::save_health::snapshot){
        gdl::save_health::failed.fetch_or(part);
        if(!failures++)std::cerr<<"Periodic save failed (saving will be retried): "<<error<<std::endl;
    }
    // Simulation thread: what the writer has finished since the last call.
    void pump(gdl::Machine &machine) {
        for(auto &result:gdl::SaveWriter::get().take_results()) {
            if(result.key.rfind("bestiary:",0)==0) {
                if(!result.superseded&&!result.ok) {
                    gdl::bestiary::journal.retry();
                    std::cerr<<"Bestiary record save failed: "<<result.error<<"\n";
                }
                continue;
            }
            const bool is_cmos=result.key.rfind("cmos:",0)==0,is_pic=result.key.rfind("pic:",0)==0;
            const unsigned part=is_cmos?gdl::save_health::cmos:is_pic?gdl::save_health::pic:gdl::save_health::overlay;
            if(!result.superseded){
                if(result.ok)gdl::save_health::failed.fetch_and(~part);
                else report(result.error,part);
            }
            if(!is_cmos&&!is_pic)continue;
            auto &subs=is_cmos?subs_cmos:subs_pic;
            const auto it=std::find_if(subs.begin(),subs.end(),[&](const Sub &s){return s.ticket==result.ticket;});
            if(it==subs.end())continue;
            if(result.ok) {
                if(is_cmos){machine.nvram_path=cmos;machine.nvram_file_bytes=*it->bytes;last_cmos=*it->bytes;}
                else {machine.pic_nvram_path=pic;machine.pic_nvram_file_bytes=*it->bytes;last_pic=*it->bytes;}
                ++writes;
            }
            subs.erase(it);
        }
    }
    // Everything submitted is on disk (or reported failed) when this returns: before a file is read back, a save is wiped or
    // written synchronously, at Exit to Menu and at exit. Simulation thread.
    void flush(gdl::Machine &machine) {
        if(!active())return;
        save_journal();
        gdl::SaveWriter::get().flush();
        pump(machine);
    }
    void periodic(gdl::Machine &machine,bool now_all=false) {
        const auto now=std::chrono::steady_clock::now();
        if(!active())return;
        pump(machine);
        if(now_all || now>=next_overlay)save_journal();
        gdl::AsyncSaveScope background;   // the overlay's bytes are copied here, written by the SaveWriter thread
        if(!now_all&&now<next) {
            if(now<next_overlay)return;
            next_overlay=now+std::chrono::seconds(2);
            try{if(!gdl_hardware_save_disk_overlay(overlay.c_str()))throw std::runtime_error(gdl_hardware_last_error());}
            catch(const std::exception &error){report(error.what());}
            return;
        }
        next=now+std::chrono::seconds(30);next_overlay=now+std::chrono::seconds(2);
        try {
            if(scratch_cmos.size()!=32768)scratch_cmos.resize(32768);
            // Only the newest queued snapshot will win, including when the bytes revert to the last disk image.
            if(!gdl_hardware_copy_nvram(scratch_cmos.data(),scratch_cmos.size()))throw std::runtime_error(gdl_hardware_last_error());
            const auto &ref_cmos=subs_cmos.empty()?last_cmos:*subs_cmos.back().bytes;
            if(scratch_cmos!=ref_cmos) {
                const std::string path=cmos;
                auto snapshot=std::make_shared<std::vector<uint8_t>>(scratch_cmos);
                const uint64_t ticket=gdl::SaveWriter::get().submit("cmos:"+path,[path,snapshot]{gdl::write_file_atomically(path,*snapshot);});
                subs_cmos.push_back({ticket,std::move(snapshot)});
            }
            if(scratch_pic.size()!=256)scratch_pic.resize(256);
            if(!gdl_hardware_copy_pic_nvram(scratch_pic.data(),scratch_pic.size()))throw std::runtime_error(gdl_hardware_last_error());
            const auto &ref_pic=subs_pic.empty()?last_pic:*subs_pic.back().bytes;
            if(scratch_pic!=ref_pic) {
                const std::string path=pic;
                auto snapshot=std::make_shared<std::vector<uint8_t>>(scratch_pic);
                const uint64_t ticket=gdl::SaveWriter::get().submit("pic:"+path,[path,snapshot]{gdl::write_file_atomically(path,*snapshot);});
                subs_pic.push_back({ticket,std::move(snapshot)});
            }
            // Cheap: the disk identity is known without hashing the image, and
            // an overlay with no new sector data since its last save is skipped.
            if(!gdl_hardware_save_disk_overlay(overlay.c_str()))throw std::runtime_error(gdl_hardware_last_error());
            gdl::save_health::failed.fetch_and(~gdl::save_health::snapshot);
        }catch(const std::exception &error) {
            report(error.what());
        }
        if(now_all)flush(machine);
    }
};
// Keep a complete set before each launch or wipe. A failed launch must not
// rotate out known good sets just because the player tried starting again.
static void backup_play_saves(const std::filesystem::path &root,bool before_wipe=false) {
    try{
        const auto dir=gdl::save_backups::copy(root,before_wipe);
        if(dir.empty())return;
        std::cout<<"Play saves: backed up to "<<dir.string()<<std::endl;
        gdl::save_backups::rotate(dir,before_wipe);
    }catch(const std::exception &e){
        if(before_wipe)throw;
        std::cerr<<"Save backup failed: "<<e.what()<<"\n";
    }
}
// ---- The save (docs/save_game.md). Simulation thread.
// The blocks the game packed for this PC's seated heroes since the last call go into the save.
static void profile_capture(gdl::Machine &machine,unsigned owned) {
    const gdl::console::Ram ram{machine.ram.data(),machine.ram.size()};
    const auto captures=gdl::profile_play::poll(ram,owned);
    if(!captures.empty()&&gdl::profile::note_blocks(captures)&&!gdl::profile::folder().empty()){
        for(const auto &c:captures)
            std::cout<<"Save: "<<c.name<<" (player "<<c.slot+1<<") progress kept for profile.txt\n";
    }
    static std::chrono::steady_clock::time_point retry{};
    const auto now=std::chrono::steady_clock::now();
    if(now>=retry){
        retry=now+std::chrono::seconds(2);
        gdl::profile::retry();   // written in the background; Exit to Menu and the exit flush
    }
}
#ifdef GDL_HAS_SDL
// The timekeeper RAM as a new board has it (every byte 0xFF, the clock registers kept).
static void factory_nvram() {
    std::vector<uint8_t> bytes(32768);
    if(!gdl_hardware_copy_nvram(bytes.data(),bytes.size()))throw std::runtime_error(gdl_hardware_last_error());
    std::fill(bytes.begin(),bytes.begin()+0x7FF0,uint8_t(0xFF));
    if(!gdl_hardware_load_nvram(bytes.data(),bytes.size()))throw std::runtime_error(gdl_hardware_last_error());
}
// Finish local writes before adopting a party checkpoint, including a first
// session that hasn't reached the 30 s CMOS/PIC interval yet.
static void hold_local_saves(gdl::Machine &machine,PlaySaves &saves) {
    if(g_online_saves_held.load())return;
    if(saves.active()){
        saves.flush(machine);
        const auto failures=saves.failures;
        saves.periodic(machine,true);
        if(saves.failures!=failures||saves.last_cmos.size()!=32768||saves.last_pic.size()!=256)
            throw std::runtime_error("Cannot preserve local saves before joining the party.");
    }
    g_online_saves_held.store(true);
}
// Run only after the board reset has cancelled party IDE transfers. A failed
// restore must keep the write guard up, never write the host's state locally.
static void reload_local_saves(gdl::Machine &machine,PlaySaves &saves) {
    machine.load_disk_overlay(saves.overlay);
    machine.load_nvram_image(saves.cmos);
    machine.load_pic_nvram_image(saves.pic);
    saves.last_cmos=machine.nvram_file_bytes;
    saves.last_pic=machine.pic_nvram_file_bytes;
    std::cout<<"Save: the party is over; this PC's own saves are back"<<std::endl;
}
// New Game over a save: a copy goes to <saves>/autobackup, then the board starts from blank saves and no heroes.
static void wipe_saves(gdl::Machine &machine,PlaySaves &saves) {
    saves.flush(machine);   // a background write must not recreate a file this erases, nor land after it
    const auto root=std::filesystem::u8path(saves.overlay).parent_path();
    if(saves.active()) {
        // The copy must hold the newest progress, also what the background writer still has.
        if(!gdl::profile::flush())throw std::runtime_error("New Game could not back up the heroes: their progress could not be saved. The save was left as it was.");
        backup_play_saves(root,true);
        // All or nothing: every file is moved aside first, so a file another program holds open stops New Game with the
        // save exactly as it was, not with some of its files gone (the removal used to throw part-way).
        std::vector<std::pair<std::filesystem::path,std::filesystem::path>> moved;
        for(const char *name:{"disk.gdlovl","timekeeper.bin","heroes.txt","heroes.txt.bak"}) {
            const auto from=root/name;auto aside=from;aside+=".wiping";
            std::error_code ec;
            if(!std::filesystem::exists(std::filesystem::symlink_status(from,ec)))continue;
            std::filesystem::rename(from,aside,ec);
            if(ec) {
                const std::string why=ec.message();
                for(auto it=moved.rbegin();it!=moved.rend();++it){std::error_code back;std::filesystem::rename(it->second,it->first,back);}
                throw std::runtime_error(std::string("New Game could not erase ")+name+" ("+why+"). The save was left as it was.");
            }
            moved.emplace_back(from,aside);
        }
        for(const auto &entry:moved){std::error_code ec;std::filesystem::remove(entry.second,ec);}
        gdl::console::heroes_open((root/"heroes.txt").string());
    }
    if(!gdl_hardware_discard_disk_overlay())throw std::runtime_error(gdl_hardware_last_error());
    factory_nvram();
    machine.nvram_file_bytes.clear();saves.last_cmos.clear();
    gdl::profile::wipe();
    if(!g_new_game_hero.empty()){
        const auto created=gdl::profile::create(g_new_game_hero);
        if(!created.ok)throw std::runtime_error(created.error);
#if defined(GDL_HAS_SDL)
        gdl::achievements::tracker().forget_hero(created.hero.name);
#endif
        g_new_game_hero.clear();
    }
    gdl::profile_play::clear_seats();gdl::profile_play::reset_tracking();
    std::cout<<"Save: New Game - the save was erased (a copy is in "<<(root/"autobackup").string()<<")"<<std::endl;
}
// Play style (docs/console_play.md), simulation thread, every host poll of a play session.
// movie: this poll's read_movie_shown.
static void console_play_poll(gdl::Machine &machine,PlaySaves &saves,gdl::Platform *platform,const gdl::MovieShown &movie) {
    const auto &c=g_console_style;
    const gdl::console::Ram ram{machine.ram.data(),machine.ram.size()};
    const auto now=std::chrono::steady_clock::now();
    gdl::console::set_gold_health(c.free_play&&c.health_gold>0.0f,c.health_gold);
    gdl::console::hold(ram,c.free_play,!c.continue_countdown,!c.ingame_notifications);
    if(platform) {
        std::array<int,4> gold{};
        for(int p=0;p<4;++p)gold[size_t(p)]=int(ram.u32(gdl::console::record(p)+gdl::console::kGold));
        platform->set_health_offer(c.free_play&&gdl::console::free_play(ram)?gdl::console::health_price(ram,c.health_gold):-1,gold);
        std::array<int,4> health{};unsigned in_level=0;
        // Only in play (0x400F, 0x400B), and never while a movie is on the screen (a cinematic inside a level keeps the
        // play state and the players' records: the Buy hint would sit over it, e.g. in split screen where no plate hides it).
        const uint32_t game_state=ram.u32(gdl::console::kGameState)&0xFFFFu;
        const bool level=(game_state==0x400Fu||game_state==0x400Bu)&&!(movie.valid&&movie.fade<255);
        for(int p=0;p<4;++p) {
            {const float hp=ram.f32(gdl::console::record(p)+gdl::console::kHealth);   // a float in the record; guest RAM may hold NaN/inf: float->int would be undefined
             health[size_t(p)]=std::isfinite(hp)?int(std::clamp(hp,-1.0e6f,1.0e6f)):0;}
            if(level&&((ram.u32(gdl::console::kInGame)>>p)&1u)&&ram.u32(gdl::console::record(p)+gdl::console::kState)==1u)in_level|=1u<<p;
        }
        // A pick-up card (PickupPopupsUpdate: 24 slots at 0x8021E070, stride 0x20, state +0 1..4 up, player +4) is over
        // that player's plate: the Buy health hint stands aside for it.
        unsigned cards=0;
        for(uint32_t slot=0;slot<24;++slot) {
            const uint32_t at=0x8021E070u+slot*0x20u;
            const int32_t state=int32_t(ram.u32(at));const uint32_t who=ram.u32(at+4);
            if(state>=1&&state<=4&&who<4)cards|=1u<<who;
        }
        platform->set_hint_players(health,in_level,cards);
        if(gdl_splitscreen||gdl::scene_render::split::g_minimal_hud.load(std::memory_order_relaxed))gdl::split_hud::publish(machine.ram.data(),machine.ram.size(),gdl::console::free_play(ram));
    }
    if(!g_online_saves_held.load())gdl::console::entries_poll(ram,false);
    for(const auto &note:gdl::console::take_entry_notes())
        std::cout<<"Play style: player "<<note.player+1<<" "<<note.initials<<": "<<(note.known?"continues their saved hero":"starts a new hero, code entered for them")<<std::endl;
    static gdl::console::ContinueCounts seen_continues;
    if(const auto counts=gdl::console::continue_counts();counts.paid!=seen_continues.paid||counts.free!=seen_continues.free) {
        std::cout<<"Play style: continue "<<(counts.paid!=seen_continues.paid?"paid in gold, full health":"free, half health")<<std::endl;
        seen_continues=counts;
    }
    if(const auto refusal=gdl::console::take_refusal();refusal.player>=0) {
        std::cout<<"Play style: player "<<refusal.player+1<<" needs "<<refusal.price<<" gold for health and has "<<refusal.gold<<std::endl;
        if(platform)platform->note_health_refusal(refusal.player,refusal.price,refusal.gold);
    }
    static std::chrono::steady_clock::time_point next_autosave{};
    static uint64_t completed=0;
    if(c.saves&&!g_online_saves_held.load()) {
        const unsigned savable=gdl::console::savable_players(ram);
        if(!savable)next_autosave=now+std::chrono::seconds(60);   // a minute of play after entering a level
        else if(now>=next_autosave){gdl::console::request_save(savable);next_autosave=now+std::chrono::seconds(60);}
    }
    if(const uint64_t done=gdl::console::saves_completed();done!=completed&&!gdl::console::save_busy()) {
        std::cout<<"Play saves: the game completed "<<done-completed<<" hero commit"<<(done-completed==1?"":"s")<<std::endl;
        completed=done;if(!g_online_saves_held.load())saves.periodic(machine,true);
    }
}
#endif
#ifdef GDL_HAS_SDL
// "--virtual-pad-script FILE": lines "GUEST_MS button NAME 0|1" or
// "GUEST_MS axis leftx|lefty|rightx|righty|left_trigger|right_trigger VALUE", applied to an SDL virtual gamepad in this
// process once the game has run GUEST_MS milliseconds. NAME uses the settings
// vocabulary (south, back, start, dpad_up, ...). Diagnostic only.
// A time written "+N" means N wall-clock milliseconds after the previous event
// (needed while the PC menu has the game paused and guest time stands still).
// Optional fifth field "padN" (1-4) addresses the Nth pad of --virtual-pads. "GUEST_MS host ACTION 0"
// performs a host action instead (players, reimport, operator_menu; Platform::open_host_screen).
struct VirtualPadEvent {uint64_t guest_ms;bool axis;int index;int value;bool wall_relative=false;int pad=0;std::string host;int plug=0;std::string style;};
std::vector<VirtualPadEvent> load_virtual_pad_script(const std::string &path) {
    std::ifstream in(path);if(!in)throw std::runtime_error("cannot open virtual pad script: "+path);
    std::vector<VirtualPadEvent> events;std::string line;
    while(std::getline(in,line)) {
        if(line.empty()||line[0]=='#')continue;
        std::istringstream fields(line);VirtualPadEvent event{};std::string when,kind,name,pad;long long value=0;
        if(!(fields>>when>>kind>>name>>value)||when.empty())throw std::runtime_error("bad virtual pad script line: "+line);
        if(fields>>pad){if(pad.size()!=4||pad.compare(0,3,"pad")!=0||pad[3]<'1'||pad[3]>'4')throw std::runtime_error("bad virtual pad name (pad1-pad4): "+line);event.pad=pad[3]-'1';}
        event.wall_relative=when[0]=='+';event.guest_ms=number(event.wall_relative?when.substr(1):when);
        if(kind=="host"){event.host=name;}
        // Hot-plug (2026-11-18): "MS attach STYLE 0 padN" plugs pad N in (xbox, playstation, nintendo, generic,
        // or default), "MS detach - 0 padN" unplugs it.
        else if(kind=="attach"){event.plug=1;event.style=name;}
        else if(kind=="detach"){event.plug=-1;}
        else if(kind=="button"){event.axis=false;event.index=name=="guide"?int(SDL_GAMEPAD_BUTTON_GUIDE):gdl::gamepad_binding_button(name);event.value=value!=0;
            if(event.index<0)throw std::runtime_error("unknown virtual pad button: "+name);}
        else if(kind=="axis"&&value>=-32768&&value<=32767){
            event.axis=true;event.value=int(value);
            if(name=="leftx")event.index=SDL_GAMEPAD_AXIS_LEFTX;
            else if(name=="lefty")event.index=SDL_GAMEPAD_AXIS_LEFTY;
            else if(name=="rightx")event.index=SDL_GAMEPAD_AXIS_RIGHTX;
            else if(name=="righty")event.index=SDL_GAMEPAD_AXIS_RIGHTY;
            else if(name=="left_trigger")event.index=SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
            else if(name=="right_trigger")event.index=SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
            else throw std::runtime_error("unknown virtual pad axis: "+name);
        }
        else throw std::runtime_error("bad virtual pad script line: "+line);
        if(!event.wall_relative&&!events.empty()&&!events.back().wall_relative&&event.guest_ms<events.back().guest_ms)throw std::runtime_error("virtual pad script times must not decrease");
        events.push_back(event);
    }
    return events;
}
#endif
void help() {
    std::cout<<"Gauntlet Dark Legacy native recompilation host\n"
      <<"Usage: gdl_port [options]\n"
      <<"With no diagnostic option the game starts for playing: a window with sound, native boot,\n"
      <<"the program read from roms/gauntdl.img and the sound ROM from roms/gauntdl.zip (docs/play_mode.md).\n"
      <<"  --play                 Force those play defaults together with diagnostic options\n"
      <<"  --data DIR             Keep settings, game files, saves, caches and logs under one folder\n"
      <<"  --disk PATH            Raw game disk image (default: roms/gauntdl.img near the program)\n"
      <<"  --rom-zip PATH         ROM archive holding vegassio.bin (default in play: roms/gauntdl.zip)\n"
      <<"  --save-dir PATH        Folder for saves (CMOS, PIC memory, disk writes). Play default:\n"
      <<"                         the per-user GauntletDL folder, or GDL_SAVE_DIR. --no-saves keeps nothing\n"
      <<"  --mod-pack PATH        Load a GDL_DATA_PACK_1 manifest/directory for texture and data overrides\n"
      <<"Diagnostic options (any of these selects the bounded, headless diagnostic defaults):\n"
      <<"  --menu-save-test PATH  With --settings-menu: do the menu's Apply & save with PATH as the edited settings, then exit (headless)\n"
      <<"  --menu-render-test N   With --settings-menu: draw N frames of the open menu offscreen, then exit (headless)\n"
      <<"  --title-screen         Window runs: show the title screen also in a scripted run (play sessions always do)\n"
      <<"  --ui-capture DIR       Window runs: save title, pause, confirmation and options pictures (PPM) there\n"
      <<"  --autodetect-quality   Run the first-start quality detection in this run even with saved settings, headless or scripted\n"
      <<"  --headless             Window runs (--play, --window, --settings-menu) without a visible window:\n"
      <<"                         SDL offscreen video, software renderer, dummy audio device, no message boxes\n"
      <<"  --elf PATH             Original complete extracted ELF (default extract/gauntdl_game_complete.elf)\n"
      <<"  --entry ADDRESS        Override ELF entry for a documented bring-up experiment\n"
      <<"  --ram-image PATH       Import an exact-size reference RAM capture\n"
      <<"  --cpu-state PATH       Import named r#/f#/cp0_# registers; omitted fields keep reset values\n"
      <<"  --nile-state PATH      Import 512-byte partial Nile register/timer/IRQ capture after disk attach\n"
      <<"  --uart-state PATH      Import captured, explicitly idle NS16550 state before Nile IRQ state\n"
      <<"  --native-boot          Build the boot ROM hand-off state from built-in constants; replaces\n"
      <<"                         --ram-image/--cpu-state/--nile-state/--uart-state (docs/native_boot.md)\n"
      <<"  --elf-from-disk        Read the game executable (/CODE/vmunix) from the --disk image instead of --elf\n"
      <<"  --virtual-pad-script PATH  Window runs: drive an in-process SDL virtual gamepad from a timed script\n"
      <<"  --virtual-pads LIST        Window runs: attach several virtual pads (xbox, playstation, nintendo, generic), for padN script lines\n"
      <<"                             script lines MS attach STYLE 0 padN / MS detach - 0 padN plug a pad in or out (hot-plug)\n"
      <<"  --import-roms ZIP --import-disk DISK  Import the game files into the data folder (CHD or raw disk) and exit\n"
      <<"  --prepare              Windowless import mode for --disk and --rom-zip (RecompLauncher); copies raw disks\n"
      <<"  --import-copy              With a raw disk: copy it into the data folder instead of using it in place\n"
      <<"  --data-dir DIR             Folder of the imported game files (per-user default, or GDL_DATA_DIR)\n"
      <<"  --import-screen            Window runs: show the first-run import screen even when game files are found\n"
      <<"  --live-input-audit PATH    Window runs: write every input value change the game actually read\n"
      <<"  --input-without-focus      Window runs: accept controller input although the window is not focused\n"
      <<"  --steps COUNT          Bounded instruction budget (default 100000)\n"
      <<"  --trace PATH           Instruction/MMIO/exception CSV trace\n"
      <<"  --trace-events PATH    MMIO/exception trace without every instruction row\n"
      <<"  --trace-registers      Add full GPR/HI/LO/FCR31/Count R rows to the selected trace\n"
      <<"  --snapshot PATH        Save CPU registers and full RAM after stop\n"
      <<"  --stop-before-pc ADDR  Stop before the first exact PC match (diagnostic checkpoint)\n"
      <<"  --diagnostic-clock     Approximate one CPU cycle per instruction; NOT accuracy validation\n"
      <<"  --mame-interpreter-costs  Pinned 0.289 -nodrc instruction costs; device scheduler parity unverified\n"
      <<"  --mame-drc-hotspots    Opt-in four exact DRC polling charges; requires interpreter costs\n"
      <<"  --no-idle-fast-forward  Use scalar polling loops for equivalence diagnostics\n"
      <<"  --no-idle-loop-runner  Disable the native wait-loop runner for diagnostics\n"
      <<"  --eager-cpu-clock     Materialize Count/Random every instruction for diagnostics\n"
      <<"  --eager-bus-clock     Disable quiet CPU bus retirement batching for comparisons\n"
      <<"  --no-native-arithmetic-prefixes  Use scalar instruction hooks in exact math prefixes\n"
      <<"  --no-quiet-instruction-hooks  Use original per-instruction bookkeeping for comparisons\n"
      <<"  --cycle-budget N       Optional CPU slice; finishes an outstanding branch delay slot\n"
      <<"  --dispatch-exceptions  Dispatch guest exception vectors instead of stopping on first exception\n"
      <<"  --disk-info PATH       Inspect Atari fsys image without booting the guest\n"
      <<"  --disk PATH            Attach original raw IDE image (default roms/gauntdl.img)\n"
      <<"  --disk-overlay PATH    Opt-in persistent completed disk writes; verifies original image identity\n"
      <<"  --dcs-rom PATH         Attach the exact 32768-byte original DCS2 boot ROM\n"
      <<"  --dsp-profile PATH     Save DSP PC counts/program for diagnostics; forces scalar DSP\n"
      <<"  --dsp-profile-start-cycle N  Begin DSP counts at the specified main-CPU cycle\n"
      <<"  --audio-capture PATH   Capture actual DCS PCM with rational rates and original channel order\n"
      <<"  --audio-capture-frames N  Bounded complete-frame capture (default 1000000)\n"
      <<"  --frame-capture PATH   Save the last real GPU frame as PPM plus PATH.json metadata\n"
      <<"  --frame-gallery DIR    Save first/every 300th real scanout after stop (64 frames/128 MiB)\n"
      <<"  --rtc YYYY-MM-DDTHH:MM:SS  Explicit RTC seed (default: the PC's local time in play mode,\n"
      <<"                         2000-01-01T00:00:00 in diagnostic runs)\n"
      <<"  --rtc-state PATH       Import captured M48T37 counters, SRAM and fractional phase\n"
      <<"  --nvram-image PATH     Import 32768-byte CMOS image while preserving the RTC seed\n"
      <<"  --save-nvram PATH      Atomically export CMOS; existing target must be the loaded image\n"
      <<"  --pic-serial-image PATH  Import an exact 16-byte captured PIC2 identity\n"
      <<"  --pic-nvram-image PATH Import an exact 256-byte PIC2 NVRAM image\n"
      <<"  --save-pic-nvram PATH  Atomically export PIC2 NVRAM after the run\n"
      <<"  --input-replay PATH    Diagnostic guest-cycle control timeline; replaces live game input\n"
      <<"  --input-replay-audit PATH  Record exact cycles where replay inputs were sampled\n"
      <<"  --settings PATH        Read PC options (default gdl_settings.ini)\n"
      <<"  --save-settings PATH   Save validated PC options and exit\n"
      <<"  --window               Open SDL3 window with original scanout, audio and mapped controls\n"
      <<"  --settings-menu        Open PC settings without loading the game; save to --settings path\n"
      <<"                         In game: F1, Escape or controller Guide opens settings and pauses\n"
      <<"  --width N --height N --mode windowed|borderless|fullscreen\n"
      <<"  --aspect original|stretch (default preserves original proportions)\n"
      <<"  --joysticks 8way|49way  Live window controls (default reference 8-way DIP)\n"
      <<"  --vsync 0|1 --render-cap N (0 uncapped) --volume 0..1\n"
      <<"  --aa off|fxaa|fxaa_high --anisotropy 1|2|4|8|16 --renderer-workers 0..8\n"
      <<"  --integer-scale 0|1 --filter nearest|linear --refresh-hz N (0 automatic)\n"
      <<"  --gamma 0.5..2.5 --sharpness 0..1 --scanlines 0..0.8 --fps-overlay 0|1\n"
      <<"  --pause-unfocused 0|1  Optional focus-loss pause\n"
      <<"  --stop-before-pc-after-cycle N  Arm --stop-before-pc only once the CPU cycle count reaches N\n"
      <<"  --set KEY=VALUE        Any key of the settings file for this run (docs/pc_settings_menu.md)\n"
      <<"  --preset NAME          low|medium|high|arcade_original|arcade_clean|enhanced|enhanced_crt for this run\n"
      <<"  --list-settings        Print every setting, its values, default and status, and exit\n"
      <<"\nThis bring-up executable reports unsupported hardware and untranslated PCs.\n"
      <<"DCS audio requires its original ROM and a host playback or capture sink.\n"
      <<"GPU frames are presented only after the original video timing and scanout are configured.\n";
}
}
// Bridge: the renderer still takes its mode from environment variables that
// are read once when the graphics device and the scene source start. Translate
// the settings into them before the window and the board exist. A variable
// already set in the environment wins, so scripted runs keep full control.
// Default settings (software renderer, scene source off) set nothing.
void bridge_renderer_settings(const gdl::PcSettings &settings) {
    bool scene=false;
    const bool print_env=std::getenv("GDL_PRINT_RENDERER_ENV")!=nullptr;     // tools: replay the game's renderer mode in gdl_scene_render
    for(const auto &variable:gdl::renderer_environment(settings)) {
        if(print_env)std::cout<<"RENDERER_ENV "<<variable.first<<"="<<variable.second<<"\n";
#ifndef _WIN32
        if(variable.first=="GDL_RENDERER"||variable.first=="GDL_RENDER_EXACT"||variable.first=="GDL_RENDER_SCALE"||
           variable.first=="GDL_RENDER_STATS"||variable.first=="GDL_RENDER_DEPTH")continue;
#endif
        if(variable.first=="GDL_SCENE_SOURCE")scene=true;
        if(const char *existing=std::getenv(variable.first.c_str())) {
            std::cout<<"Renderer option "<<variable.first<<"="<<existing<<" kept from the environment (settings ask for "<<variable.second<<")\n";
            continue;
        }
#ifdef _WIN32
        if(_putenv_s(variable.first.c_str(),variable.second.c_str()))throw std::runtime_error("cannot set "+variable.first);
#else
        if(setenv(variable.first.c_str(),variable.second.c_str(),1))throw std::runtime_error("cannot set "+variable.first);
#endif
        std::cout<<"Renderer option "<<variable.first<<"="<<variable.second<<" from settings (renderer="<<settings.renderer<<")\n";
    }
#ifdef _WIN32
    if(scene||std::getenv("GDL_SCENE_OFFSCREEN")) {   // GDL_SCENE_OFFSCREEN alone: the headless presenter for the stock picture (tools/perf base presets)
        gdl::gpu::start_scene_source();
    }
#else
    (void)scene;
#endif
}
// File names in runtime_dlls/ beside the executable (vendor upscaler DLLs,
// docs/upscalers.md 14), for the About page and the technique list.
std::vector<std::string> runtime_dll_names(const std::filesystem::path &executable) {
    std::vector<std::string> names;std::error_code ec;
    const auto folder=executable.parent_path()/"runtime_dlls";
    if(executable.empty()||!std::filesystem::is_directory(folder,ec))return names;
    for(const auto &entry:std::filesystem::directory_iterator(folder,ec))
        if(entry.is_regular_file(ec)&&entry.path().extension()==".dll")names.push_back(entry.path().filename().string());
    std::sort(names.begin(),names.end());
    return names;
}
// Host timing for the paced (window) run, 2026-11-18 (agent perf_pacing, docs/performance_pacing_20261118.md).
// The simulation thread waits for its real-time deadline; std::this_thread::sleep_for(1 ms) wakes on the
// system timer (1 ms when SDL's timeBeginPeriod is honoured, 15.6 ms when Windows 11 ignores it for a
// window that is not visible), so the game ran in bursts and its frames reached the scene interpolator up to
// 16 ms early or late (measured: capture arrival jitter s.d. 8.8 ms). A high-resolution waitable timer wakes
// within about 0.5 ms whatever the timer resolution.
#ifdef _WIN32
extern "C" {
__declspec(dllimport) void *__stdcall CreateWaitableTimerExW(void *attributes,const wchar_t *name,unsigned long flags,unsigned long access);
__declspec(dllimport) int __stdcall SetWaitableTimer(void *timer,const long long *due,long period,void *routine,void *argument,int resume);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *handle,unsigned long milliseconds);
__declspec(dllimport) int __stdcall CloseHandle(void *handle);
__declspec(dllimport) void *__stdcall GetCurrentThread(void);
__declspec(dllimport) void *__stdcall GetCurrentProcess(void);
__declspec(dllimport) int __stdcall SetThreadPriority(void *thread,int priority);
__declspec(dllimport) int __stdcall SetProcessInformation(void *process,int information_class,void *information,unsigned long size);
__declspec(dllimport) int __stdcall TerminateProcess(void *process,unsigned int code);
void __cdecl _cexit(void);
}
#else
#include <unistd.h>
#include <sys/resource.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif
namespace gdl { void prefer_performance_cores_for_current_thread(); void release_performance_cores(unsigned long thread_id); }   // runtime.cpp
namespace {
class PreciseSleep {
public:
#ifdef _WIN32
    PreciseSleep():timer_(CreateWaitableTimerExW(nullptr,nullptr,0x00000002u/*HIGH_RESOLUTION*/,0x1F0003u/*TIMER_ALL_ACCESS*/)) {}
    ~PreciseSleep(){if(timer_)CloseHandle(timer_);}
#else
    PreciseSleep()=default;
    ~PreciseSleep()=default;
#endif
    PreciseSleep(const PreciseSleep&)=delete;
    PreciseSleep& operator=(const PreciseSleep&)=delete;
    // Keep polling controls between presentations, but don't sleep past
    // the next UI tick. A plain 1 ms sleep can take a whole Windows tick.
    void poll_wait(std::chrono::steady_clock::duration remaining){
        sleep(std::min<std::chrono::steady_clock::duration>(remaining,std::chrono::milliseconds(1)));
    }
    void sleep(std::chrono::steady_clock::duration length) {
        if(length<=std::chrono::steady_clock::duration::zero())return;
#ifdef _WIN32
        if(timer_) {
            const long long due=-std::max<long long>(1,std::chrono::duration_cast<std::chrono::nanoseconds>(length).count()/100);
            if(SetWaitableTimer(timer_,&due,0,nullptr,nullptr,0)){WaitForSingleObject(timer_,0xFFFFFFFFu);return;}
        }
#endif
        std::this_thread::sleep_for(length);
    }
private:
#ifdef _WIN32
    void *timer_=nullptr;
#endif
};
// A game: the system must not treat the process as background work (EcoQoS moves it to the efficiency
// cores of a hybrid CPU and lowers its clock when the window is not in front) and must honour its timer
// resolution request also while the window is hidden or covered.
// A background start-up preparer that has written the castle checkpoint goes on to the fly-over checkpoints while the
// player plays (and an attract-demo preparer is never waited for): from then on nobody waits for it, so it runs as
// background work and never takes CPU time from the game (2026-12-17: it ran at normal priority after the title had
// waited for it, its simulation thread above normal and EcoQoS explicitly off, beside the player's session).
// Below-normal class, then background mode (very low I/O priority and low memory priority: its 17-24 MB checkpoint
// writes and disk-image reads queue behind the game's level loads; background CPU scheduling), then EcoQoS (the
// efficiency cores of a hybrid CPU). The simulation thread's raise (raise_thread_priority: base 7 in a below-normal
// process, the same as the player's scene load workers) is taken back. A preparer cut short by the end of the
// player's session loses nothing it finished: every checkpoint is written whole, and a later preparer only makes the
// fly-overs that are still missing.
std::atomic<bool> g_background_preparation{false};
#ifdef _WIN32
extern "C" {
__declspec(dllimport) int __stdcall SetPriorityClass(void *process,unsigned long priority_class);
__declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);
__declspec(dllimport) void *__stdcall OpenThread(unsigned long access,int inherit,unsigned long thread_id);
__declspec(dllimport) int __stdcall GetSystemMetrics(int index);
__declspec(dllimport) void *__stdcall GetDC(void *window);
__declspec(dllimport) int __stdcall ReleaseDC(void *window,void *dc);
__declspec(dllimport) int __stdcall GetDeviceCaps(void *dc,int index);
}
std::atomic<unsigned long> g_simulation_thread_id{0};
#endif
// The primary display's desktop mode before SDL is up, for the first start's smart defaults. They used to get the
// settings defaults (1920x1080) and a literal 60 Hz, so apply_smart_base_defaults never saw a 1440p, 4K or high
// refresh desktop and picked every resolution-dependent default (upscaler or native AA) for 1080p 60 Hz while the
// borderless window then rendered at the real desktop size (2026-12-17 audit c_presets-2). The manifest makes the
// process per-monitor DPI aware, so these are real pixels. A first start opens on the primary display.
bool primary_display_mode(int &width,int &height,int &refresh_hz) {
#ifdef _WIN32
    const int w=GetSystemMetrics(0/*SM_CXSCREEN*/),h=GetSystemMetrics(1/*SM_CYSCREEN*/);
    if(w<320||h<240)return false;
    int hz=0;
    if(void *dc=GetDC(nullptr)){hz=GetDeviceCaps(dc,116/*VREFRESH*/);ReleaseDC(nullptr,dc);}
    width=w;height=h;refresh_hz=hz>1?hz:60;   // 0 or 1: the hardware default rate, reported as unknown
    return true;
#else
    // Linux / macOS: the software renderer path, whose defaults do not depend on the display; the window follows it.
    (void)width;(void)height;(void)refresh_hz;
    return false;
#endif
}
void enter_background_preparation() {
    if(g_background_preparation.exchange(true))return;
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(),0x00004000u/*BELOW_NORMAL_PRIORITY_CLASS*/);
    SetPriorityClass(GetCurrentProcess(),0x00100000u/*PROCESS_MODE_BACKGROUND_BEGIN*/);
    struct {unsigned long version,control_mask,state_mask;} throttling{1u,0x1u,0x1u}; // EXECUTION_SPEED on (EcoQoS)
    SetProcessInformation(GetCurrentProcess(),4/*ProcessPowerThrottling*/,&throttling,sizeof throttling);
    if(const unsigned long id=g_simulation_thread_id.load()) {
        if(void *thread=OpenThread(0x0400u/*THREAD_SET_LIMITED_INFORMATION*/,0,id)){SetThreadPriority(thread,0/*THREAD_PRIORITY_NORMAL*/);CloseHandle(thread);}
        gdl::release_performance_cores(id);
    }
#elif defined(__linux__)
    // Linux applies a nice value per thread: every thread of the process now, and the threads made later inherit it.
    std::error_code ec;
    for(const auto &task:std::filesystem::directory_iterator("/proc/self/task",ec))
        setpriority(PRIO_PROCESS,id_t(std::strtoul(task.path().filename().string().c_str(),nullptr,10)),10);
#else
    setpriority(PRIO_PROCESS,0,10);
#endif
    std::cout<<"Fast boot: the checkpoint preparation continues as background work"<<std::endl;
}
void request_game_scheduling() {
    if(g_background_preparation.load())return;
#ifdef _WIN32
    struct {unsigned long version,control_mask,state_mask;} throttling{1u,0x1u|0x4u,0u}; // EXECUTION_SPEED | IGNORE_TIMER_RESOLUTION, both off
    SetProcessInformation(GetCurrentProcess(),4/*ProcessPowerThrottling*/,&throttling,sizeof throttling);
#endif
}
void raise_thread_priority() {
    if(g_background_preparation.load())return;   // background work: nothing of it above normal
    gdl::perf::name_thread("simulation");
#ifdef _WIN32
    g_simulation_thread_id.store(GetCurrentThreadId());
    SetThreadPriority(GetCurrentThread(),1/*THREAD_PRIORITY_ABOVE_NORMAL*/);
    gdl::prefer_performance_cores_for_current_thread();   // runtime.cpp: high QoS, P-cores of a hybrid CPU
#else
    // Linux: the simulation thread decides the frame rate; a desktop's background work must not preempt it
    // (rtkit / setpriority through SDL; refused quietly without permission, as before).
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
#endif
}
// Exit deadline. A closed game must leave the process list: shutdown joins many threads (presenter, scene
// builder, sound loader, update check, network) and unloads GPU and vendor libraries, and any one of them that
// never returns used to leave a windowless process the player had to end by hand. Each stage of the shutdown
// arms a deadline; a detached thread ends the process when it passes. Arming again replaces the deadline.
[[noreturn]] void end_process_now(int code) {
    std::fflush(stdout);std::fflush(stderr);
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(),static_cast<unsigned>(code));
#endif
    std::_Exit(code);
}
std::atomic<long long> g_exit_deadline_ms{0};
std::atomic<int> g_exit_deadline_code{0};
std::atomic<const char*> g_exit_deadline_stage{""};
void arm_exit_deadline(int ms,int code,const char *stage) {
    const auto now_ms=[]{return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();};
    g_exit_deadline_code.store(code);g_exit_deadline_stage.store(stage);
    g_exit_deadline_ms.store(static_cast<long long>(now_ms())+ms);
    static std::once_flag started;
    std::call_once(started,[now_ms]{
        try {
            std::thread([now_ms]{
                for(;;) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    if(static_cast<long long>(now_ms())<g_exit_deadline_ms.load())continue;
                    std::fprintf(stderr,"Exit: %s did not finish in time; the process is ended now\n",g_exit_deadline_stage.load());
                    end_process_now(g_exit_deadline_code.load());
                }
            }).detach();
        } catch(...) {}
    });
}
int gdl_main(int argc,char **argv);
}
int main(int argc,char **argv) {
    gdl::maybe_exec_isa_variant(argv);   // Linux: switch to the x86-64-v3 player when the CPU has it
#if defined(__linux__)
    // Linux rounds every timed sleep up by the thread's timer slack (50 us default, often more for desktop
    // sessions under a power profile): the simulation's 2 ms pacing waits and the presentation loop's 1 ms
    // naps then woke late in bursts. 1 ns slack, inherited by every thread created after this.
    prctl(PR_SET_TIMERSLACK,1UL,0UL,0UL,0UL);
#endif
    const int code=gdl_main(argc,argv);
    // Static destructors and library unloading are bounded too. On Windows the process is ended right after the
    // destructors: returning would stop the deadline thread first and then unload every library with nothing
    // left to end a stuck one.
    arm_exit_deadline(10000,code,"the final clean-up");
    // Worker threads that read function-local statics must be gone before the static destructors run.
#ifdef GDL_HAS_SDL
    gdl::hero_overlay::shutdown();
    gdl::select3d::shutdown();
    gdl::outfits::shutdown();
    gdl::hall_of_heroes_shutdown();
#endif
    gdl::sound_engine_shutdown();
#ifdef _WIN32
    _cexit();
    end_process_now(code);
#else
    return code;
#endif
}
namespace {
int gdl_main(int argc,char **argv) {
    // Destroyed after every other local of main (machine, video route), before static destruction.
    struct LiveRendererStop{~LiveRendererStop(){gdl_hardware_finish_video();gdl::graphics::VoodooDevice::stop_live_renderer();}} live_renderer_stop;
    const auto program_start=std::chrono::steady_clock::now();
    const auto since_start=[program_start]{return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-program_start).count();};
    std::cout<<std::unitbuf;
    std::unique_ptr<SessionLog> session_log;
    bool error_box=false; // play mode: also show failures in a message box
    try {
        // GDL_BOOT_PROBE=1 (tools/boot/measure_boot_phases.py): a --headless run takes the player's launch path
        // (data-folder saves, castle checkpoint, fast boot), prints "Timing: phase" marks and stops once the
        // title gameplay would be revealed. Startup measurement without a visible window.
        const bool boot_probe=[]{const char *v=std::getenv("GDL_BOOT_PROBE");return v&&*v&&std::string(v)!="0";}();
        const auto phase=[&](const char *name){if(boot_probe)std::cout<<"Timing: phase "<<name<<" "<<since_start()<<" ms\n";};
        // GDL_PREPARE_CASTLE_CACHE: only build the castle checkpoint, then exit (READY refresh, --prepare, and the
        // background refresh after a session, "background", which leaves the player's session log alone).
        const char *const castle_env=std::getenv("GDL_PREPARE_CASTLE_CACHE");
        const bool castle_background=castle_env&&std::string(castle_env)=="background";
        const bool prepare_graphics=castle_env&&std::string(castle_env)=="ready";
        // These runs take the player's launch path also with --headless (no window is created at all).
        const bool player_headless=boot_probe||castle_env!=nullptr;
        // GDL_BOOT_PROBE also keeps a launch with a scripted pad a player's (a session that plays, exits to the menu and
        // closes: which checkpoint does the next start find?).
        const auto diagnostic=[&](const std::string &arg){return diagnostic_option(arg)&&!(player_headless&&arg=="--headless")&&
            !(boot_probe&&(arg=="--virtual-pads"||arg=="--virtual-pad-script"||arg=="--input-without-focus"));};
        // Play mode: explicit --play, or no diagnostic option at all.
        bool play=true,settings_given=false;
        for(int i=1;i<argc;i++){const std::string arg=argv[i];if(arg=="--play"){play=true;break;}if(diagnostic(arg))play=false;}
        const auto roots=asset_roots(argc?argv[0]:nullptr);
        const auto found_disk=locate(roots,"roms/gauntdl.img"),found_zip=locate(roots,"roms/gauntdl.zip");
        std::filesystem::path data_root;
        bool data_given=false;
        for(int i=1;i<argc;i++){
            const std::string arg=argv[i];
            if(arg=="--data") {
                if(i+1>=argc)throw std::runtime_error("missing data path");
                data_root=std::filesystem::u8path(argv[++i]);data_given=true;
            }else if(arg.rfind("--data=",0)==0) {
                data_root=std::filesystem::u8path(arg.substr(7));data_given=true;
            }
        }
        if(!data_given) {
            if(auto root=gdl::env_path("RECOMPLAUNCHER_DATA");!root.empty())data_root=std::move(root);
            else if(auto root2=gdl::env_path("GDL_DATA_ROOT");!root2.empty())data_root=std::move(root2);
            else data_root=portable_data_root((argc?argv[0]:nullptr));
        }
        if(!data_root.empty()) {
            data_root=std::filesystem::absolute(data_root).lexically_normal();
            std::filesystem::create_directories(data_root/"cache");
            set_process_environment("GDL_DATA_ROOT",data_root);
            if(!castle_background)session_log=std::make_unique<SessionLog>(data_root);
        }
        auto settings_root=data_root;
#ifndef _WIN32
        if(play&&settings_root.empty()){
            settings_root=gdl::user_data_path();
            if(!settings_root.empty()){
                std::filesystem::create_directories(settings_root);
                session_log=std::make_unique<SessionLog>(settings_root);
            }
        }
#endif
        std::string settings_path=(settings_root/"gdl_settings.ini").string();
        for(int i=1;i<argc;i++)if(std::string(argv[i])=="--settings") {if(i+1>=argc)throw std::runtime_error("missing settings path");settings_path=argv[++i];settings_given=true;}
        if(settings_root.empty()&&play&&!settings_given&&!std::filesystem::exists(settings_path)) {
            // Started from another folder (for example a double click on the
            // executable): keep the settings file beside the roms folder.
            const auto &anchor=!found_disk.empty()?found_disk:found_zip;
            if(!anchor.empty())settings_path=(anchor.parent_path().parent_path()/"gdl_settings.ini").string();
        }
#ifdef GDL_HAS_SDL
        error_box=play&&!std::getenv("RECOMPLAUNCHER");
#endif
        // Scripted runs point the program at a private settings file without
        // changing its command line (which would leave play mode).
        if(!settings_given)if(const char *override_path=std::getenv("GDL_SETTINGS_FILE"))if(*override_path)settings_path=override_path;
        const bool settings_file_missing=!std::filesystem::exists(std::filesystem::u8path(settings_path));
        gdl::PcSettings settings;
        try{settings=gdl::PcSettings::load(settings_path);}
        catch(const std::exception &refused) {
            // The player's own file: one bad value (a hand edit, another build's file, a file damaged by a power cut) must not
            // stop the game from starting. The good lines are used, the original is kept beside it, and the next save in
            // the options writes a clean file. Tools given a settings file still refuse it.
            if(!play)throw;
            std::vector<std::string> skipped;
            settings=gdl::PcSettings::load_repaired(settings_path,skipped);   // throws when the file cannot be read at all
            const auto file=std::filesystem::u8path(settings_path);auto kept=file;kept+=".rejected";
            std::error_code ec;std::filesystem::copy_file(file,kept,std::filesystem::copy_options::overwrite_existing,ec);
            std::cout<<"Settings: "<<refused.what()<<". "<<skipped.size()<<" line(s) left out, the other settings are used"
                     <<(ec?std::string():"; the original file is kept as "+settings_path+".rejected")<<std::endl;
            for(size_t n=0;n<skipped.size()&&n<20;++n)std::cout<<"Settings: skipped "<<skipped[n]<<std::endl;
        }
        phase("settings_loaded");
        // Options extras: the first-start quality detection runs only when no enhancement choice was ever saved: no settings
        // file yet, or one that says quality_source=default (a file written before that key existed is the player's choice).
        const bool quality_never_chosen=[&]{
            std::error_code ec;
            if(!std::filesystem::exists(std::filesystem::u8path(settings_path),ec))return true;
            std::ifstream in(std::filesystem::u8path(settings_path),std::ios::binary);std::string line;
            while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line=="quality_source=default")return true;}
            return false;
        }();
        const bool early_headless=[&]{
            for(int i=1;i<argc;++i){
                const std::string a=argv[i];
                if(a=="--headless"||a=="--settings-menu"||a=="--menu-save-test"||a=="--menu-render-test"||a=="--generate-option-previews")return true;
            }
            return false;
        }();
        if(play&&!early_headless&&(settings_file_missing||quality_never_chosen)) {
            std::string adapter_name;
            uint32_t vendor_id=0,device_id=0;
            uint64_t vram_mb=0,shared_mb=0;
            bool is_uma=false,is_software=false,dxr_supported=false;
#ifdef _WIN32
            constexpr bool gpu_pipeline=true;
#ifndef _MSC_VER
            if(gdl::gpu::query_hardware_info_raw)
                gdl::gpu::query_hardware_info_raw(adapter_name,vendor_id,device_id,vram_mb,shared_mb,is_uma,is_software,dxr_supported);
#else
            gdl::gpu::query_hardware_info_raw(adapter_name,vendor_id,device_id,vram_mb,shared_mb,is_uma,is_software,dxr_supported);
#endif
#else
            constexpr bool gpu_pipeline=false;
#endif
            const gdl::FormFactor ff=gdl::detect_form_factor(vendor_id,device_id,adapter_name);
            const gdl::GpuTier tier=gdl::classify_gpu_tier(vendor_id,device_id,adapter_name,vram_mb,is_uma,is_software,dxr_supported);
            const bool has_dlss=gpu_pipeline&&vendor_id==0x10DEu&&dxr_supported;
            const bool has_fsr=gpu_pipeline;
            const bool has_xess=gpu_pipeline&&vendor_id==0x8086u;
            if(ff==gdl::FormFactor::SteamDeck) {
                gdl::apply_smart_base_defaults(settings,ff,tier,1280,800,60,gpu_pipeline,false,has_fsr,false);
                settings.glyph_style="auto";
                // Skip the 20s first-run attract benchmark on Steam Deck: boot straight into tuned locked-FPS play.
                settings.quality_source="detected";
                std::cout<<"Hardware profile: Steam Deck detected ("<<(adapter_name.empty()?"APU":adapter_name)
                         <<"); tuned preset applied, skipping first-run quality benchmark"<<std::endl;
            } else if(settings_file_missing) {
                int display_w=settings.width,display_h=settings.height,display_hz=60;
                primary_display_mode(display_w,display_h,display_hz);
                gdl::apply_smart_base_defaults(settings,ff,tier,display_w,display_h,display_hz,gpu_pipeline,has_dlss,has_fsr,has_xess);
                std::cout<<"Hardware profile: "<<gdl::form_factor_name(ff)<<" / "<<gdl::gpu_tier_name(tier)<<" GPU tier ("
                         <<(adapter_name.empty()?"default":adapter_name)<<"), display "<<display_w<<"x"<<display_h<<" at "<<display_hz
                         <<" Hz; smart base defaults applied"<<std::endl;
            }
        }
        const gdl::PcSettings file_settings=settings; // what the user's file holds, before command-line overrides
        g_fast_loading_pref.store(settings.fast_loading,std::memory_order_relaxed);
        std::string save_dir,menu_save_test,mod_pack;bool no_saves=false;PlaySaves play_saves;
        std::string elf="extract/gauntdl_game_complete.elf",disk=found_disk.empty()?std::string("roms/gauntdl.img"):found_disk.string(),snapshot,disk_info,save_settings,ram_image,cpu_state,nile_state,uart_state,disk_overlay;
        gdl::RunOptions options;uint32_t entry_override=0;bool override_entry=false,window=false,settings_menu=false;
        bool steps_given=false,dcs_given=false,input_without_focus=false,headless=false,title_screen=false,autodetect_quality=false,generate_previews=false;
        // First-run import (runtime/import, docs/pc_front_end.md "First-run import").
        std::string data_dir,import_roms,import_disk,virtual_pad_styles;bool import_copy=false,import_screen=false,disk_given=false,rom_zip_given=false;std::string ui_capture;unsigned menu_render_frames=0;std::string virtual_pad_script,live_input_audit;
        bool implicit_play=play;
        for(int i=1;i<argc;i++)if(diagnostic(argv[i]))implicit_play=false;
        if(play){window=true;options.instruction_budget=UINT64_MAX;options.dispatch_guest_exceptions=true;}
        std::string rtc_seed="2000-01-01T00:00:00",rtc_state,nvram_image,save_nvram;
        bool rtc_given=false;
        std::string pic_serial,pic_nvram,save_pic_nvram;
        std::string dcs_rom,audio_capture;uint64_t audio_capture_frames=1000000;
        bool native_boot=false,elf_from_disk=false,elf_given=false,prepare=false,mode_given=false;std::string rom_zip;
        uint64_t stop_pc_after_cycle=0; // --stop-before-pc-after-cycle: arm the breakpoint only from this CPU cycle count
        std::string dsp_profile;uint64_t dsp_profile_start=0;
        std::string frame_capture,frame_gallery,input_replay,input_replay_audit;
        for(int i=1;i<argc;i++) {
            std::string arg=argv[i];
            auto value=[&]()->std::string {if(i+1>=argc)throw std::runtime_error("missing value for "+arg);return argv[++i];};
            if(arg=="--help"||arg=="-h"){help();return 0;}
            else if(arg=="--elf"){elf=value();elf_given=true;}
            else if(arg=="--data")value();
            else if(arg.rfind("--data=",0)==0){}
            else if(arg=="--prepare")prepare=true;
            else if(arg=="--native-boot")native_boot=true;
            else if(arg=="--elf-from-disk")elf_from_disk=true;
            else if(arg=="--rom-zip"){rom_zip=value();rom_zip_given=true;}
            else if(arg.rfind("--rom-zip=",0)==0){rom_zip=arg.substr(10);rom_zip_given=true;}
            else if(arg=="--mod-pack")mod_pack=value();
            else if(arg=="--data-dir")data_dir=value();
            else if(arg=="--import-roms")import_roms=value();
            else if(arg=="--import-disk")import_disk=value();
            else if(arg=="--import-copy")import_copy=true;
            else if(arg=="--import-screen")import_screen=true;
            else if(arg=="--virtual-pads")virtual_pad_styles=value();
            else if(arg=="--input-replay")input_replay=value();
            else if(arg=="--input-replay-audit")input_replay_audit=value();
            else if(arg=="--ram-image")ram_image=value();
            else if(arg=="--cpu-state")cpu_state=value();
            else if(arg=="--nile-state")nile_state=value();
            else if(arg=="--uart-state")uart_state=value();
            else if(arg=="--entry"){uint64_t v=number(value());if(v>UINT32_MAX)throw std::runtime_error("entry exceeds 32-bit address space");entry_override=(uint32_t)v;override_entry=true;}
            else if(arg=="--steps"){options.instruction_budget=number(value());steps_given=true;}
            else if(arg=="--play"){}
            else if(arg=="--input-without-focus")input_without_focus=true;
            else if(arg=="--virtual-pad-script")virtual_pad_script=value();
            else if(arg=="--live-input-audit")live_input_audit=value();
            else if(arg=="--trace")options.trace_path=value();
            else if(arg=="--trace-events"){options.trace_path=value();options.trace_instructions=false;}
            else if(arg=="--trace-registers")options.trace_registers=true;
            else if(arg=="--snapshot")snapshot=value();
            else if(arg=="--stop-before-pc"){auto v=number(value());if(v>UINT32_MAX||(v&3))throw std::runtime_error("breakpoint requires an aligned 32-bit PC");options.stop_before_pc=v;}
            else if(arg=="--stop-before-pc-after-cycle")stop_pc_after_cycle=number(value());
            else if(arg=="--diagnostic-clock")options.diagnostic_clock=true;
            else if(arg=="--mame-interpreter-costs")options.mame_interpreter_costs=true;
            else if(arg=="--mame-drc-hotspots")options.mame_drc_hotspots=true;
            else if(arg=="--no-idle-fast-forward")options.idle_fast_forward=false;
            else if(arg=="--no-idle-loop-runner")options.idle_loop_runner=false;
            else if(arg=="--eager-cpu-clock")options.defer_cp0_clock=false;
            else if(arg=="--eager-bus-clock")options.defer_bus_clock=false;
            else if(arg=="--no-native-arithmetic-prefixes")options.native_arithmetic_prefixes=false;
            else if(arg=="--no-quiet-instruction-hooks")options.quiet_instruction_hooks=false;
            else if(arg=="--cycle-budget")options.cycle_budget=number(value());
            else if(arg=="--dispatch-exceptions")options.dispatch_guest_exceptions=true;
            else if(arg=="--disk-info")disk_info=value();
            else if(arg=="--disk"){disk=value();disk_given=true;}
            else if(arg.rfind("--disk=",0)==0){disk=arg.substr(7);disk_given=true;}
            else if(arg=="--disk-overlay")disk_overlay=value();
            else if(arg=="--dcs-rom"){dcs_rom=value();dcs_given=true;}
            else if(arg=="--dsp-profile")dsp_profile=value();
            else if(arg=="--dsp-profile-start-cycle")dsp_profile_start=number(value());
            else if(arg=="--audio-capture")audio_capture=value();
            else if(arg=="--audio-capture-frames")audio_capture_frames=number(value());
            else if(arg=="--frame-capture")frame_capture=value();
            else if(arg=="--frame-gallery")frame_gallery=value();
            else if(arg=="--rtc"){rtc_seed=value();rtc_given=true;}
            else if(arg=="--rtc-state")rtc_state=value();
            else if(arg=="--nvram-image")nvram_image=value();
            else if(arg=="--save-nvram")save_nvram=value();
            else if(arg=="--pic-serial-image")pic_serial=value();
            else if(arg=="--pic-nvram-image")pic_nvram=value();
            else if(arg=="--save-pic-nvram")save_pic_nvram=value();
            else if(arg=="--save-dir")save_dir=value();
            else if(arg=="--no-saves")no_saves=true;
            else if(arg=="--menu-save-test")menu_save_test=value();
            else if(arg=="--menu-render-test")menu_render_frames=bounded(value(),100000);
            else if(arg=="--headless")headless=true;
            else if(arg=="--autodetect-quality")autodetect_quality=true;
            else if(arg=="--generate-option-previews")generate_previews=true;
            else if(arg=="--title-screen")title_screen=true;
            else if(arg=="--ui-capture")ui_capture=value();
            else if(arg=="--settings")value();
            else if(arg=="--save-settings")save_settings=value();
            else if(arg=="--window")window=true;
            else if(arg=="--settings-menu"){settings_menu=true;window=true;}
            else if(arg=="--width")settings.width=(int)bounded(value(),16384);
            else if(arg=="--height")settings.height=(int)bounded(value(),16384);
            else if(arg=="--mode"){settings.window_mode=value();mode_given=true;}
            else if(arg=="--aspect")settings.aspect_mode=value();
            else if(arg=="--joysticks")settings.joystick_mode=value();
            else if(arg=="--vsync"){auto v=value();if(v!="0"&&v!="1")throw std::runtime_error("vsync must be 0 or 1");settings.vsync=v=="1";}
            else if(arg=="--render-cap")settings.render_cap=bounded(value(),1000);
            else if(arg=="--aa")settings.anti_aliasing=value();
            else if(arg=="--filter")settings.scaling_filter=value();
            else if(arg=="--anisotropy")settings.anisotropy=bounded(value(),16);
            else if(arg=="--renderer-workers")settings.render_workers=bounded(value(),8);
            else if(arg=="--refresh-hz")settings.fullscreen_refresh=bounded(value(),1000);
            else if(arg=="--integer-scale"||arg=="--fps-overlay"||arg=="--pause-unfocused"){
                const auto v=value();if(v!="0"&&v!="1")throw std::runtime_error(arg+" must be 0 or 1");
                if(arg=="--integer-scale")settings.integer_scaling=v=="1";
                else if(arg=="--fps-overlay")settings.show_performance=v=="1";
                else settings.pause_unfocused=v=="1";
            }
            else if(arg=="--gamma"||arg=="--sharpness"||arg=="--scanlines"){
                const auto v=value();size_t used=0;const float f=std::stof(v,&used);if(used!=v.size())throw std::runtime_error("invalid "+arg);
                if(arg=="--gamma")settings.gamma=f;else if(arg=="--sharpness")settings.sharpness=f;else settings.scanline_strength=f;
            }
            else if(arg=="--set"){
                // Any key of the settings file, for this run: --set renderer=gpu_fast
                const auto text=value();const auto eq=text.find('=');
                if(eq==std::string::npos)throw std::runtime_error("--set needs KEY=VALUE");
                settings.set(text.substr(0,eq),text.substr(eq+1));
            }
            else if(arg=="--preset")gdl::apply_preset(settings,value());
            else if(arg=="--list-settings"){std::cout<<gdl::setting_catalog_markdown();return 0;}
            else if(arg=="--volume"){auto v=value();size_t n=0;settings.volume=std::stof(v,&n);if(n!=v.size())throw std::runtime_error("invalid volume");}
            else throw std::runtime_error("unknown option: "+arg);
        }
        if(prepare) {
            if(data_dir.empty()&&data_root.empty())throw std::runtime_error("--prepare needs --data or --data-dir");
            if(disk_given)import_disk=disk;
            if(rom_zip_given)import_roms=rom_zip;
            import_copy=true;
        }
        if(const char *mode=std::getenv("RECOMPLAUNCHER_MODE");mode&&std::string(mode)=="bigpicture"&&!mode_given)
            settings.window_mode="borderless";
        if(settings.glyph_style=="auto")if(const char *pad=std::getenv("RECOMPLAUNCHER_PAD");pad&&*pad)
            if(std::string(pad)=="xbox"||std::string(pad)=="playstation")settings.glyph_style=pad;
        // A preset only names the options it set. Once one of them differs (edited
        // in the file or on the command line) the options are the player's own.
        if(settings.preset!="custom"&&!gdl::preset_matches(settings,settings.preset))settings.preset="custom";
        settings.validate();
        if(mod_pack.empty())if(const char *configured=std::getenv("GDL_MOD_PACK"))if(*configured)mod_pack=configured;
        if(!mod_pack.empty()){
            if(!gdl_native_renderer_load_data_pack(mod_pack.c_str()))
                throw std::runtime_error("cannot load mod pack "+mod_pack+": "+gdl_native_renderer_error());
            std::cout<<"Mod pack: "<<std::filesystem::absolute(mod_pack).string()<<"\n";
        }
        if(stop_pc_after_cycle&&options.stop_before_pc==UINT64_MAX)throw std::runtime_error("--stop-before-pc-after-cycle needs --stop-before-pc");
        if(!input_replay_audit.empty()&&input_replay.empty())throw std::runtime_error("input replay audit requires --input-replay");
        if(settings_menu&&!input_replay.empty())throw std::runtime_error("input replay requires game execution");
        if(options.mame_drc_hotspots&&(!options.mame_interpreter_costs||options.diagnostic_clock))
            throw std::runtime_error("--mame-drc-hotspots requires --mame-interpreter-costs and cannot use --diagnostic-clock");
        (void)steps_given;
        // A play session's calendar: the PC's local date and time (the board's calendar chip and the game cover
        // 2000-2099; otherwise `fallback`).
        const auto local_rtc_seed=[](const std::string &fallback){
            const std::time_t now=std::time(nullptr);std::tm local{};
#ifdef _WIN32
            localtime_s(&local,&now);
#else
            localtime_r(&now,&local);
#endif
            if(local.tm_year+1900<2000||local.tm_year+1900>2099)return fallback;
            char text[32];std::strftime(text,sizeof(text),"%Y-%m-%dT%H:%M:%S",&local);return std::string(text);
        };
        // The castle checkpoint's launch profile (castle_boot_cache.h): settings that change the booted state.
        // Not the day (2026-12-02): every first start of a day booted the whole arcade start-up (~8 s). The date
        // only seeds the run like the time of day does (checkpoints of one day at two times differ as much as two
        // days), the game reads it live from the RTC (set to now on restore) and only shows it on operator
        // screens; no calendar-driven gameplay exists in the program (src/os/timekeeper_db620.c,
        // src/libc/calendar_guest.c). "v2" keeps checkpoints made with the dated key from being matched.
        const auto castle_profile=[&](const std::string &seed){(void)seed;return settings.joystick_mode+"|"+std::to_string(settings.arcade_anisotropy())+"|v2";};
#ifdef GDL_HAVE_IMPORT
        const std::filesystem::path data_folder=!data_dir.empty()?gdl::import::text_path(data_dir):
            !data_root.empty()?data_root/"game":gdl::import::default_data_folder();
        if(prepare||!import_roms.empty()||!import_disk.empty()) {
            const bool launcher=std::getenv("RECOMPLAUNCHER")&&*std::getenv("RECOMPLAUNCHER");
            if(prepare) {
                gdl::import::GameData existing;
                auto same_source=[](const std::string &given,const std::string &stored){
                    if(given.empty()||stored.empty())return false;
                    std::error_code ec;
                    const auto abs=std::filesystem::absolute(gdl::import::text_path(given),ec);
                    return !ec&&gdl::import::path_text(abs)==stored;
                };
                if(gdl::import::load(data_folder,existing)&&
                   (!disk_given||same_source(disk,existing.source_disk))&&
                   (!rom_zip_given||same_source(rom_zip,existing.source_roms))) {
                    if(launcher)std::cout<<"progress 1 Already built\n"<<std::flush;
                    else std::cout<<"Import: already built in "<<gdl::import::path_text(data_folder)<<"\n"<<std::flush;
                    return 0;
                }
                if(!disk_given||!rom_zip_given) {
                    const std::string msg=!disk_given&&!rom_zip_given
                        ?"--prepare needs --disk and --rom-zip (no existing verified import was found in the data folder)"
                        :(!disk_given?"--prepare needs --disk (gauntdl.chd or gauntdl.img)":"--prepare needs --rom-zip (gauntdl.zip)");
                    if(launcher){
                        if(!disk_given&&rom_zip_given)std::cout<<"wrong-input disk "<<msg<<"\n";
                        else if(disk_given&&!rom_zip_given)std::cout<<"wrong-input rom-set "<<msg<<"\n";
                    }
                    std::cout<<"Import: REJECTED\n"<<msg<<"\n"<<std::flush;
                    return 3;
                }
            }
            // Command-line import: the same checks and store as the first-run screen, with progress on the console.
            if(import_roms.empty()||import_disk.empty())throw std::runtime_error("--import-roms and --import-disk go together");
            gdl::import::Progress progress;gdl::import::Options o;o.copy_raw=import_copy;
            std::atomic<bool> finished{false};
            if(launcher)std::cout<<"progress 0 Checking the arcade disk and ROM set\n"<<std::flush;
            std::thread reporter([&]{
                int last_stage=-1;int last_percent=-1;
                while(!finished.load()){
                    const int stage=progress.stage.load();const uint64_t total=progress.total.load(),done=progress.done.load();
                    const int percent=total?int(done*100/total):-1;
                    if(stage!=last_stage||percent/10!=last_percent/10){
                        const auto label=progress.message();
                        if(launcher)std::cout<<"progress "<<std::fixed<<std::setprecision(3)<<prepare_progress(gdl::import::Stage(stage),done,total)
                                             <<" "<<gdl::import::stage_text(gdl::import::Stage(stage))<<(label.empty()?std::string():": "+label)<<"\n"<<std::flush;
                        // Whole tens: the parallel CHD decode moves several percent between two samples.
                        else std::cout<<"Import: "<<gdl::import::stage_text(gdl::import::Stage(stage))<<" "<<label<<(percent>=0?" "+std::to_string(percent/10*10)+"%":std::string())<<"\n"<<std::flush;
                        last_stage=stage;last_percent=percent;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            });
            // Any exit from here (also a non-std exception) stops and joins the reporter before it is destroyed.
            struct ReporterGuard{std::atomic<bool> &done;std::thread &thread;~ReporterGuard(){done=true;if(thread.joinable())thread.join();}} reporter_guard{finished,reporter};
            int code=0;
            try{
                const auto d=gdl::import::import_game_data(data_folder,gdl::import::text_path(import_roms),gdl::import::text_path(import_disk),progress,o);
                finished=true;reporter.join();
                std::cout<<"Import: done. Disk image "<<gdl::import::path_text(d.disk_image)<<" ("<<d.disk_source<<"), ROM set "<<gdl::import::path_text(d.rom_zip)<<", program "<<gdl::import::path_text(d.executable)<<"\n";
                // RecompLauncher prepare: start booting once unseen to the castle in the background, so the
                // first start restores the castle checkpoint (or waits for that preparer, castle_pending_wait)
                // instead of running the arcade start-up itself. Never fatal: without it the first start boots.
                if(prepare&&!data_root.empty()&&!std::getenv("GDL_NO_CASTLE_REFRESH")) {
                    unsigned long child=0;
                    const int r=gdl::castle_refresh_spawn({"--data",gdl::import::path_text(data_root)},false,0,&child);
                    if(r==0&&child)try{
                        // Marked now, with the child's key, so a start that follows at once waits for it.
                        std::filesystem::create_directories(data_root/"saves");
                        gdl::CastleBootCache next;
                        next.configure(data_root/"saves",executable_path((argc?argv[0]:nullptr)),d.disk_image,d.rom_zip,castle_profile(local_rtc_seed("2000-01-01T00:00:00")));
                        gdl::castle_pending_mark(next.file,next.key,child);
                    }catch(const std::exception &e){std::cerr<<"Castle checkpoint mark skipped: "<<e.what()<<"\n";}
                    std::cout<<"Import: "<<(r==0?"preparing the first start's castle checkpoint in the background":"castle checkpoint not prepared (the first start boots normally)")<<"\n";
                }
                if(launcher)std::cout<<"progress 1 Ready\n"<<std::flush;
            }catch(const std::exception &error){
                finished=true;if(reporter.joinable())reporter.join(); // already joined when the failure came after the import
                if(launcher||prepare){
                    std::string reason=error.what();
                    for(char &c:reason)if(c=='\r'||c=='\n')c=' ';
                    const auto fs=gdl::import::Stage(progress.failed_stage.load());
                    const bool env_error=reason.find("Not enough free space")!=std::string::npos||
                                         reason.find("Cannot create ")!=std::string::npos||
                                         reason.find("Cannot replace ")!=std::string::npos||
                                         reason.find("cannot write ")!=std::string::npos||
                                         reason.find("cancelled")!=std::string::npos;
                    if(!env_error){
                        if(fs==gdl::import::Stage::CheckingRoms)std::cout<<"wrong-input rom-set "<<reason<<"\n";
                        else if(fs==gdl::import::Stage::CheckingDisk||fs==gdl::import::Stage::Decompressing||
                                fs==gdl::import::Stage::Hashing||fs==gdl::import::Stage::Copying||
                                fs==gdl::import::Stage::Extracting)std::cout<<"wrong-input disk "<<reason<<"\n";
                    }
                }
                std::cout<<"Import: REJECTED\n"<<error.what()<<"\n"<<std::flush;code=3;
            }
            return code;
        }
        // Play: the files a first-run import brought in, unless --disk / --rom-zip say otherwise. A player's
        // session prefers the store over a roms folder; scripted runs use it only with --data-dir.
        bool need_import=false;
        if(play&&!settings_menu&&disk_info.empty()&&save_settings.empty()&&!disk_given&&!rom_zip_given&&!dcs_given) {
            gdl::import::GameData imported;std::string why;
            const bool use_store=implicit_play||!data_root.empty()||!data_dir.empty()||import_screen;
            if(use_store&&!import_screen&&gdl::import::load(data_folder,imported,&why)) {
                disk=gdl::import::path_text(imported.disk_image);rom_zip=gdl::import::path_text(imported.rom_zip);
                std::cout<<"Game files: imported "<<imported.imported_at<<" ("<<imported.disk_source<<") in "<<gdl::import::path_text(data_folder)<<"\n";
            }else if(import_screen||(use_store&&(implicit_play||found_disk.empty()||found_zip.empty()))) {
                if(!import_screen)std::cout<<"Game files: "<<(why.empty()?"none":why)<<"; the first-run import screen opens\n";
                need_import=window;
            }
        }
#endif
        if(play&&!settings_menu&&disk_info.empty()&&save_settings.empty()) {
            // A normal session: the clock profile every validated run uses, the
            // program from the disk image, the sound ROM from the ROM archive and
            // the built-in boot ROM hand-off. Explicit options still win.
            if(!options.diagnostic_clock)options.mame_interpreter_costs=true;
            const bool capture_start=!ram_image.empty()||!cpu_state.empty()||!nile_state.empty()||!uart_state.empty();
            if(!capture_start)native_boot=true;
            if(!elf_given)elf_from_disk=true;
            if(!dcs_given&&rom_zip.empty())rom_zip=found_zip.empty()?std::string("roms/gauntdl.zip"):found_zip.string();
        } else if(settings_menu||!disk_info.empty()||!save_settings.empty())play=false;
        // Saves. An explicit folder always works; the per-user default applies
        // only to a session the player started (no diagnostic option), so
        // scripted runs never touch the player's saves by accident.
        // Clock: a play session shows the PC's local date and time, like a cabinet
        // whose clock was set. Diagnostic runs keep the fixed 2000-01-01 seed so
        // replays stay deterministic; --rtc always wins.
        if(play&&!settings_menu&&!rtc_given&&rtc_state.empty())rtc_seed=local_rtc_seed(rtc_seed);
        // Diagnostic (checkpoint key audits): GDL_TEST_LOCAL_RTC=YYYY-MM-DDTHH:MM:SS stands in for the local clock.
        if(const char *t=std::getenv("GDL_TEST_LOCAL_RTC");t&&*t&&!rtc_given&&rtc_state.empty())rtc_seed=t;
        const bool prepare_castle=std::getenv("GDL_PREPARE_CASTLE_CACHE")!=nullptr;
        // An unseen background preparer (castle, fly-over and demo checkpoints) never outlives this limit.
        if(prepare_castle||std::getenv("GDL_ATTRACT_DEMO_PREPARE"))arm_exit_deadline(10*60*1000,1,"the background checkpoint preparer");
        if(no_saves&&!save_dir.empty())throw std::runtime_error("--no-saves and --save-dir are alternatives");
        const bool explicit_persistence=!disk_overlay.empty()||!nvram_image.empty()||!save_nvram.empty()||!pic_nvram.empty()||!save_pic_nvram.empty();
        if(!save_dir.empty()&&explicit_persistence)throw std::runtime_error("--save-dir replaces --disk-overlay, --nvram-image, --save-nvram, --pic-nvram-image and --save-pic-nvram");
        if(save_dir.empty()&&!no_saves&&!explicit_persistence&&play&&implicit_play&&!settings_menu) {
            save_dir=gdl::env_path("GDL_SAVE_DIR").string();
            if(save_dir.empty()&&!data_root.empty())save_dir=(data_root/"saves").string();
            if(save_dir.empty())if(auto folder=gdl::user_data_path();!folder.empty())save_dir=(folder/"saves").string();
            if(save_dir.empty()){const auto &anchor=!found_disk.empty()?found_disk:found_zip;if(!anchor.empty())save_dir=(anchor.parent_path().parent_path()/"saves").string();}
        }
        if(!save_dir.empty()) {
            std::error_code ec;std::filesystem::create_directories(save_dir,ec);
            if(ec)throw std::runtime_error("cannot create the save folder "+save_dir+": "+ec.message());
            const auto root=std::filesystem::path(save_dir);
            if(std::filesystem::is_regular_file(root/"reset_on_next_start")) {
                if(prepare_castle)return 0;
                const auto backup=gdl::save_backups::reset(root);
                std::cout<<"Saves reset (Data page): the previous files are in "<<backup.string()<<"\n";
            }
            if(!prepare_castle)gdl::console::heroes_open((root/"heroes.txt").string());
            if(!prepare_castle) {
                // The save's heroes (docs/save_game.md). Game saves without a profile are from before named heroes:
                // New Game erases them without asking. A profile is written at once, so this is decided only once.
                g_saves_before_profile=gdl::profile::open(root)&&std::filesystem::is_regular_file(root/"disk.gdlovl",ec);
            }
            play_saves.cmos=(root/"timekeeper.bin").string();play_saves.pic=(root/"pic_nvram.bin").string();play_saves.overlay=(root/"disk.gdlovl").string();
            if(play&&!prepare_castle&&input_replay.empty()&&!std::getenv("GDL_AUTOPLAY"))play_saves.open_journal(root);
            disk_overlay=play_saves.overlay;save_nvram=play_saves.cmos;save_pic_nvram=play_saves.pic;
            if(std::filesystem::is_regular_file(play_saves.cmos,ec))nvram_image=play_saves.cmos;
            if(std::filesystem::is_regular_file(play_saves.pic,ec))pic_nvram=play_saves.pic;
            std::cout<<"Saves are kept in "<<save_dir<<"\n";
        }
        if(!menu_save_test.empty()&&!settings_menu)throw std::runtime_error("--menu-save-test needs --settings-menu");
        if(menu_render_frames&&!settings_menu)throw std::runtime_error("--menu-render-test needs --settings-menu");
        if(!menu_save_test.empty()&&menu_render_frames)throw std::runtime_error("--menu-save-test and --menu-render-test are alternatives");
        // The menu tests never need a screen.
        if(!menu_save_test.empty()||menu_render_frames)headless=true;
        if(headless)error_box=false;
        if((!virtual_pad_script.empty()||!live_input_audit.empty())&&!window)throw std::runtime_error("--virtual-pad-script and --live-input-audit need a window run");
        if(native_boot&&(!ram_image.empty()||!cpu_state.empty()||!nile_state.empty()||!uart_state.empty()))
            throw std::runtime_error("--native-boot replaces --ram-image, --cpu-state, --nile-state and --uart-state; do not combine them");
        if(elf_from_disk&&elf_given)throw std::runtime_error("--elf-from-disk and --elf are alternatives");
#ifdef _WIN32
        // The scene source reads textures from the same disk image (GDL_SCENE_DISK still wins).
        gdl::gpu::set_scene_disk_path(std::filesystem::absolute(disk).string().c_str());
#endif
        if(!rom_zip.empty()&&!dcs_rom.empty())throw std::runtime_error("--rom-zip and --dcs-rom are alternatives");
        if(elf_from_disk)elf.clear();
        const bool have_dcs_rom=!dcs_rom.empty()||!rom_zip.empty();
        if(!audio_capture.empty()&&(!have_dcs_rom||!audio_capture_frames))throw std::runtime_error("audio capture requires --dcs-rom or --rom-zip and a positive frame limit");
        if(!dsp_profile.empty()&&!have_dcs_rom)throw std::runtime_error("DSP profile requires --dcs-rom or --rom-zip");
        auto outputs=gdl::make_output_path_guard();
        outputs.add_input(elf,"original ELF");outputs.add_input(disk,"original disk image");outputs.add_input(disk_info,"inspected disk image");
        outputs.add_input(ram_image,"reference RAM");outputs.add_input(cpu_state,"reference CPU state");outputs.add_input(nile_state,"reference Nile state");
        outputs.add_input(rtc_state,"reference RTC state");
        outputs.add_input(uart_state,"reference UART state");
        outputs.add_input(settings_path,"settings",true);outputs.add_input(disk_overlay,"disk overlay",true);outputs.add_input(nvram_image,"CMOS",true);
        outputs.add_input(pic_serial,"PIC serial");outputs.add_input(pic_nvram,"PIC NVRAM",true);
        outputs.add_input(dcs_rom,"original DCS ROM");outputs.add_input(rom_zip,"original ROM archive");outputs.add_output(audio_capture,"audio capture");
        outputs.add_output(dsp_profile,"DSP profile");
        outputs.add_input(menu_save_test,"menu save test draft");
        outputs.add_input(virtual_pad_script,"virtual pad script");outputs.add_output(live_input_audit,"live input audit");
        outputs.add_input(input_replay,"input replay");outputs.add_output(input_replay_audit,"input replay audit");
        outputs.add_output(frame_capture,"frame capture");if(!frame_capture.empty())outputs.add_output(frame_capture+".json","frame metadata");
        outputs.add_output(options.trace_path,"trace");outputs.add_output(snapshot,"snapshot");outputs.add_output(save_settings,"settings");
        outputs.add_output(disk_overlay,"disk overlay");outputs.add_output(save_nvram,"CMOS");outputs.add_output(save_pic_nvram,"PIC NVRAM");
        if(window)outputs.add_output(settings_path,"settings");
        std::unique_ptr<gdl::FrameGallery> gallery;
        if(!frame_gallery.empty()) {
            gallery=std::make_unique<gdl::FrameGallery>();
            gallery->plan_outputs(frame_gallery,outputs);
        }
        outputs.validate();
        if(!dsp_profile.empty()&&std::filesystem::exists(dsp_profile))throw std::runtime_error("DSP profile output already exists");
        if(!input_replay_audit.empty()&&std::filesystem::exists(input_replay_audit))throw std::runtime_error("input replay audit output already exists");
        if(!save_settings.empty()){settings.save(save_settings,&outputs);std::cout<<"Saved PC settings: "<<save_settings<<"\n";return 0;}
        if(!disk_info.empty()) {
            gdl::FsysDisk info_disk{std::filesystem::path(disk_info)};
            std::cout<<"Atari fsys: "<<info_disk.image_size()<<" bytes, "<<info_disk.entries().size()<<" paths\n";
            for(const auto &e:info_disk.entries())if(e.path=="/CODE/vmunix"||e.path.find("VERSION")!=std::string::npos)
                std::cout<<e.path<<" "<<e.size<<" bytes\n";
            return 0;
        }
        // Play mode checks the user's files before a window opens, so a missing
        // or wrong file gives one clear message instead of a half-started game.
        // For window runs (where the window stays hidden until the first frame, or
        // until checks finish), file verification and boot-checkpoint preloading run
        // on a worker thread in parallel with SDL/Platform initialization below.
        std::vector<uint8_t> elf_file,verified_sound_rom,preloaded_boot_rom;
        std::string preloaded_boot_rom_error;
#ifndef GDL_HAVE_IMPORT
        const bool need_import=false;
#endif
        const bool skip_checkpoint=!settings.skip_boot||std::getenv("GDL_NO_FAST_BOOT");
        if(prepare_castle&&(need_import||(skip_checkpoint&&!prepare_graphics)))return 0;
        const bool async_boot_prep=
#ifdef GDL_HAS_SDL
            window&&play&&!settings_menu&&!need_import&&!generate_previews;
#else
            false;
#endif
        if(play&&!settings_menu&&!need_import&&!async_boot_prep) {
            if(elf_from_disk)elf_file=gdl::verify_and_read_game_executable(disk);
            if(!rom_zip.empty())gdl::verify_and_read_rom_set(rom_zip,verified_sound_rom,preloaded_boot_rom,preloaded_boot_rom_error);
        }
        if(!async_boot_prep)phase("game_files_verified");
#ifdef GDL_HAS_SDL
        {
            gdl::PcMenuHostInfo about;
            about.build=std::string("built ")+__DATE__+" "+__TIME__
#ifdef __clang_version__
                +", clang "+__clang_version__
#endif
                ;
            about.executable=executable_path(argc?argv[0]:nullptr).string();
            about.settings_file=std::filesystem::absolute(settings_path).string();
            about.save_folder=save_dir;
            // Achievements (docs/achievements.md): play sessions only; the bot, input replays and diagnostics never record.
            if(play&&!save_dir.empty()) {
                auto &ach=gdl::achievements::tracker();
                ach.load((std::filesystem::path(save_dir)/"achievements.ini").string(),"1.0");
                ach.set_name_source([](int slot){return gdl::profile::shown_name(slot);});   // Hall of Heroes battle records
                if(!input_replay.empty())ach.set_tracking(false,"an input replay is playing");
                else if(prepare_castle)ach.set_tracking(false,"the castle checkpoint is being prepared");
                else if(const char *bot=std::getenv("GDL_AUTOPLAY");bot&&*bot)ach.set_tracking(false,"the auto-player is running");
            }
            about.disk_image=disk;about.rom_archive=rom_zip.empty()&&!found_zip.empty()?found_zip.string():rom_zip;
            std::error_code ec;
            const auto disk_bytes=std::filesystem::file_size(disk,ec);
            about.disk_status=ec?"not found":!elf_file.empty()?"found; game program /CODE/vmunix verified (DL 2.52)":
                disk_bytes==3228696576ull?"found, 3,228,696,576 bytes (not opened by this window)":"found, but "+std::to_string(disk_bytes)+" bytes instead of 3,228,696,576";
            ec.clear();
            about.rom_status=about.rom_archive.empty()||!std::filesystem::is_regular_file(about.rom_archive,ec)?"not found":
                !verified_sound_rom.empty()?"found; sound ROM vegassio.bin verified":"found (not opened by this window)";
            const auto notices=locate(roots,"THIRD_PARTY_NOTICES.md");
            about.licences_file=notices.empty()?std::string():notices.string();
            about.renderer=settings.renderer;
            about.runtime_dlls=runtime_dll_names(executable_path(argc?argv[0]:nullptr));
#ifdef _WIN32
            about.scene_source_switchable=true;
            {const char *v=std::getenv("GDL_SCENE_SOURCE");about.scene_source_from_environment=v&&*v&&std::string(v)!="0";}
#endif
            about.game_session=!settings_menu;
            if(generate_previews)return run_option_preview_job(about);
            gdl::set_pc_menu_host_info(std::move(about));
        }
#ifdef _WIN32
        // DLSS, DLAA, DLSS Frame Generation and Reflex need NVIDIA Streamline started before the first
        // DXGI factory exists, so they can be chosen in the options without a restart: start it with every
        // window session when its files are beside the program (docs/pc_front_end.md, "Upscalers").
        // GDL_STREAMLINE=0 opts out; a GPU or driver without support reports it and falls back.
        bool streamline_always=false;
        if(window&&!settings_menu&&!headless&&gdl::gpu::install_device_provider_early) {
            const char *opt=std::getenv("GDL_STREAMLINE");std::error_code ec;
            streamline_always=!(opt&&std::string(opt)=="0")&&std::filesystem::is_regular_file(executable_path(argc?argv[0]:nullptr).parent_path()/"runtime_dlls"/"sl.interposer.dll",ec);
            if(streamline_always&&!std::getenv("GDL_STREAMLINE_ALWAYS"))_putenv_s("GDL_STREAMLINE_ALWAYS","1");
        }
#endif
        // Headless runs keep the renderer environment as given, except measurement runs with an offscreen presenter
        // (GDL_SCENE_OFFSCREEN, tools/perf/benchmark.py), which must render with the settings under test.
        // GDL_HEADLESS_PRESENTER (split-screen captures) is such a run too. Split screen from the start (GDL_SPLITSCREEN=1):
        // the scene renderer draws the panes, whatever the settings say (Platform::set_split_mode does this for the menu).
        if(!settings_menu&&window&&(!headless||std::getenv("GDL_SCENE_OFFSCREEN")||std::getenv("GDL_HEADLESS_PRESENTER"))) {
            gdl::PcSettings bridged=settings;
            if(const char *sp=std::getenv("GDL_SPLITSCREEN");sp&&*sp&&*sp!='0')bridged.scene_source=true;
            bridge_renderer_settings(bridged);
        }
#ifdef _WIN32
        if(streamline_always)gdl::gpu::install_device_provider_early(); // idempotent: the scene source may have done it
        // The D3D12 device is made on a worker while SDL starts and the window opens (the provider is final here).
        if(window&&!settings_menu&&!headless&&gdl::gpu::prewarm_shared_context&&!(std::getenv("GDL_PRESENTER")&&std::string(std::getenv("GDL_PRESENTER"))=="sdl"))
            gdl::gpu::prewarm_shared_context();
#endif
        apply_audio_boost(settings);
        const bool reveal_on_first_frame=window&&(!headless||player_headless)&&implicit_play&&native_boot&&settings.skip_boot&&!settings_menu&&!need_import&&input_replay.empty()&&!std::getenv("GDL_NO_FAST_BOOT");
        // Overlap game-file verification, single-pass ROM archive extraction, boot-checkpoint
        // lookup/decompression, and title-theme decoding with Platform/SDL initialization (~300 ms).
        struct BootPrepResult {
            std::vector<uint8_t> elf_file,sound_rom,boot_rom,checkpoint_bytes;
            std::string boot_rom_error;
            gdl::CastleBootCache castle_cache;
            std::vector<gdl::CastleBootCache> flyover_caches;
            std::filesystem::path flyover_done_file,flyover_last_file;
            bool castle_configured=false;
            int flyover_realm=-1;
            std::vector<uint8_t> stale_bytes;bool stale_looked_up=false;   // start_stale_castle ran in the worker
            std::exception_ptr error;
        };
        // No checkpoint for the current saves: the one this build made for the previous saves (shown meanwhile), with the
        // background preparer for the current ones running. Empty: this start boots itself. The player waits for that
        // preparer (Start is held), so it starts as soon as the miss is known, beside this process's own start-up.
        const auto start_stale_castle=[](gdl::CastleBootCache &cache) {
            std::vector<uint8_t> bytes;
            if(std::getenv("GDL_NO_STALE_BOOT")||std::getenv("GDL_NO_CASTLE_REFRESH")||std::getenv("GDL_NO_FAST_BOOT"))return bytes;
            bytes=cache.load_stale();
            if(bytes.empty())return bytes;
            if(!gdl::castle_pending_active(cache.file,cache.key)) {
                // Castle only: the saves changed since the last start, so this session is likely to change
                // them again, and fly-overs made now beside the player's session (20-35 s of background
                // emulation, ~120 MB written, 2026-12-17) would be thrown away by the next start. A start
                // whose saves are still the same makes them at the title (below).
                unsigned long child=0;
                if(gdl::castle_refresh_spawn({},false,0,&child,/*flyovers=*/false)==0&&child)gdl::castle_pending_mark(cache.file,cache.key,child);
                else bytes.clear();   // no preparer: this start boots itself
            }
            if(!bytes.empty())gdl::castle_pending_wait(cache.file,cache.key,1);   // the player waits for it: normal priority
            return bytes;
        };
        std::future<BootPrepResult> boot_prep;
        struct BootPrepGuard {
            std::future<BootPrepResult> &f;
            ~BootPrepGuard(){if(f.valid())f.wait();}
        } boot_prep_guard{boot_prep};
        if(async_boot_prep) {
            const bool preload_castle=reveal_on_first_frame&&play_saves.active()&&!explicit_persistence&&mod_pack.empty()&&
                !rtc_given&&rtc_state.empty()&&pic_serial.empty()&&!override_entry&&elf_from_disk&&!prepare_castle;
            const auto exe_path=executable_path(argc?argv[0]:nullptr);
            const auto profile=preload_castle?castle_profile(rtc_seed):std::string();
            boot_prep=std::async(std::launch::async,[elf_from_disk,disk,rom_zip,preload_castle,save_dir,exe_path,profile,start_stale_castle]{
                BootPrepResult r;
                try {
                    if(elf_from_disk)r.elf_file=gdl::verify_and_read_game_executable(disk);
                    if(!rom_zip.empty())gdl::verify_and_read_rom_set(rom_zip,r.sound_rom,r.boot_rom,r.boot_rom_error);
                } catch(...) {
                    r.error=std::current_exception();
                    return r;
                }
                if(preload_castle) {
                    try {
                        r.castle_cache.configure(save_dir,exe_path,disk,rom_zip,profile);
                        r.castle_configured=true;
                        for(int i=0;i<int(gdl::AttractDirector::kRealmCount);++i) {
                            auto c=r.castle_cache;c.file=std::filesystem::u8path(save_dir)/("flyover-boot-"+std::to_string(i)+".cache");
                            r.flyover_caches.push_back(std::move(c));
                        }
                        r.flyover_done_file=std::filesystem::u8path(save_dir)/"flyover-boot.done";
                        r.flyover_last_file=std::filesystem::u8path(save_dir)/"flyover-boot.last";
                        if(!std::getenv("GDL_NO_FLYOVER_BOOT")) {
                            std::vector<int> ready=gdl::flyover_ready(r.flyover_caches,r.castle_cache.key,r.flyover_done_file);
                            int last=-1;{std::ifstream in(r.flyover_last_file);in>>last;}
                            if(ready.size()>1)ready.erase(std::remove(ready.begin(),ready.end(),last),ready.end());
                            std::shuffle(ready.begin(),ready.end(),std::mt19937{std::random_device{}()^uint32_t(std::chrono::system_clock::now().time_since_epoch().count())});
                            for(const int i:ready) {
                                try {
                                    auto packed=r.flyover_caches[size_t(i)].load();
                                    if(packed.empty()){gdl::flyover_set_reopen(r.flyover_done_file);continue;}   // rejected by load()
                                    r.checkpoint_bytes=gdl::net::decompress_checkpoint(packed);r.flyover_realm=i;break;
                                } catch(const std::exception &e) {
                                    r.checkpoint_bytes.clear();r.flyover_caches[size_t(i)].discard(e.what());gdl::flyover_set_reopen(r.flyover_done_file);
                                }
                            }
                        }
                        if(r.checkpoint_bytes.empty())r.checkpoint_bytes=r.castle_cache.load();
                        if(r.checkpoint_bytes.empty()){r.stale_looked_up=true;r.stale_bytes=start_stale_castle(r.castle_cache);}
                    } catch(const std::exception &e){std::cerr<<"Castle cache unavailable: "<<e.what()<<'\n';r.castle_configured=false;r.checkpoint_bytes.clear();}
                }
                return r;
            });
        }
        // Title theme (runtime/title_theme.h): start reading/decoding early in parallel with Platform init.
        std::future<std::vector<int16_t>> title_theme;
        if(window&&!settings_menu&&!need_import&&(implicit_play||title_screen)&&native_boot&&input_replay.empty()&&!prepare_castle&&!std::getenv("GDL_NO_TITLE_THEME"))
            title_theme=std::async(std::launch::async,[disk]{
                std::vector<int16_t> theme;
                try{if(!gdl::title_theme_read(disk,theme))theme.clear();}
                catch(const std::exception &e){std::cerr<<"Title theme unavailable: "<<e.what()<<'\n';theme.clear();}
                return theme;
            });
        std::unique_ptr<gdl::Platform> platform;
        // "Apply & save" writes only what the user changed in the menu. The
        // session may run with command-line overrides (--width, --volume, ...);
        // those must not become the saved preference.
        struct MenuSaveState {gdl::PcSettings file,session;};
        auto menu_save=std::make_shared<MenuSaveState>(MenuSaveState{file_settings,settings});
        if(window&&headless) {
            // Headless: the window, renderer and audio device exist inside SDL
            // only. Same Platform, menu, input and save code as a window run;
            // nothing appears on the screen and no window takes focus. The
            // Direct3D 12 presenter needs a real window handle, so the SDL
            // software renderer draws the picture and the menu instead.
#ifdef __APPLE__
            // SDL's offscreen driver needs EGL. The dummy video driver provides
            // the software framebuffer on macOS without a GL context.
            SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER,"dummy",SDL_HINT_OVERRIDE);
#else
            SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER,"offscreen",SDL_HINT_OVERRIDE);
#endif
            // GDL_HEADLESS_AUDIO=real (tools/perf): the real audio device, so paced measurements see the device clock a player has
            // (the dummy driver consumes late, which the audio-queue rate control answers by slowing the game about 2%).
            if(const char *real=std::getenv("GDL_HEADLESS_AUDIO");!(real&&std::string_view(real)=="real"))
                SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER,"dummy",SDL_HINT_OVERRIDE);
            SDL_SetHintWithPriority(SDL_HINT_RENDER_DRIVER,"software",SDL_HINT_OVERRIDE);
#ifdef _WIN32
            // GDL_HEADLESS_PRESENTER=1 (diagnostic): keep the Direct3D 12 presenter on a never-shown native window (platform.cpp).
            if(!std::getenv("GDL_HEADLESS_PRESENTER")&&_putenv_s("GDL_PRESENTER","sdl"))throw std::runtime_error("cannot set GDL_PRESENTER");
#else
            setenv("GDL_PRESENTER","sdl",1);
#endif
        }
        // A headless run is a diagnostic: without an explicit --settings file it
        // must never write the player's settings file (no save callback; the menu
        // then reports that settings cannot be saved in this session).
        const bool may_save_settings=!prepare_graphics&&!(headless&&!settings_given);
        if(window)platform=std::make_unique<gdl::Platform>(settings,
            !may_save_settings?gdl::Platform::SaveSettings{}:gdl::Platform::SaveSettings([settings_path,outputs,menu_save](const gdl::PcSettings &next){
                const auto merged=gdl::merge_menu_changes(menu_save->file,menu_save->session,next);
                merged.save(settings_path,&outputs);
                menu_save->file=merged;menu_save->session=next;
            }),settings_menu,reveal_on_first_frame||prepare_graphics);
        // A castle / fly-over checkpoint preparer is never heard and its checkpoints are taken on the title and in the
        // attract, where the sound design map never arms its DCS filter (sound_engine.cpp: armed only in play), so the
        // guest state is the same with or without it: it does not decode the player's 858 MB map (1.4 s on every core,
        // 2026-12-17) beside the player's own start. An attract-demo preparer plays a recorded game and keeps it.
        if(platform&&prepare_castle)gdl::sound_engine_configure(std::string());
        phase("platform_created");
        BootPrepResult preloaded_boot;
        if(boot_prep.valid()) {
            preloaded_boot=boot_prep.get();
            if(preloaded_boot.error)std::rethrow_exception(preloaded_boot.error);
            elf_file=std::move(preloaded_boot.elf_file);
            verified_sound_rom=std::move(preloaded_boot.sound_rom);
            preloaded_boot_rom=std::move(preloaded_boot.boot_rom);
            preloaded_boot_rom_error=std::move(preloaded_boot.boot_rom_error);
            auto about=gdl::pc_menu_host_info();
            if(!elf_file.empty())about.disk_status="found; game program /CODE/vmunix verified (DL 2.52)";
            if(!verified_sound_rom.empty())about.rom_status="found; sound ROM vegassio.bin verified";
            gdl::set_pc_menu_host_info(std::move(about));
            phase("game_files_verified");
        }
        // A checkpoint hit can end the hidden run immediately. Finish the
        // player's shader cache before any of those early returns.
        if(prepare_graphics&&platform){
            platform->wait_for_scene_renderer();
            if(skip_checkpoint)return 0;
        }
        // A party's seat table (docs/save_game.md): every hero of the party at its player slot, on every PC alike.
        if(platform)platform->set_multiplayer_seat_sink([](const std::vector<uint8_t> &table){
            if(gdl::profile_play::apply_table(table))std::cout<<"Party: the heroes of every player slot are set"<<std::endl;});
#ifdef GDL_HAVE_IMPORT
        if(platform)platform->set_data_folder(gdl::import::path_text(data_folder));
        if(platform&&need_import) {
            auto screen=std::make_shared<gdl::ImportScreen>(gdl::ImportScreen::Mode::FirstRun,data_folder,platform->native_window());
            platform->show_screen(screen);
            std::cout<<"First-run import screen shown (data folder "<<gdl::import::path_text(data_folder)<<")\n";
            std::string last_capture;gdl::import::Stage last_stage=gdl::import::Stage(-1);
            auto capture=[&](const char *name){if(!ui_capture.empty())platform->request_capture((std::filesystem::path(ui_capture)/(std::string("ui_import_")+name+".ppm")).string());};
            const auto shown_at=std::chrono::steady_clock::now();bool captured_choose=false;
            while(platform->screen_active()&&platform->pump()) {
                const auto stage=screen->stage();
                if(!captured_choose&&std::chrono::steady_clock::now()-shown_at>std::chrono::milliseconds(800)){captured_choose=true;capture("choose");}
                if(stage!=last_stage){
                    last_stage=stage;
                    if(stage==gdl::import::Stage::Decompressing||stage==gdl::import::Stage::Hashing||stage==gdl::import::Stage::Copying)capture("progress");
                    if(stage==gdl::import::Stage::Failed)capture("error");
                    if(stage==gdl::import::Stage::Done)capture("done");
                }
                platform->present_idle();
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            platform->present_idle();
            if(!screen->done()||!screen->succeeded()){std::cout<<"First-run import: "<<(screen->exit_requested()?"exit chosen":"window closed")<<" without game files\n";return screen->exit_requested()?0:4;}
            disk=gdl::import::path_text(screen->result().disk_image);rom_zip=gdl::import::path_text(screen->result().rom_zip);
            // Create the player's file from what it held (or the defaults), never from this run's
            // command-line overrides (--width, --volume, --set, --preset ...). The menu's merge base
            // stays the file's contents.
            if(may_save_settings)menu_save->file.save(settings_path,&outputs);
            platform->apply_settings(settings);
            std::cout<<"First-run import: done; starting from "<<disk<<"\n";
            elf_file=gdl::verify_and_read_game_executable(disk);
            verified_sound_rom=gdl::verify_and_read_sound_rom(rom_zip);
#ifdef _WIN32
            gdl::gpu::set_scene_disk_path(std::filesystem::absolute(disk).string().c_str());
#endif
            auto about=gdl::pc_menu_host_info();about.disk_image=disk;about.rom_archive=rom_zip;
            about.disk_status="imported; game program /CODE/vmunix verified (DL 2.52)";about.rom_status="imported; sound ROM vegassio.bin verified";
            gdl::set_pc_menu_host_info(std::move(about));
        }
#endif
        // First-start quality detection (runtime/quality_detect.h): a player's plain game start with no saved enhancement
        // choice; never in headless, scripted, replay or diagnostic runs unless --autodetect-quality asks for it.
        if(platform&&!settings_menu&&play&&(autodetect_quality||(!headless&&implicit_play&&input_replay.empty()&&may_save_settings&&
                                                         quality_never_chosen&&settings.quality_source=="default")))platform->start_quality_autodetect();
        if(platform&&headless)std::cout<<"Headless: no visible window (SDL video driver "<<(SDL_GetCurrentVideoDriver()?SDL_GetCurrentVideoDriver():"?")
                                       <<", audio driver "<<(SDL_GetCurrentAudioDriver()?SDL_GetCurrentAudioDriver():"none")<<")\n";
        if(settings_menu) {
            if(!menu_save_test.empty()) {
                platform->menu_apply_and_save_for_test(gdl::PcSettings::load(menu_save_test));
                std::cout<<"Menu save test: Apply & save done\n";return 0;
            }
            if(menu_render_frames) {
                // Draw the open menu offscreen (ImGui through the SDL software
                // renderer), the way the settings window draws it.
                platform->open_settings();
                OperatorSwitches switches;unsigned drawn=0;
                // GDL_MENU_CAPTURE=FILE.ppm: the last drawn frame as a picture (headless page captures).
                const char *menu_capture=std::getenv("GDL_MENU_CAPTURE");
                for(;drawn<menu_render_frames&&platform->settings_open()&&platform->pump();++drawn) {
                    if(menu_capture&&*menu_capture&&drawn+1==menu_render_frames)platform->request_capture(menu_capture);
                    gdl::publish_operator_inputs(switches.read(*platform,false,true));
                    platform->present_idle();
                }
                const auto presentation=platform->presentation_diagnostics();
                std::cout<<"Menu render test: "<<drawn<<" frames drawn offscreen, presentations="<<presentation.presentations
                         <<", menu open="<<platform->settings_open()<<"\n";
                return drawn==menu_render_frames&&presentation.presentations>=menu_render_frames?0:1;
            }
            platform->open_settings();
            OperatorSwitches switches; // for the live input test only
            PreciseSleep ui_sleep;
            while(platform->settings_open()&&platform->pump()) {
                gdl::publish_operator_inputs(switches.read(*platform,platform->input_diagnostics().focused,true));
                const auto delay=platform->presentation_delay();
                if(delay==std::chrono::steady_clock::duration::zero())platform->present_idle();
                else ui_sleep.poll_wait(delay);
            }
            return 0;
        }
#else
        if(window)throw std::runtime_error("this build has no SDL backend; configure with GDL_ENABLE_SDL=ON");
#endif
        if(!window)bridge_renderer_settings(settings);
        gdl_hardware_reset();
        gdl::Machine machine;
        machine.output_paths=outputs;
        uint32_t entry=0;
        const bool skip_initial_native_boot=
#ifdef GDL_HAS_SDL
            !preloaded_boot.checkpoint_bytes.empty()&&native_boot&&elf_from_disk&&ram_image.empty()&&cpu_state.empty()&&uart_state.empty()&&nile_state.empty()&&!override_entry;
#else
            false;
#endif
        if(!skip_initial_native_boot) {
            if(elf_from_disk) {
                if(elf_file.empty())elf_file=gdl::read_game_executable_from_disk(disk);
                entry=gdl::load_elf_image(machine,elf_file,disk+":/CODE/vmunix");
                std::cout<<"Loaded game executable /CODE/vmunix ("<<elf_file.size()<<" bytes) from the disk image\n";
            } else {
                entry=machine.load_elf(elf);
                if(native_boot){std::ifstream in(elf,std::ios::binary);elf_file.assign(std::istreambuf_iterator<char>(in),{});}
            }
            if(native_boot) {
                gdl::native_boot_cpu_and_ram(machine,elf_file);entry=machine.ctx.pc;
                std::cout<<"Native boot: boot ROM hand-off RAM words and CPU registers built from source constants; no launch capture used\n";
            }
        }
        if(!ram_image.empty()){machine.load_ram_image(ram_image);std::cout<<"Imported reference RAM: "<<ram_image<<"\n";}
        if(!cpu_state.empty()){auto fields=machine.load_cpu_state(cpu_state);entry=machine.ctx.pc;std::cout<<"Imported "<<fields<<" CPU fields; omitted registers retain initial values, TLB/device state not included\n";}
        if(override_entry)entry=entry_override;
        machine.attach_disk(disk);
        if(!dcs_rom.empty()){machine.attach_dcs_rom(dcs_rom);std::cout<<"Attached original DCS2 ROM: "<<dcs_rom<<"; DSP starts from board reset, not a full captured device snapshot\n";}
        if(!rom_zip.empty()){gdl::attach_dcs_rom_bytes(machine,verified_sound_rom.empty()?gdl::read_zip_member(rom_zip,"vegassio.bin"):verified_sound_rom,rom_zip+":vegassio.bin");std::cout<<"Attached original DCS2 ROM vegassio.bin from "<<rom_zip<<"; DSP starts from board reset\n";}
        if(!rom_zip.empty()) {
            // The operator SELFTEST screen prints the EPROM version. Without the
            // image that read stops the game, so say clearly when it is missing.
            try{
                if(!preloaded_boot_rom.empty())std::cout<<gdl::attach_boot_rom_bytes(preloaded_boot_rom,rom_zip)<<"\n";
                else if(!preloaded_boot_rom_error.empty())throw std::runtime_error(preloaded_boot_rom_error);
                else std::cout<<gdl::attach_boot_rom_from_zip(rom_zip)<<"\n";
            }
            catch(const std::exception &error){std::cerr<<"WARNING: boot EPROM not attached; the operator test screen will stop the game: "<<error.what()<<"\n";}
        }
        if(!pic_serial.empty()){machine.load_pic_serial_image(pic_serial);std::cout<<"Imported PIC2 serial image: "<<pic_serial<<"\n";}
        if(!pic_nvram.empty()){machine.load_pic_nvram_image(pic_nvram);std::cout<<"Imported PIC2 NVRAM: "<<pic_nvram<<"\n";}
        machine.set_rtc(rtc_seed);std::cout<<"RTC/PIC date seed "<<rtc_seed<<(rtc_state.empty()?"; RTC subsecond phase is not imported\n":"; captured advancing RTC state follows\n");
        if(!nvram_image.empty()){machine.load_nvram_image(nvram_image);std::cout<<"Imported CMOS image: "<<nvram_image<<"\n";}
        if(!rtc_state.empty()){machine.load_rtc_state(rtc_state);std::cout<<"Imported captured M48T37 counters, SRAM/latches and fractional phase: "<<rtc_state<<"; other board devices remain separately initialized\n";}
        if(!disk_overlay.empty()&&std::filesystem::exists(disk_overlay)) {machine.load_disk_overlay(disk_overlay);std::cout<<"Loaded persistent disk overlay: "<<disk_overlay<<"\n";}
        if(play_saves.active()){
            play_saves.last_cmos=machine.nvram_file_bytes;play_saves.last_pic=machine.pic_nvram_file_bytes;
            if(!prepare_castle)backup_play_saves(std::filesystem::path(save_dir));
        }
        if(!uart_state.empty()){machine.load_uart_state(uart_state);std::cout<<"Imported captured idle NS16550 state: "<<uart_state<<"; active UART timer state is not part of this import\n";}
        if(!nile_state.empty()) {machine.load_nile_state(nile_state);std::cout<<"Imported partial Nile registers/timers/IRQs; remaining board state is not a full snapshot\n";}
        if(native_boot&&!skip_initial_native_boot) {gdl::native_boot_devices(machine);std::cout<<"Native boot: serial port and Nile registers, timers and pending watchdog interrupt set from source constants\n";}
        if(!gdl_hardware_set_render_options(settings.render_workers,settings.arcade_anisotropy()))throw std::runtime_error(gdl_hardware_last_error());
        std::unique_ptr<AudioRoute> audio;
        // Headless autoplay still drains DCS buffers without writing a PCM file.
        const char *autoplay_script=std::getenv("GDL_AUTOPLAY");
        bool have_audio_sink=!audio_capture.empty()||(!input_replay.empty()&&autoplay_script&&*autoplay_script);
#ifdef GDL_HAS_SDL
        have_audio_sink=have_audio_sink||bool(platform);
#endif
        if(have_dcs_rom&&have_audio_sink) {
            audio=std::make_unique<AudioRoute>(machine);
            if(!audio_capture.empty())audio->capture=std::make_unique<gdl::PcmCapture>(audio_capture,audio_capture_frames,&outputs);
#ifdef GDL_HAS_SDL
            audio->platform=platform.get();
            if(platform)gdl::set_host_music_loader([disk](const std::string &name){
                const auto bytes=gdl::FsysDisk::open_shared(disk)->read_file("/audio/streams/"+name);
                return gdl::music_track_samples(name,bytes.data(),bytes.size());
            });
            audio->fast_boot=platform&&settings.skip_boot&&native_boot&&input_replay.empty()&&!std::getenv("GDL_NO_FAST_BOOT");
#endif
            audio->install();
        }
        std::unique_ptr<VideoRoute> video;
        bool have_video_sink=!frame_capture.empty()||bool(gallery);
#ifdef GDL_HAS_SDL
        have_video_sink=have_video_sink||bool(platform);
#endif
        if(have_video_sink)video=std::make_unique<VideoRoute>(machine,gallery.get());
        std::unique_ptr<ReplayInput> replay;
        if(!input_replay.empty())replay=std::make_unique<ReplayInput>(machine,input_replay,settings.joystick_mode=="49way");
        // Benchmark checkpoints (docs/benchmark.md): GDL_REPLAY_CHECKPOINT=CYCLES:FILE writes the machine at CYCLES after
        // the replay origin (8-byte origin + compressed network state) and runs on; GDL_REPLAY_RESUME=FILE starts the same
        // replay from such a file, so a long lead-in is skipped and the measured section repeats bit for bit.
        // Several: CYCLES:FILE|CYCLES:FILE (ascending). GDL_REPLAY_CHECKPOINT_RAW=1 writes them uncompressed (diffing).
        std::vector<std::pair<uint64_t,std::string>> replay_ckpts;size_t replay_ckpt_next=0;
        if(const char *c=std::getenv("GDL_REPLAY_CHECKPOINT");c&&*c&&replay) {
            std::istringstream list(c);std::string v;
            while(std::getline(list,v,'|')) {
                const auto colon=v.find(':');
                if(colon==std::string::npos)throw std::runtime_error("GDL_REPLAY_CHECKPOINT needs CYCLES:FILE");
                replay_ckpts.emplace_back(std::stoull(v.substr(0,colon)),v.substr(colon+1));
            }
        }
        std::unique_ptr<DspProfile> dsp_profiler;
        if(!dsp_profile.empty())dsp_profiler=std::make_unique<DspProfile>(machine,dsp_profile_start);
#ifdef GDL_HAS_SDL
        std::unique_ptr<LiveInput> input;
        if(platform)input=std::make_unique<LiveInput>(*platform,settings.joystick_mode=="49way",bool(replay));
        if(input&&!replay)input->set_companions(gdl::make_companions(machine.ram.data(),machine.ram.size()));   // runtime/companions.h
        // Pictures of a scripted run show the real bodies (runtime/bestiary/scripted_forms.h).
        if(platform&&replay)gdl::bestiary::scripted.load=[](int id)->gdl::bestiary::Body{
            std::string reason;
            try {
                gdl::FsysDisk disk(gdl::pc_menu_host_info().disk_image);
                gdl::scene::FsysFileSource files(disk);
                if(auto model=gdl::bestiary::load_playable(files,id,reason))return model;
            } catch(const std::exception& e){reason=e.what();}
            std::cerr<<"Scripted form "<<gdl::bestiary::roster[id].key<<" unavailable: "<<reason<<"\n";
            return {};
        };
        // A game the player started takes the foreground. Scripted runs (any
        // diagnostic option, even with --play) must not take it from the user.
        if(platform&&play&&implicit_play&&!platform->waiting_for_first_frame())platform->request_focus();
        if(platform&&input_without_focus){platform->set_input_without_focus(true);input->set_input_without_focus(true);}
        std::vector<VirtualPadEvent> pad_events;size_t pad_event_next=0;uint32_t virtual_pad=0;
        std::vector<uint32_t> virtual_pads;
        if(platform&&!virtual_pad_script.empty()) {
            pad_events=load_virtual_pad_script(virtual_pad_script);
            if(virtual_pad_styles.empty())virtual_pads.push_back(platform->attach_virtual_gamepad());
            else {
                std::stringstream list(virtual_pad_styles);std::string style;
                while(std::getline(list,style,','))if(!style.empty()&&virtual_pads.size()<4)virtual_pads.push_back(platform->attach_virtual_gamepad(style));
            }
            virtual_pad=virtual_pads.empty()?0:virtual_pads[0];
            std::cout<<"Diagnostic virtual gamepads attached: "<<virtual_pads.size()<<"; "<<pad_events.size()<<" scripted events\n";
        }
#endif
        std::cout<<"Loaded original ELF into "<<machine.ram.size()<<" bytes of LE guest RAM; "<<gdl_function_count<<" translated chunks\n";
        std::cout<<"Entry 0x"<<std::hex<<entry<<std::dec<<"; instruction budget "<<options.instruction_budget
                 <<"; clock "<<(options.diagnostic_clock?"DIAGNOSTIC (one cycle/instruction)":options.mame_drc_hotspots?"MAME0.289 interpreter costs PLUS four DRC hotspot charges (hybrid profile; full DRC/scheduler parity unverified)":options.mame_interpreter_costs?"MAME0.289 interpreter instruction costs (scheduler parity unverified)":"strict (external cycle source required)")<<"\n";
        if(window)std::cout<<"Player 1 keyboard: move "<<settings.keys[0][0]<<'/'<<settings.keys[0][1]<<'/'<<settings.keys[0][2]<<'/'<<settings.keys[0][3]
            <<", attack "<<settings.keys[0][4]<<", magic "<<settings.keys[0][5]<<", turbo "<<settings.keys[0][6]<<", start "<<settings.keys[0][7]<<", coin "<<settings.keys[0][8]<<"\n"
            <<"Cabinet switches: operator test "<<settings.operator_keys[0]<<", service credit "<<settings.operator_keys[1]<<", tilt "<<settings.operator_keys[2]<<" (no volume buttons: game volume locked at full)\n";
        gdl::RunResult result;
        uint64_t host_pacing_slips=0;
        std::cout<<"Timing: ready to run "<<since_start()<<" ms after program start\n";
        // Board reset. The game can ask for one (the RTC chip's watchdog output
        // resets the board when the game stops servicing it, and the game uses
        // that to restart itself). On the cabinet the boot ROM then runs again;
        // here the same hand-off state is applied again: devices to their reset
        // state, the program reloaded from the disk image, CPU registers as the
        // boot ROM leaves them. Battery-backed memory, the PIC memory and the
        // disk overlay are untouched, as on the board. Only possible with a
        // native boot, which is the only start that can be repeated.
        unsigned board_resets=0;
        // Exit to Menu (front end): the host stops the run at a poll and the
        // board is reset as above; the title screen is shown again.
        std::atomic<bool> restart_requested{false};
        uint64_t run_cycle_end=options.cycle_budget?machine.ctx.cycles+options.cycle_budget:0;
        const uint64_t run_instruction_end=options.instruction_budget>UINT64_MAX-machine.ctx.instructions?UINT64_MAX:machine.ctx.instructions+options.instruction_budget;
        // Fast boot only for a window run that starts the board itself, with live input.
        bool fast_boot_wanted=false;
#ifdef GDL_HAS_SDL
        fast_boot_wanted=platform&&settings.skip_boot&&native_boot&&input_replay.empty()&&!std::getenv("GDL_NO_FAST_BOOT");
#endif
        gdl::CastleBootCache castle_cache;
        struct PendingGuard{std::filesystem::path file;~PendingGuard(){if(!file.empty())gdl::castle_pending_clear(file);}} castle_pending_guard;
        bool castle_configured=false; // this launch can use a castle checkpoint (refreshed after the session)
        bool capture_castle=false;
        bool resumed_castle=false;
        // Stale castle (instant start after the saves changed): the checkpoint this build made for the previous saves is
        // shown at once as a display-only machine, exactly like an attract demo run (ports idle, no saves, no heroes, a
        // title start is held), while a background preparer runs the arcade start-up for the current saves. Its
        // checkpoint then replaces the machine (Stop "stale_castle_ready"); if it fails, the machine as it was before the
        // stale one (attract_saved) boots normally, unseen. GDL_NO_STALE_BOOT=1 turns it off.
        std::vector<uint8_t> stale_bytes;bool stale_castle=false;
        std::chrono::steady_clock::time_point stale_next_check{},stale_deadline{};
        std::chrono::steady_clock::time_point castle_heartbeat_next{};   // a preparer's progress mark (castle_pending_heartbeat)
        bool prepared_castle=false;
        std::future<void> castle_write;   // a played session's checkpoint on its way to the disk
        bool flyover_boot=false; // a player's launch restored a random fly-over checkpoint
        // Fly-over boot checkpoints (2026-11-29): one per attract realm, taken in black at the moment its fly-over would
        // fade in, for the same key as the castle checkpoint. A launch restores a random one (never the last one shown),
        // so the game opens on a random fly-over in well under a second. The background preparer makes them after the
        // castle checkpoint; flyover-boot.done holds the key of a finished set.
        std::vector<gdl::CastleBootCache> flyover_caches;
        std::filesystem::path flyover_done_file,flyover_last_file;
        bool prepare_flyovers=false,flyover_started=false,flyover_todo_known=false,flyover_incomplete=false;
        int flyover_target=-1;uint64_t flyover_target_start=0;
        gdl::AttractDirector flyover_director;
        const auto flyovers_complete=[&]{
            std::ifstream in(flyover_done_file,std::ios::binary);std::string k(64,' ');
            return !castle_cache.key.empty()&&bool(in.read(k.data(),64))&&k==castle_cache.key;
        };
#ifdef GDL_HAS_SDL
        // A start that takes longer than this without a picture of the game shows its window anyway (black, the title's
        // "Loading..." on it): a first start without a checkpoint ran the arcade's boot for 14 s with nothing on screen.
        constexpr auto kHiddenStart=std::chrono::milliseconds(700);
        const auto show_waiting_window=[&] {
            auto black=std::make_shared<gdl::VideoFrame>();
            black->width=512;black->height=384;black->rgba.assign(512u*384u,0xFF000000u);
            platform->present_frame(black);platform->request_focus();
        };
        if(reveal_on_first_frame&&play_saves.active()&&!explicit_persistence&&mod_pack.empty()&&
           !rtc_given&&rtc_state.empty()&&pic_serial.empty()&&!override_entry&&elf_from_disk) {
            try {
                std::vector<uint8_t> bytes;int flyover_realm=-1;
                if(preloaded_boot.castle_configured) {
                    castle_cache=std::move(preloaded_boot.castle_cache);
                    flyover_caches=std::move(preloaded_boot.flyover_caches);
                    flyover_done_file=std::move(preloaded_boot.flyover_done_file);
                    flyover_last_file=std::move(preloaded_boot.flyover_last_file);
                    bytes=std::move(preloaded_boot.checkpoint_bytes);
                    flyover_realm=preloaded_boot.flyover_realm;
                    capture_castle=true;castle_configured=true;
                    phase("castle_key");
                } else {
                    castle_cache.configure(save_dir,executable_path((argc?argv[0]:nullptr)),disk,rom_zip,castle_profile(rtc_seed));
                    capture_castle=true;castle_configured=true;
                    for(int i=0;i<int(gdl::AttractDirector::kRealmCount);++i) {
                        auto c=castle_cache;c.file=std::filesystem::u8path(save_dir)/("flyover-boot-"+std::to_string(i)+".cache");flyover_caches.push_back(std::move(c));
                    }
                    flyover_done_file=std::filesystem::u8path(save_dir)/"flyover-boot.done";flyover_last_file=std::filesystem::u8path(save_dir)/"flyover-boot.last";
                    phase("castle_key");
                    // A launch: a random ready fly-over first (the castle checkpoint is the fallback).
                    if(!prepare_castle&&!std::getenv("GDL_NO_FLYOVER_BOOT")) {
                        std::vector<int> ready=gdl::flyover_ready(flyover_caches,castle_cache.key,flyover_done_file);
                        int last=-1;{std::ifstream in(flyover_last_file);in>>last;}
                        if(ready.size()>1)ready.erase(std::remove(ready.begin(),ready.end(),last),ready.end());
                        std::shuffle(ready.begin(),ready.end(),std::mt19937{std::random_device{}()^uint32_t(std::chrono::system_clock::now().time_since_epoch().count())});
                        for(const int i:ready) {
                            try {
                                auto packed=flyover_caches[size_t(i)].load();
                                if(packed.empty()){gdl::flyover_set_reopen(flyover_done_file);continue;}   // rejected by load()
                                bytes=gdl::net::decompress_checkpoint(packed);flyover_realm=i;break;
                            } catch(const std::exception &e) {
                                bytes.clear();flyover_caches[size_t(i)].discard(e.what());gdl::flyover_set_reopen(flyover_done_file);
                            }
                        }
                    }
                    if(bytes.empty())bytes=castle_cache.load();
                }
                if(bytes.empty()&&!prepare_castle) {
                    stale_bytes=preloaded_boot.stale_looked_up?std::move(preloaded_boot.stale_bytes):start_stale_castle(castle_cache);
                    if(!stale_bytes.empty())phase("castle_stale");
                }
                // A background preparer (castle_refresh_spawn) is already booting for these saves: wait for its castle
                // checkpoint (it goes on to the fly-overs after that) instead of booting a second time beside it.
                if(bytes.empty()&&stale_bytes.empty()&&!prepare_castle&&gdl::castle_pending_active(castle_cache.file,castle_cache.key)) {
                    gdl::castle_pending_wait(castle_cache.file,castle_cache.key,1);   // a waiting player: normal priority
                    // A preparer that shows no progress for 15 s (no heartbeat and no CPU time: hung) is given up at once
                    // and this start boots itself, instead of a wait of 60 s.
                    const auto wait_began=std::chrono::steady_clock::now(),until=wait_began+std::chrono::seconds(60);
                    bool waiting_shown=false;
                    while(std::chrono::steady_clock::now()<until) {
                        // A wait the player would notice: the window comes up, black with the title's "Loading...".
                        if(!waiting_shown&&std::chrono::steady_clock::now()-wait_began>kHiddenStart&&(headless||!boot_probe)) {
                            waiting_shown=true;platform->show_title();show_waiting_window();phase("castle_wait_shown");
                        }
                        if(waiting_shown) {
                            if(!platform->pump())return 0;   // closed while waiting: nothing of this start is to be saved yet
                            platform->present_idle();
                        }
                        if(castle_cache.stored_key()==castle_cache.key){bytes=castle_cache.load();if(!bytes.empty())break;}
                        if(!gdl::castle_pending_active(castle_cache.file,castle_cache.key)){bytes=castle_cache.load();break;}
                        if(gdl::castle_pending_quiet_seconds(castle_cache.file)>gdl::kCastlePendingQuietLimit) {
                            std::cerr<<"Fast boot: the background preparer shows no progress; this start boots itself"<<std::endl;
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    }
                    phase("castle_waited");
                }
                if(prepare_castle) {
                    // Another preparer for the same saves is running: leave the work to it.
                    if(castle_background&&gdl::castle_pending_active(castle_cache.file,castle_cache.key))return 0;
                    prepare_flyovers=!std::getenv("GDL_NO_FLYOVER_BOOT");
                    if(!bytes.empty()&&(!prepare_flyovers||flyovers_complete()))return 0;
                    gdl::castle_pending_mark(castle_cache.file,castle_cache.key);castle_pending_guard.file=castle_cache.file;
                }
                phase("castle_read");
                if(!bytes.empty()) {
                    // All or nothing: load_network_state keeps a copy of the machine as it is now and puts it back when
                    // the checkpoint cannot be applied completely. The checkpoint is then dropped and this start boots
                    // normally from that unchanged machine (and writes the castle checkpoint again).
                    machine.options=options;
                    try {machine.load_network_state(bytes);}
                    catch(const std::exception &e) {
                        const std::string why=std::string("restore failed: ")+e.what();
                        if(flyover_realm>=0){flyover_caches.at(size_t(flyover_realm)).discard(why.c_str());gdl::flyover_set_reopen(flyover_done_file);}
                        else castle_cache.discard(why.c_str());
                        std::cerr<<"Fast boot: the machine was left as before the restore; a normal boot follows"<<std::endl;
                        bytes.clear();flyover_realm=-1;
                    }
                    phase("castle_restored");
                }
                if(!bytes.empty()) {
                    if(machine.elf_path.empty()&&elf_from_disk)machine.elf_path=disk+":/CODE/vmunix";
                    machine.set_rtc(rtc_seed);
                    entry=machine.ctx.pc;
                    resumed_castle=true;flyover_started=prepare_flyovers;
                    if(prepare_castle&&prepare_flyovers&&castle_background)enter_background_preparation();
                    if(flyover_realm>=0){std::ofstream out(flyover_last_file,std::ios::trunc);out<<flyover_realm<<'\n';}
                    if(!prepare_castle) {
                        platform->set_game_status(game_status(machine,false));
                        if(flyover_realm>=0)flyover_boot=true,std::cout<<"Fast boot: restored fly-over of realm "<<flyover_realm<<" at "<<since_start()<<" ms"<<std::endl;
                        else std::cout<<"Fast boot: restored castle gameplay at "<<since_start()<<" ms"<<std::endl;
                    }
                }
                capture_castle=!resumed_castle;
                // A launch without the whole fly-over set for these saves (first start of the set, a crash, a new day):
                // make it in the background while the player is on the title.
                if(!prepare_castle&&resumed_castle&&!flyovers_complete()&&!std::getenv("GDL_NO_FLYOVER_BOOT")&&
                   !std::getenv("GDL_NO_CASTLE_REFRESH")&&!gdl::castle_pending_active(castle_cache.file,castle_cache.key)) {
                    unsigned long child=0;
                    if(gdl::castle_refresh_spawn({},false,0,&child)==0&&child) {
                        gdl::castle_pending_mark(castle_cache.file,castle_cache.key,child);
                        std::cout<<"Fast boot: the fly-over checkpoints are prepared in the background"<<std::endl;
                    }
                }
            } catch(const std::exception& e){std::cerr<<"Castle cache unavailable: "<<e.what()<<'\n';}
            if(skip_initial_native_boot&&!resumed_castle) {
                entry=gdl::load_elf_image(machine,elf_file,disk+":/CODE/vmunix");
                gdl::native_boot_cpu_and_ram(machine,elf_file);entry=machine.ctx.pc;
                gdl::native_boot_devices(machine);
            }
        }
#endif
        if(prepare_castle&&!capture_castle&&!prepare_flyovers){
            std::cout<<"Castle cache preparation skipped for this launch configuration\n";
            return 0;
        }
        // Recorded attract demo runs (runtime/attract_demos.h): the ready ones, the one playing, and the
        // background preparer this process may be (GDL_ATTRACT_DEMO_PREPARE=SPEC with --input-replay).
        struct ReadyDemo{gdl::AttractDemoSpec spec;gdl::CastleBootCache cache;};
        std::vector<ReadyDemo> attract_demos;
        std::future<std::vector<ReadyDemo>> attract_demos_scan;
        struct AttractScanGuard {
            std::future<std::vector<ReadyDemo>> &f;
            ~AttractScanGuard(){if(f.valid())f.wait();}
        } attract_scan_guard{attract_demos_scan};
        struct PreparedDemo {
            uint64_t origin=0;
            std::vector<uint8_t> state;
            std::unique_ptr<gdl::InputReplay> replay;
        };
        // Only immutable paths and keys cross threads. Machine and input callbacks
        // remain owned by the emulation thread at an unwound boundary.
        const auto read_demo=[](const ReadyDemo& d) {
            PreparedDemo result;
            const auto blob=d.cache.load();
            if(blob.size()<16)throw std::runtime_error("its checkpoint is missing");
            std::memcpy(&result.origin,blob.data(),8);
            result.state=gdl::net::decompress_checkpoint(blob,8);
            result.replay=std::make_unique<gdl::InputReplay>(gdl::InputReplay::load(gdl::import::path_text(d.spec.inputs),d.spec.axes));
            return result;
        };
        std::future<PreparedDemo> next_demo;
        int queued_demo=-1;
        std::unique_ptr<gdl::InputReplay> demo_replay;uint64_t demo_origin=0;
        std::vector<uint8_t> attract_saved;bool attract_demo_active=false;int attract_demo_pending=-1,attract_demo_last=-1;
        gdl::arcade::LiveOptions arcade_options;
        uint32_t attract_status_hold=0;
        std::atomic<bool> attract_demo_live{false};   // published for the UI thread
        const bool log_streams=std::getenv("GDL_LOG_STREAMS")!=nullptr;std::string last_stream_path;uint32_t last_stream_on=~0u,last_stream_busy=~0u;
        gdl::AttractDemoPlay demo_play;
        gdl::AttractDemoSpec demo_prepare_spec;gdl::CastleBootCache demo_prepare_cache;std::filesystem::path demo_prepare_dir;
        bool demo_prepare=false,demo_prepare_saved=false,demo_prepare_ok=false;std::vector<uint8_t> demo_prepare_bytes;
        std::vector<gdl::AttractDemoSample> demo_prepare_trace;uint64_t demo_prepare_next=0;
        const auto demo_key=[&](gdl::CastleBootCache &cache,const gdl::AttractDemoSpec &spec,const std::filesystem::path &dir) {
            const auto in=gdl::CastleBootCache::read(spec.inputs,64u<<20);
            const std::string profile="attract_demo_v1|"+spec.name+"|"+std::to_string(spec.show_from)+"|"+std::to_string(spec.show_to)+"|"+
                gdl::sha256_hex(in.data(),in.size())+"|"+std::to_string(int(options.mame_interpreter_costs))+std::to_string(int(options.dispatch_guest_exceptions));
            cache.configure(dir,executable_path((argc?argv[0]:nullptr)),disk,rom_zip,profile);
            cache.file=dir/(spec.name+".cache");
        };
        // Starts the preparer for queue[0]; it starts the next one itself when done.
        const auto spawn_demo_prepare=[&](const std::vector<std::string> &queue,const std::filesystem::path &dir)->bool {
            if(queue.empty())return false;
            gdl::AttractDemoSpec spec;
            if(!gdl::attract_demo_spec_read(std::filesystem::u8path(queue[0]),spec))return false;
            std::string rest;for(size_t i=1;i<queue.size();++i){if(!rest.empty())rest+='|';rest+=queue[i];}
            const auto settings_file=dir/"prepare_settings.ini";
            {std::error_code ec;if(!std::filesystem::exists(settings_file,ec)){std::ofstream(settings_file)<<"# attract demo preparation: default settings\n";}}
            const std::vector<std::string> args={"--native-boot","--elf-from-disk","--disk",disk,"--rom-zip",rom_zip,"--mame-interpreter-costs","--dispatch-exceptions","--steps","18446744073709551615",
                "--input-replay",gdl::import::path_text(spec.inputs),"--window","--width","320","--height","240","--mode","windowed","--volume","0",
                "--settings",gdl::import::path_text(settings_file),"--cycle-budget",std::to_string(spec.show_to+500000000ull)};
            unsigned long child=0;
            const int r=gdl::background_spawn(args,{{"GDL_ATTRACT_DEMO_PREPARE",queue[0]},{"GDL_ATTRACT_DEMO_CACHE_DIR",gdl::import::path_text(dir)},
                {"GDL_ATTRACT_DEMO_QUEUE",rest}},false,0,&child);
            if(r==0&&child)gdl::castle_pending_mark(dir/"preparing","attract_demos",child);
            return r==0;
        };
#ifdef GDL_HAS_SDL
        if(const char *spec_path=std::getenv("GDL_ATTRACT_DEMO_PREPARE");spec_path&&*spec_path&&replay) {
            const char *dir=std::getenv("GDL_ATTRACT_DEMO_CACHE_DIR");
            if(!dir||!*dir||!gdl::attract_demo_spec_read(std::filesystem::u8path(spec_path),demo_prepare_spec))
                throw std::runtime_error("attract demo preparation needs a readable .demo file and GDL_ATTRACT_DEMO_CACHE_DIR");
            demo_prepare_dir=std::filesystem::u8path(dir);
            std::filesystem::create_directories(demo_prepare_dir);
            demo_key(demo_prepare_cache,demo_prepare_spec,demo_prepare_dir);
            demo_prepare=true;demo_prepare_next=demo_prepare_spec.show_from;
            enter_background_preparation();   // nobody waits for an attract demo checkpoint: background work only
            std::cout<<"Attract demo: preparing "<<demo_prepare_spec.name<<" (window "<<double(demo_prepare_spec.show_from)/250e6<<".."
                     <<double(demo_prepare_spec.show_to)/250e6<<" s)"<<std::endl;
        }
        // Title theme (runtime/title_theme.h): started before Platform init above when possible;
        // start it here if the disk path was chosen during first-run import.
        if(!title_theme.valid()&&platform&&(implicit_play||title_screen)&&native_boot&&!replay&&!prepare_castle&&!std::getenv("GDL_NO_TITLE_THEME"))
            title_theme=std::async(std::launch::async,[disk]{
                std::vector<int16_t> theme;
                try{if(!gdl::title_theme_read(disk,theme))theme.clear();}
                catch(const std::exception &e){std::cerr<<"Title theme unavailable: "<<e.what()<<'\n';theme.clear();}
                return theme;
            });
        const auto deliver_title_theme=[&]{
            if(!title_theme.valid()||title_theme.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
            auto theme=title_theme.get();
            if(theme.empty())return;
            std::cout<<"Menu music: castle1.s ("<<double(theme.size()/2)/gdl::kTitleThemeRate<<" s)"<<std::endl;
            platform->set_title_music(std::move(theme),gdl::kTitleThemeRate,gdl::kTitleThemeNormal);
        };
        if(platform&&(implicit_play||title_screen)&&native_boot&&!replay&&!prepare_castle&&!save_dir.empty()&&!std::getenv("GDL_NO_ATTRACT_DEMOS")) {
            const auto dir=std::filesystem::path(save_dir)/"attract_demos";
            const auto exe_path=executable_path((argc?argv[0]:nullptr));
            const std::string disk_copy=disk,rom_zip_copy=rom_zip;
            const bool mame_costs=options.mame_interpreter_costs,dispatch_exc=options.dispatch_guest_exceptions;
            attract_demos_scan=std::async(std::launch::async,[dir,exe_path,disk_copy,rom_zip_copy,mame_costs,dispatch_exc]{
                std::vector<ReadyDemo> ready;
                try {
                    std::filesystem::create_directories(dir);
                    std::vector<std::string> missing;
                    for(auto &spec:gdl::attract_demo_specs(gdl::attract_demo_folder(exe_path.parent_path()))) {
                        ReadyDemo d{spec,{}};
                        const auto in=gdl::CastleBootCache::read(d.spec.inputs,64u<<20);
                        const std::string profile="attract_demo_v1|"+d.spec.name+"|"+std::to_string(d.spec.show_from)+"|"+std::to_string(d.spec.show_to)+"|"+
                            gdl::sha256_hex(in.data(),in.size())+"|"+std::to_string(int(mame_costs))+std::to_string(int(dispatch_exc));
                        d.cache.configure(dir,exe_path,disk_copy,rom_zip_copy,profile);
                        d.cache.file=dir/(d.spec.name+".cache");
                        if(d.cache.stored_key()==d.cache.key){ready.push_back(std::move(d));continue;}
                        std::ifstream failed(dir/(spec.name+".failed"));std::string failed_key;
                        if(failed>>failed_key&&failed_key==d.cache.key)continue;   // did not reproduce with this program
                        missing.push_back(gdl::import::path_text(spec.file));
                    }
                    bool started=false;
                    if(!missing.empty()&&!gdl::castle_pending_active(dir/"preparing","attract_demos")) {
                        gdl::AttractDemoSpec first;
                        if(gdl::attract_demo_spec_read(std::filesystem::u8path(missing[0]),first)) {
                            std::string rest;for(size_t i=1;i<missing.size();++i){if(!rest.empty())rest+='|';rest+=missing[i];}
                            const auto settings_file=dir/"prepare_settings.ini";
                            {std::error_code ec;if(!std::filesystem::exists(settings_file,ec)){std::ofstream(settings_file)<<"# attract demo preparation: default settings\n";}}
                            const std::vector<std::string> args={"--native-boot","--elf-from-disk","--disk",disk_copy,"--rom-zip",rom_zip_copy,"--mame-interpreter-costs","--dispatch-exceptions","--steps","18446744073709551615",
                                "--input-replay",gdl::import::path_text(first.inputs),"--window","--width","320","--height","240","--mode","windowed","--volume","0",
                                "--settings",gdl::import::path_text(settings_file),"--cycle-budget",std::to_string(first.show_to+500000000ull)};
                            unsigned long child=0;
                            const int r=gdl::background_spawn(args,{{"GDL_ATTRACT_DEMO_PREPARE",missing[0]},{"GDL_ATTRACT_DEMO_CACHE_DIR",gdl::import::path_text(dir)},
                                {"GDL_ATTRACT_DEMO_QUEUE",rest}},false,0,&child);
                            if(r==0&&child)gdl::castle_pending_mark(dir/"preparing","attract_demos",child);
                            started=(r==0);
                        }
                    }
                    std::cout<<"Attract demo runs: "<<ready.size()<<" ready";
                    if(!missing.empty())std::cout<<", "<<missing.size()<<(started?" being prepared in the background":" waiting for preparation");
                    std::cout<<std::endl;
                } catch(const std::exception &e){std::cerr<<"Attract demo runs unavailable: "<<e.what()<<'\n';}
                return ready;
            });
        }
#endif
        // GDL_REPLAY_RESUME: restored after every host setup step, right before the run (benchmark, docs/benchmark.md).
        if(const char *f=std::getenv("GDL_REPLAY_RESUME");f&&*f&&replay) {
            std::ifstream in(std::filesystem::u8path(f),std::ios::binary);
            const std::vector<uint8_t> blob((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
            if(blob.size()<16)throw std::runtime_error("GDL_REPLAY_RESUME: unreadable checkpoint");
            uint64_t origin=0;std::memcpy(&origin,blob.data(),8);
            const auto raw=gdl::net::decompress_checkpoint(blob,8);
            machine.options=options;
            machine.load_network_state(raw,/*preserve_on_error=*/false);
            entry=machine.ctx.pc;replay->set_origin(origin);
            if(options.cycle_budget)run_cycle_end=origin+options.cycle_budget;
            std::cout<<"Replay resume: checkpoint at game time "<<double(machine.ctx.cycles-origin)/250e6<<" s"<<std::endl;
        }
        // The fly-over preparer stays in the unseen, unpaced fast boot from its restored castle onwards.
        g_fast_boot.store(fast_boot_wanted&&(!resumed_castle||prepare_flyovers));
#ifdef GDL_HAS_SDL
        const auto show_stale_castle=[&](const std::vector<uint8_t> &bytes) {
            try {
                machine.options=options;
                attract_saved=machine.exchange_network_state(bytes);   // throws with the machine as it was
                if(machine.elf_path.empty()&&elf_from_disk)machine.elf_path=disk+":/CODE/vmunix";
                machine.set_rtc(rtc_seed);
                entry=machine.ctx.pc;
                stale_castle=true;attract_demo_active=true;attract_demo_live.store(true);
                stale_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(120);
                input->demo_port=[](unsigned port){return gdl::GauntdlInputs{}.port(port);};
                input->demo_sio=[](unsigned port){return uint32_t(gdl::GauntdlInputs{}.sio_ports().at(port));};
                g_fast_boot.store(false);
                attract_status_hold=game_status(machine,false);platform->set_game_status(attract_status_hold);
                std::cout<<"Fast boot: showing the previous castle checkpoint at "<<since_start()<<" ms; the start-up for the current saves runs in the background"<<std::endl;
                return true;
            } catch(const std::exception &e){std::cerr<<"Fast boot: previous castle checkpoint not shown ("<<e.what()<<"); a normal boot follows"<<std::endl;}
            return false;
        };
        if(!stale_bytes.empty()&&platform&&input&&fast_boot_wanted&&!resumed_castle)show_stale_castle(stale_bytes);
        stale_bytes=std::vector<uint8_t>();
        // The end of the stale castle: the machine for the current saves, from the preparer's checkpoint (`fresh`) or, without
        // one, the untouched machine of this start, which then runs the arcade start-up itself (unseen, fast boot).
        const auto stale_castle_finish=[&](bool fresh) {
            bool ok=false;
            if(fresh) {
                const auto bytes=castle_cache.load();
                if(!bytes.empty())try{machine.options=options;machine.load_network_state(bytes);ok=true;}
                    catch(const std::exception &e){castle_cache.discard((std::string("restore failed: ")+e.what()).c_str());}
            }
            if(ok) {
                if(machine.elf_path.empty()&&elf_from_disk)machine.elf_path=disk+":/CODE/vmunix";
                machine.set_rtc(rtc_seed);capture_castle=false;
                std::cout<<"Fast boot: the game for the current saves is ready at "<<since_start()<<" ms (castle gameplay restored)"<<std::endl;
            } else {
                try{machine.load_network_state(attract_saved);}catch(const std::exception &e){std::cerr<<"Fast boot: machine restore failed: "<<e.what()<<'\n';}
                capture_castle=true;g_fast_boot.store(fast_boot_wanted);
                std::cout<<"Fast boot: no checkpoint for the current saves arrived; the arcade start-up runs now ("<<since_start()<<" ms)"<<std::endl;
            }
            attract_saved.clear();attract_saved.shrink_to_fit();
            stale_castle=false;attract_demo_active=false;attract_demo_live.store(false);
            if(input){input->demo_port=nullptr;input->demo_sio=nullptr;}
            if(platform)platform->set_game_status(game_status(machine,g_fast_boot.load()));
        };
        // Waits (a party is being synchronised, the game is closing) for the preparer instead of polling from the game loop.
        const auto stale_castle_wait=[&] {
            while(std::chrono::steady_clock::now()<stale_deadline&&!input->stopped()) {
                if(castle_cache.stored_key()==castle_cache.key)return true;
                if(!gdl::castle_pending_active(castle_cache.file,castle_cache.key)||
                   gdl::castle_pending_quiet_seconds(castle_cache.file)>gdl::kCastlePendingQuietLimit)return castle_cache.stored_key()==castle_cache.key;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return false;
        };
#endif
        uint64_t test_reset_cycle=0; // GDL_TEST_BOARD_RESET_AT=SECONDS: diagnostic, forces one reset at that game time
        if(const char *at=std::getenv("GDL_TEST_BOARD_RESET_AT"))test_reset_cycle=uint64_t(std::max(0.0,std::atof(at))*250000000.0);
        std::atomic<bool> network_rebased{false};
        const auto run_with_board_resets=[&]()->gdl::RunResult {
            for(;;) {
                gdl::RunOptions slice=options;
                if(run_cycle_end)slice.cycle_budget=run_cycle_end>machine.ctx.cycles?run_cycle_end-machine.ctx.cycles:1;
                slice.instruction_budget=run_instruction_end>machine.ctx.instructions?run_instruction_end-machine.ctx.instructions:1;
                const bool forced=test_reset_cycle&&machine.ctx.cycles<test_reset_cycle&&(!run_cycle_end||test_reset_cycle<run_cycle_end);
                if(forced)slice.cycle_budget=test_reset_cycle-machine.ctx.cycles;
                // --stop-before-pc-after-cycle N: run without the breakpoint until
                // the cycle counter reaches N (a slice that ends there), then go on
                // from the same state with the breakpoint armed.
                const bool unarmed=stop_pc_after_cycle&&machine.ctx.cycles<stop_pc_after_cycle;
                if(unarmed) {
                    slice.stop_before_pc=UINT64_MAX;
                    const uint64_t until=stop_pc_after_cycle-machine.ctx.cycles;
                    if(!slice.cycle_budget||until<slice.cycle_budget)slice.cycle_budget=until;
                }
                gdl::RunResult r=machine.run(entry,slice);
#ifdef GDL_HAS_SDL
                if(r.kind=="replay_checkpoint") {
                    std::vector<uint8_t> blob(8);const uint64_t origin=replay->origin_cycle();std::memcpy(blob.data(),&origin,8);
                    const bool raw=std::getenv("GDL_REPLAY_CHECKPOINT_RAW")!=nullptr;
                    const auto packed=raw?machine.save_network_state():gdl::net::compress_checkpoint(machine.save_network_state());
                    blob.insert(blob.end(),packed.begin(),packed.end());
                    std::ofstream(std::filesystem::u8path(replay_ckpts[replay_ckpt_next].second),std::ios::binary).write(reinterpret_cast<const char*>(blob.data()),std::streamsize(blob.size()));
                    ++replay_ckpt_next;
                    std::cout<<"Replay checkpoint: game time "<<double(machine.ctx.cycles-origin)/250e6<<" s written ("<<blob.size()<<" bytes)"<<std::endl;
                    entry=machine.ctx.pc;continue;
                }
                if(r.kind=="attract_demo_checkpoint") {
                    std::vector<uint8_t> blob(8);const uint64_t origin=replay?replay->origin_cycle():0;std::memcpy(blob.data(),&origin,8);
                    const auto packed=gdl::net::compress_checkpoint(machine.save_network_state());
                    blob.insert(blob.end(),packed.begin(),packed.end());demo_prepare_bytes=std::move(blob);demo_prepare_saved=true;
                    std::cout<<"Attract demo: checkpoint at game time "<<double(machine.ctx.cycles)/250e6<<" s ("<<demo_prepare_bytes.size()<<" bytes)"<<std::endl;
                    entry=machine.ctx.pc;continue;
                }
                if(r.kind=="attract_demo_prepared") {
                    auto &spec=demo_prepare_spec;
                    if(std::getenv("GDL_ATTRACT_DEMO_AUTHOR")) {
                        spec.trace=demo_prepare_trace;gdl::attract_demo_spec_write(spec,spec.file);demo_prepare_ok=true;
                        std::cout<<"Attract demo: wrote "<<spec.trace.size()<<" trace samples into "<<gdl::import::path_text(spec.file)<<std::endl;
                    } else {
                        int misses=0,worst=0;size_t first_miss=SIZE_MAX;
                        const size_t n=std::min(spec.trace.size(),demo_prepare_trace.size());
                        for(size_t i=1;i<n;++i){if(gdl::attract_demo_matches(spec.trace[i],demo_prepare_trace[i]))misses=0;else{if(first_miss==SIZE_MAX)first_miss=i;worst=std::max(worst,++misses);}}
                        demo_prepare_ok=n+1>=spec.trace.size()&&worst<2;
                        std::cout<<"Attract demo: "<<spec.name<<(demo_prepare_ok?" reproduces":" does not reproduce")<<" ("<<n<<" samples";
                        if(first_miss!=SIZE_MAX)std::cout<<", first difference at "<<first_miss<<": "<<gdl::attract_demo_sample_text(demo_prepare_trace[first_miss])
                                                        <<" recorded "<<gdl::attract_demo_sample_text(spec.trace[first_miss]);
                        std::cout<<")"<<std::endl;
                    }
                    try {
                        if(demo_prepare_ok&&demo_prepare_saved)demo_prepare_cache.save(demo_prepare_bytes);
                        else std::ofstream(demo_prepare_dir/(spec.name+".failed"))<<demo_prepare_cache.key<<"\n";
                    } catch(const std::exception& e){std::cerr<<"Attract demo cache write failed: "<<e.what()<<'\n';demo_prepare_ok=false;}
                    if(const char *q=std::getenv("GDL_ATTRACT_DEMO_QUEUE");q&&*q&&!std::getenv("GDL_ATTRACT_DEMO_AUTHOR")) {
                        std::vector<std::string> queue;std::string item;std::istringstream list(q);
                        while(std::getline(list,item,'|'))if(!item.empty())queue.push_back(item);
                        spawn_demo_prepare(queue,demo_prepare_dir);
                    }
                    r.kind="user_exit";return r;
                }
                if(r.kind=="attract_demo_enter") {
                    const int index=attract_demo_pending;attract_demo_pending=-1;
                    try {
                        auto &d=attract_demos.at(size_t(index));
                        auto demo=next_demo.valid()?next_demo.get():read_demo(d);
                        attract_saved=machine.exchange_network_state(demo.state);
                        demo_replay=std::move(demo.replay);demo_origin=demo.origin;
                        input->demo_port=[&](unsigned port){return demo_replay->sample(machine.ctx.cycles-demo_origin).port(port);};
                        input->demo_sio=[&](unsigned port){return demo_replay->sample(machine.ctx.cycles-demo_origin).sio_ports()[port];};
                        attract_status_hold=platform?platform->game_status():0;
                        attract_demo_active=true;attract_demo_live.store(true);attract_demo_last=index;
                        demo_play.start(d.spec,machine.ctx.cycles,guest_word(machine,0x8021CC94u));
                        std::cout<<"Attract: demo run "<<d.spec.name<<(d.spec.title.empty()?"":" ("+d.spec.title+")")<<std::endl;
                    } catch(const std::exception &e) {
                        std::cerr<<"Attract demo run skipped: "<<e.what()<<'\n';
                        if(index>=0&&size_t(index)<attract_demos.size())attract_demos.erase(attract_demos.begin()+index);
                        attract_demo_last=-1;
                    }
                    entry=machine.ctx.pc;network_rebased.store(true);continue;
                }
                if(r.kind=="attract_demo_leave") {
                    input->demo_port=nullptr;input->demo_sio=nullptr;
                    if(!attract_saved.empty())machine.load_network_state(attract_saved);
                    attract_saved.clear();attract_demo_active=false;attract_demo_live.store(false);demo_replay.reset();
                    entry=machine.ctx.pc;network_rebased.store(true);continue;
                }
#ifdef GDL_HAS_SDL
                if(r.kind=="stale_castle_ready"||r.kind=="stale_castle_failed") {
                    if(stale_castle)stale_castle_finish(r.kind=="stale_castle_ready");
                    entry=machine.ctx.pc;network_rebased.store(true);continue;
                }
#endif
#ifdef GDL_HAS_SDL
                if(r.kind=="castle_checkpoint"&&!prepare_castle) {
                    // This process booted the arcade itself: a start without a checkpoint, or the new boot after Exit to Menu.
                    // The saves may be newer than at the start, so the key is made again from the files, after the machine's
                    // memories were written to them: the checkpoint is stored for exactly the saves it contains. The next
                    // start makes its own key from the files it finds, so anything saved after this moment only means a miss.
                    const auto began=std::chrono::steady_clock::now();
                    // The title's own writes are taken back first, as for a party: this process alone knows how to undo them, and
                    // the next start, which restores this state, never showed the game's FREE PLAY and logo again.
                    hide_attract_extras(machine,false);
                    try {
                        if(castle_write.valid())castle_write.get();
                        const bool party=g_online_saves_held.load()||platform->multiplayer_active()||platform->multiplayer_launched();
                        const auto failures=play_saves.failures;
                        if(!party)play_saves.periodic(machine,true);
                        if(!party&&play_saves.failures==failures&&play_saves.last_cmos.size()==32768&&play_saves.last_pic.size()==256) {
                            castle_cache.configure(save_dir,executable_path((argc?argv[0]:nullptr)),disk,rom_zip,castle_profile(rtc_seed));
                            for(auto &c:flyover_caches)c.key=castle_cache.key;
                            if(castle_cache.stored_key()!=castle_cache.key) {
                                auto state=std::make_shared<std::vector<uint8_t>>(machine.save_network_state());
                                // Hashing and writing take a few hundred ms: not on the game's thread.
                                castle_write=std::async(std::launch::async,[cache=castle_cache,state]{
                                    try{cache.save(std::move(*state));std::cout<<"Fast boot: saved castle checkpoint"<<std::endl;}
                                    catch(const std::exception &e){std::cerr<<"Castle cache write skipped: "<<e.what()<<'\n';}
                                });
                            }
                        }
                    } catch(const std::exception& e){std::cerr<<"Castle cache write skipped: "<<e.what()<<'\n';}
                    if(boot_probe)std::cout<<"Timing: castle checkpoint took "<<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-began).count()<<" ms of the game thread\n";
                    entry=machine.ctx.pc;network_rebased.store(true);continue;
                }
#endif
                if(r.kind=="castle_checkpoint") {
                    try {
                        castle_cache.save(machine.save_network_state());
                        prepared_castle=true;
                        std::cout<<"Fast boot: saved castle checkpoint"<<std::endl;
                    } catch(const std::exception& e){std::cerr<<"Castle cache write skipped: "<<e.what()<<'\n';}
                    if(prepare_castle&&!prepare_flyovers){r.kind="user_exit";return r;}
                    if(prepare_flyovers)flyover_started=true;
                    if(prepare_flyovers&&castle_background)enter_background_preparation();
                    entry=machine.ctx.pc;network_rebased.store(true);continue;
                }
                if(r.kind=="flyover_checkpoint") {
                    // A newer preparer (the saves changed again) took over the checkpoints: stop.
                    if(castle_cache.stored_key()!=castle_cache.key){r.kind="user_exit";return r;}
                    // The saves changed since this preparer started (a session ended and wrote them): every further
                    // fly-over would be for the earlier saves and thrown away by the next start. The first session after
                    // --prepare always does this (it creates timekeeper.bin, pic_nvram.bin, disk.gdlovl), and the preparer
                    // left by --prepare went on for minutes of background emulation for the old key (2026-12-17). Same
                    // inputs as the key above; three save files hashed once per realm.
                    try {
                        auto current=castle_cache;
                        current.configure(save_dir,executable_path((argc?argv[0]:nullptr)),disk,rom_zip,castle_profile(rtc_seed));
                        if(current.key!=castle_cache.key) {
                            std::cout<<"Fast boot: the saves changed; fly-over checkpoints for the earlier saves stop here"<<std::endl;
                            r.kind="user_exit";return r;
                        }
                    } catch(const std::exception&){}   // unreadable now: keep the preparer's own key

                    try {
                        flyover_caches.at(size_t(flyover_target)).save(gdl::net::compress_checkpoint(machine.save_network_state()));
                        prepared_castle=true;
                        std::cout<<"Fast boot: saved fly-over checkpoint of realm "<<flyover_target<<" (level 0x"<<std::hex
                                 <<guest_word(machine,gdl::AttractDirector::kAtrWorld)<<std::dec<<")"<<std::endl;
                    } catch(const std::exception& e){std::cerr<<"Fly-over checkpoint write skipped: "<<e.what()<<'\n';}
                    if(flyover_target>=0)flyover_director.prepare_mask&=~(1u<<flyover_target);
                    flyover_target=-1;flyover_director.prepared=false;
                    flyover_target_start=machine.ctx.cycles;   // the time limit is for one realm, not for the whole set
                    entry=machine.ctx.pc;network_rebased.store(true);continue;
                }
                if(r.kind=="flyover_done") {
                    try{gdl::write_file_atomically(flyover_done_file.string(),std::vector<uint8_t>(castle_cache.key.begin(),castle_cache.key.end()));}
                    catch(const std::exception& e){std::cerr<<"Fly-over set record skipped: "<<e.what()<<'\n';}
                    std::cout<<"Fast boot: fly-over checkpoints ready"<<std::endl;
                    r.kind="user_exit";return r;
                }
                if(r.kind=="flyover_incomplete") {
                    std::cout<<"Fast boot: fly-over checkpoints incomplete; done marker skipped"<<std::endl;
                    r.kind="user_exit";return r;
                }
                if(r.kind=="network_checkpoint"&&platform) {
#ifdef GDL_HAS_SDL
                    if(stale_castle)stale_castle_finish(stale_castle_wait());   // a party needs this PC's real machine
#endif
                    if(attract_demo_active) {
                        input->demo_port=nullptr;input->demo_sio=nullptr;
                        if(!attract_saved.empty())machine.load_network_state(attract_saved);
                        attract_saved.clear();attract_demo_active=false;attract_demo_live.store(false);demo_replay.reset();
                    }
                    // Keep host and guest on identical arcade/multiplayer console rules on tick 0 after sync
                    // before the first poll_guest() runs, preventing instant RAM/clock divergence.
                    arcade_options.apply({machine.ram.data(),machine.ram.size()},{});
                    gdl::boss_pace::apply(machine.ram.data(),machine.ram.size(),0);
                    g_console_style=ConsoleStyle{};
                    // The select screen's hooks too: this PC's own cheat and code character switches stay out until the
                    // first tick's pads set the party's (no pad of the neutral first ticks carries one).
                    gdl_cheat_turbo_reset();gdl_cheat_unlock_characters=0;
                    gdl_code_characters=0;gdl::code_characters::companion_choices={};
                    // The party plays the arcade's 4:3 screen rules on every PC: take this PC's widescreen gameplay
                    // out of guest memory before the checkpoint is captured (host) or replaced (guest).
                    hold_widescreen_gameplay(machine,true);
                    // Host-side state the game's hooks act on is the same on every PC from here: this PC's own title
                    // writes are taken back, its own seats (a local hero, with its block to bring in) make way for the
                    // party's seat table, and what cannot be reset travels behind the machine state.
                    hide_attract_extras(machine,false);
                    g_fast_boot.store(false);            // the party's state is past any boot; this PC's boot helper must not write into it
                    const bool already_in_party=g_online_saves_held.load();
                    // Saves that cannot be written now are tried again when the state is captured or loaded: a failure there
                    // ends this PC's part in the party (checkpoint_work reports it), not the game.
                    try{hold_local_saves(machine,play_saves);}
                    catch(const std::exception& e){std::cerr<<"Multiplayer: "<<e.what()<<'\n';}
                    bool loaded_remote=false;
                    gdl_hardware_set_party_video(1);   // before the state is saved or loaded: one pixel statistics mode for the party
                    gdl::profile_play::cancel_move();
                    std::array<gdl::profile_play::Seat,4> own_seats;
                    for(int p=0;p<4;++p)own_seats[size_t(p)]=gdl::profile_play::seat(p);
                    gdl::profile_play::clear_seats();
                    static constexpr size_t kPartyTrailer=20;   // "GDLP", console play state, pending code-character name
                    // GDL_PARTY_TEST: is the state a PC holds after loading the party's checkpoint the checkpoint itself?
                    const auto verify_party=[&](const std::vector<uint8_t>& loaded,size_t size){
                        if(!std::getenv("GDL_PARTY_TEST"))return;
                        const auto again=machine.save_network_state();
                        size_t at=0;const size_t n=std::min(again.size(),size);
                        while(at<n&&again[at]==loaded[at])++at;
                        std::uint64_t h=14695981039346656037ull;for(size_t i=0;i<size;++i){h^=loaded[i];h*=1099511628211ull;}
                        if(at<n) {
                            static unsigned files=0;const auto base=std::filesystem::temp_directory_path()/("gdl_party_ckpt_"+std::to_string(platform->multiplayer_local_player())+"_"+std::to_string(files++));
                            std::ofstream(base.string()+"_a.bin",std::ios::binary).write(reinterpret_cast<const char*>(loaded.data()),std::streamsize(size));
                            std::ofstream(base.string()+"_b.bin",std::ios::binary).write(reinterpret_cast<const char*>(again.data()),std::streamsize(again.size()));
                        }
                        std::cout<<"Party test: checkpoint "<<size<<" bytes hash "<<std::hex<<h<<std::dec<<", saved again "<<again.size()<<" bytes, "
                                 <<(at==n&&again.size()==size?"identical":"first difference at byte "+std::to_string(at))<<std::endl;
                    };
                    const auto capture_party=[&]{
                        hold_local_saves(machine,play_saves);
                        // Every player has their own camera online (runtime/splitscreen.h party_*): the split hooks run
                        // on every PC from this checkpoint on, their host-side state travelling behind the machine state.
                        gdl::splitscreen::party_begin(machine.ram.data());
                        auto bytes=machine.save_network_state();
                        // The host resumes from exactly what the guests load: loading resets every derived and cached
                        // field a save does not carry, on the host as on them.
                        machine.load_network_state(bytes);
                        verify_party(bytes,bytes.size());
                        {
                            const auto split=gdl::splitscreen::party_save();
                            if(!gdl::splitscreen::party_load(split.data(),split.size()))throw std::runtime_error("split screen state did not round-trip");
                            bytes.insert(bytes.end(),split.begin(),split.end());
                            for(unsigned i=0;i<4;++i)bytes.push_back(uint8_t(uint32_t(split.size())>>(8*i)));
                        }
                        const auto console=gdl::console::party_state();
                        gdl::console::set_party_state(console);   // also drops save requests still on their way
                        const uint32_t name=uint32_t(int32_t(gdl::console::code_name_pending()));
                        // Byte 7: AI heroes of the host's own game that could not leave before the party began.
                        const uint8_t head[8]={'G','D','L','P',console.pending,console.returning,console.half_health,uint8_t(input->left_over_companions())};
                        bytes.insert(bytes.end(),head,head+8);
                        for(unsigned i=0;i<8;++i)bytes.push_back(uint8_t(console.saved_ra>>(8*i)));
                        for(unsigned i=0;i<4;++i)bytes.push_back(uint8_t(name>>(8*i)));
                        gdl_enemy_contact_reset();   // a slide between its two hooks is not in the state: dropped on every PC
                        input->reset_network_clock();gdl::profile_play::reset_tracking();
                        input->clear_offline_companions();
                        return bytes;
                    };
                    const auto restore_party=[&](const std::vector<uint8_t>& bytes){
                        if(bytes.size()<=kPartyTrailer||std::memcmp(bytes.data()+bytes.size()-kPartyTrailer,"GDLP",4)!=0)
                            throw std::runtime_error("the party's game state is from a different build");
                        const uint8_t *t=bytes.data()+bytes.size()-kPartyTrailer;
                        gdl::console::PartyState console;console.pending=t[4];console.returning=t[5];console.half_health=t[6];
                        uint32_t name=0;
                        for(unsigned i=0;i<8;++i)console.saved_ra|=uint64_t(t[8+i])<<(8*i);
                        for(unsigned i=0;i<4;++i)name|=uint32_t(t[16+i])<<(8*i);
                        // [machine state][split hooks][u32 split size]["GDLP" trailer]
                        size_t end=bytes.size()-kPartyTrailer;
                        if(end<4)throw std::runtime_error("the party's game state is from a different build");
                        uint32_t split_size=0;for(unsigned i=0;i<4;++i)split_size|=uint32_t(bytes[end-4+i])<<(8*i);
                        if(size_t(split_size)+4>end)throw std::runtime_error("the party's game state is from a different build");
                        end-=4+size_t(split_size);
                        hold_local_saves(machine,play_saves);
                        machine.load_network_state(std::vector<uint8_t>(bytes.begin(),bytes.begin()+std::ptrdiff_t(end)));
                        loaded_remote=true;
                        verify_party(bytes,end);
                        if(!gdl::splitscreen::party_load(bytes.data()+end,split_size))throw std::runtime_error("the party's split screen state is from a different build");
                        gdl::console::set_party_state(console);
                        gdl::console::set_code_name_pending(int(int32_t(name)));
                        gdl_enemy_contact_reset();
                        input->set_left_over_companions(t[7]);input->clear_offline_companions();
                        input->reset_network_clock();gdl::profile_play::reset_tracking();
                    };
                    while(platform->multiplayer_synchronizing()&&!input->stopped()) {
                        platform->multiplayer_checkpoint_work(capture_party,restore_party);
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    // The party ended instead of resuming (a failed or cancelled join): this PC plays its own heroes again.
                    if(!platform->multiplayer_active()&&!platform->multiplayer_launched()){
                        if(loaded_remote||already_in_party)restart_requested.store(true);
                        else{
                            gdl::profile_play::clear_seats();
                            for(int p=0;p<4;++p)if(own_seats[size_t(p)].set)gdl::profile_play::set_seat(p,own_seats[size_t(p)]);
                            g_online_saves_held.store(false);
                        }
                    }
                    g_console_style=ConsoleStyle{};
                    network_rebased.store(true);
                    entry=machine.ctx.pc;continue;
                }
#endif
                if(unarmed&&r.kind=="cycle_slice"&&machine.ctx.cycles>=stop_pc_after_cycle&&(!run_cycle_end||machine.ctx.cycles<run_cycle_end)) {
                    std::cout<<"Breakpoint armed at cycle "<<machine.ctx.cycles<<" (--stop-before-pc-after-cycle "<<stop_pc_after_cycle<<")\n";
                    entry=machine.ctx.pc;continue;
                }
                const bool forced_now=forced&&r.kind=="cycle_slice";
                if(forced_now)test_reset_cycle=0;
                // Two stops are the game asking for a reboot: the watchdog's reset
                // line (system_reset), and a jump to the boot EPROM's reset vector
                // (boot_rom_entry; "EXIT TO GAME" in the operator menu does that).
                const bool watchdog=r.kind=="system_reset",reset_vector=r.kind=="boot_rom_entry";
                const bool menu_exit=r.kind=="user_exit"&&restart_requested.load();
                if(!(forced_now||watchdog||reset_vector||menu_exit)||!native_boot||elf_file.empty()||board_resets>=1000)return r;
                ++board_resets;
                gdl::splitscreen::board_reset(machine.ram.data(),machine.ram.size());   // nothing of a split session reaches the new boot
#ifdef _WIN32
                gdl::gpu::scene_source_board_reset();   // nor does the picture of the level that ran
#endif
                gdl::companion_teleport::clear_shared();
#ifdef GDL_HAS_SDL
                // A reset while a display-only machine is in place (the previous castle checkpoint, an attract demo) must
                // act on this PC's real machine, as a party checkpoint does above: otherwise New Game would blank and
                // reboot the display machine, and the end of the stale castle would then put the machine from before the
                // erase back; Exit to Menu would write the display machine's memories over the saves.
                if(stale_castle)stale_castle_finish(stale_castle_wait());
                if(attract_demo_active) {
                    if(input){input->demo_port=nullptr;input->demo_sio=nullptr;}
                    if(!attract_saved.empty())machine.load_network_state(attract_saved);
                    attract_saved.clear();attract_demo_active=false;attract_demo_live.store(false);demo_replay.reset();
                }
                // The save (docs/save_game.md): New Game starts from blank saves; leaving a party brings this PC's own back.
                // The flag drops only once the blank save holds the new hero: the UI thread waits on it before it looks the hero up.
                // The board is about to boot again: no attract is ready until a host poll of the new boot says so. Without this
                // the UI thread could start a hero against the pre-reset status (attract ready), press START into the boot, give
                // up, and leave the player in an attract with the title gone (2026-12-02).
                if(platform)platform->set_game_status(0);
                const bool new_game_wipe=menu_exit&&g_new_game_wipe.load();
                const auto save_failures=play_saves.failures;
                const bool leaving_party=menu_exit&&!new_game_wipe&&g_online_saves_held.load()&&platform&&
                    !platform->multiplayer_active()&&!platform->multiplayer_launched();
                if(new_game_wipe){wipe_saves(machine,play_saves);g_online_saves_held.store(false);}
                else if(leaving_party)gdl::profile_play::clear_seats();
                else if(play&&!g_online_saves_held.load()){
                    profile_capture(machine,0xFu);
                    if(menu_exit){
                        gdl::profile_play::clear_seats();
                        if(!gdl::profile::flush())
                            std::cerr<<"Hero progress is still pending at Exit to Menu. Retrying in the background.\n";
                        play_saves.periodic(machine,true);
                    }
                }
                gdl::profile_play::reset_tracking();
                gdl::console::set_party_state({}); // no commit may return into the old board
                arcade_options={};
                gdl::arcade::cabinet_display.store(gdl::arcade::unknown,std::memory_order_relaxed);
#endif
                std::cout<<"Board reset "<<board_resets<<(forced_now?" (forced by GDL_TEST_BOARD_RESET_AT)":watchdog?" (requested by the game through the watchdog)":menu_exit?" (Exit to Menu)":" (the game jumped to the boot EPROM reset vector)")
                         <<" at game time "<<double(machine.ctx.cycles)/250000000.0<<" s; restarting from the boot hand-off\n";
                gdl::native_boot_board_reset(machine,elf_file);
                gdl_enemy_contact_reset();
                gdl::bestiary::party.reset();
#ifdef GDL_HAS_SDL
                if(leaving_party){
                    if(play_saves.active())reload_local_saves(machine,play_saves);
                    g_online_saves_held.store(false);
                }
#endif
                if(fast_boot_wanted)g_fast_boot.store(true);
#ifdef GDL_HAS_SDL
                // The machine that boots now has the saves of the session so far: its first attract gameplay is the checkpoint
                // the next start needs (castle_checkpoint above). After New Game a hero is created at once, so it would be
                // out of date immediately; after a party the saves have only just been put back.
                // Its game clock goes on from this session's, and the next session's from there: past 6 hours it is left to the
                // background preparer, whose machine starts at zero.
                if(castle_configured&&play_saves.active()&&!prepare_castle&&!new_game_wipe&&!leaving_party&&
                   machine.ctx.cycles<6ull*3600*250000000)capture_castle=true;
#endif
                gdl::native_boot_devices(machine);
                entry=machine.ctx.pc;
                if(menu_exit)restart_requested.store(false);
#ifdef GDL_HAS_SDL
                // Exit to Menu: the title shows the last castle checkpoint at once, as a start does after the saves changed,
                // instead of black for the arcade's whole start-up. The session is in the save files by now, and the
                // background preparer boots from them; without it, or without a complete save, this machine boots as before.
                if(menu_exit&&fast_boot_wanted&&input&&castle_configured&&play_saves.active()&&!prepare_castle&&!new_game_wipe&&
                   !leaving_party&&!g_online_saves_held.load()&&play_saves.failures==save_failures&&!gdl::save_health::failed.load()) {
                    try {
                        if(castle_write.valid())castle_write.get();
                        if(!rtc_given&&rtc_state.empty()&&!std::getenv("GDL_TEST_LOCAL_RTC"))rtc_seed=local_rtc_seed(rtc_seed);
                        castle_cache.configure(save_dir,executable_path((argc?argv[0]:nullptr)),disk,rom_zip,castle_profile(rtc_seed));
                        for(auto &c:flyover_caches)c.key=castle_cache.key;
                        const auto bytes=castle_cache.stored_key()==castle_cache.key?castle_cache.load_stale():start_stale_castle(castle_cache);
                        if(!bytes.empty()&&show_stale_castle(bytes)){entry=machine.ctx.pc;network_rebased.store(true);}
                    } catch(const std::exception &e){std::cerr<<"Fast boot: the title waits for the arcade start-up ("<<e.what()<<")"<<std::endl;}
                }
                if(new_game_wipe)g_new_game_wipe.store(false);   // the hero may start now: the status above is the new boot's
#endif
            }
        };
        // Forgiving enemy collision hitboxes and tangential sliding (runtime/enemy_contact.h):
        // on in live play (local and online), off during deterministic replays, attract demos,
        // demo preparation and castle boot-cache preparation. GDL_ENEMY_CONTACT=0/1 overrides.
        const int enemy_contact_override=[]{
            const char *v=std::getenv("GDL_ENEMY_CONTACT");
            if(!v||!*v)return -1;
            return v[0]=='0'?0:1;
        }();
        auto update_enemy_contact=[&](bool demo_active){
            gdl_enemy_contact=enemy_contact_override>=0
                ?uint8_t(enemy_contact_override!=0)
                :uint8_t(play&&!demo_active&&!demo_prepare&&!prepare_castle&&input_replay.empty());
        };
        update_enemy_contact(false);
#ifdef GDL_HAS_SDL
        if(platform){
            input->poll_host();
            const auto wall_start=std::chrono::steady_clock::now();const uint64_t cycle_start=machine.time_cycles();
            // Diagnostic GDL_PACING_STALL="PERIOD_MS,STALL_MS".
            std::chrono::milliseconds test_stall_period{0},test_stall_length{0};
            if(const char *stall=std::getenv("GDL_PACING_STALL")) {
                unsigned period=0,length=0;
                if(std::sscanf(stall,"%u,%u",&period,&length)==2){test_stall_period=std::chrono::milliseconds(period);test_stall_length=std::chrono::milliseconds(length);}
            }
            auto test_stall_next=std::chrono::steady_clock::now()+std::chrono::seconds(20);
            // The title screen: in a session the player started, or asked for.
            const bool front_end=native_boot&&!replay&&(implicit_play||title_screen);
            const bool log_game_state=front_end||!ui_capture.empty()||!virtual_pad_styles.empty()||std::getenv("GDL_PARTY_TEST")!=nullptr;uint32_t last_game_state=~0u,last_players_in_game=~0u;float last_health[4]={NAN,NAN,NAN,NAN};
            // Vibration watch (player record fields as runtime/achievements/achievements.cpp reads them); seen=false is no baseline yet.
            struct RumbleWatch{bool seen=false;uint32_t state=0,kills=0,gens=0,gold=0,keys=0,pots=0,magic=0,runes=0,level=0,powers=0;float rage=NAN;};
            RumbleWatch rumble_watch[4];uint32_t rumble_last_game_state=0;
            uint32_t last_player_class[4]={~0u,~0u,~0u,~0u};
            if(front_end)platform->show_title();
            // Title attract (runtime/attract_director.h): only the fly-over demos, in random order, dipped
            // through black. The UI thread says when the title owns the attract; GDL_ATTRACT_DIRECTOR=0 turns it off.
            const bool attract_director_allowed=front_end&&[]{const char *v=std::getenv("GDL_ATTRACT_DIRECTOR");return !(v&&v[0]=='0');}();
            std::atomic<bool> attract_director_on{false};
            // Boot: black from the first frame (the director's curtain is clear until its first poll, which comes after the
            // window's first pictures); the director lifts it with the fade-in, or the title's tick when it never starts.
            std::atomic<bool> boot_cover{false};
            if(attract_director_allowed){gdl::attract_curtain().set(1.0f);boot_cover.store(true);}
            const bool pacing_trace=std::getenv("GDL_PACING_TRACE") != nullptr;
            uint64_t next_pacing_sample=0;
#ifdef _WIN32
            bool render_pressure=false;
            gdl::gpu::set_scene_pacing_pressure(false);
#endif
            uint64_t pacing_slips=0; // microseconds of real time given up because the game ran behind
            // Audio reserve: outside play (title, character select, journey hub, map) the pacing keeps the host audio
            // queue deeper than in play. Screen changes can slow the simulation for about half a second
            // (measured 130-175 ms lost each, build/seamless): the reserve absorbs it instead of the queue running dry.
            // The pacing steers by the measured queue: it runs the game at most 5% fast to build or rebuild the
            // reserve and at most 5% slow to shed it, which happens on the loading screen, so play starts with the
            // normal short queue (sound in step with the picture). The sound itself is never stretched or cut.
            uint64_t lead_last_elapsed=0;
            const bool lead_off=[]{const char *v=std::getenv("GDL_AUDIO_RESERVE");return v&&*v=='0';}();
            request_game_scheduling();
            auto pacing_sleep=std::make_shared<PreciseSleep>();
            gdl::CompanionExit companion_exit;
            gdl::companion_teleport::Executor companion_teleport;
            FastLoad fast_load;   // the state of the fast-loading run-ahead (see g_fast_loading_pref)
            std::chrono::steady_clock::time_point restart_deadline{};
            machine.host_poll=[&,pacing_sleep,wall_origin=wall_start,cycle_start=uint64_t(cycle_start),fast_boot_armed=false,boot_gate=gdl::AttractBootGate{},fast_boot_start=uint64_t(0),attract_director=[&]{gdl::AttractDirector d;d.trust_next=flyover_boot;return d;}()]() mutable {
                static unsigned split_wait=0;   // polls this party start has waited for split screen to end
                // A party that began during a fast boot ended it elsewhere: the next one starts its own gate and time limit
                // (with the old ones it gave up at once, and the arcade's start-up screens ran in full view).
                if(!g_fast_boot.load(std::memory_order_relaxed))fast_boot_armed=false;
                const bool party_syncing=platform->multiplayer_synchronizing();
                if(!party_syncing)split_wait=0;   // also after a start that was called off: the next one starts over
                if(party_syncing) {
                    // Split screen keeps part of its state in guest memory and takes it out at the game's next camera
                    // update: let the game reach it first (about a second at most), or this PC alone would rewrite
                    // the party's state afterwards.
                    // A party's own split state travels with its checkpoint (splitscreen::party_save): only a local
                    // split game (before the first party checkpoint) is switched off first.
                    // AI companions stay out of a party: the host's leave its game before the checkpoint is taken.
                    unsigned companions_leaving=0;
                    if(!g_online_saves_held.load()) {   // the party's first checkpoint
                        unsigned left_over=0;
                        if(const unsigned seats=input->offline_companions();seats&&!attract_demo_active&&!stale_castle&&
                           platform->multiplayer_hosting()) {
                            companions_leaving=companion_exit.step(seats,machine.time_cycles(),
                                [&](uint32_t a){return guest_word(machine,a);},[&](uint32_t a,uint32_t v){machine.write(a,4,v);});
                            left_over=companion_exit.left_over();
                        }
                        if(!companions_leaving)input->set_left_over_companions(left_over);
                    }
                    if(__atomic_load_n(&gdl_splitscreen,__ATOMIC_RELAXED)&&!gdl::splitscreen::party()&&split_wait<4000u) {
                        if(!split_wait++){gdl::splitscreen::set_enabled(false);platform->request_split_off();}
                    } else if(companions_leaving) {
                        if(!input->companions_dismissed()) {
                            platform->note_companions_leaving();
                            std::cout<<"Multiplayer: AI companions leave before the party starts"<<std::endl;
                        }
                        input->dismiss_companions(companions_leaving);
                    } else {
                        split_wait=0;
                        input->dismiss_companions(0);
                        throw gdl::Stop("network_checkpoint","party synchronization",machine.ctx.pc,0);
                    }
                } else if(companion_exit.running())   // the start was called off
                    companion_exit.finish([&](uint32_t a){return guest_word(machine,a);},[&](uint32_t a,uint32_t v){machine.write(a,4,v);});
                {
                    const bool offline_play=!party_syncing&&!attract_demo_active&&!prepare_castle&&!g_fast_boot.load(std::memory_order_relaxed)&&
                        !(platform&&(platform->multiplayer_active()||platform->multiplayer_launched()));
                    auto rd=[&](uint32_t a){return guest_word(machine,a);};
                    auto wr=[&](uint32_t a,uint32_t v){machine.write(a,4,v);};
                    auto reqs=input->take_teleports();
                    if(!offline_play) {
                        if(companion_teleport.any_active()||gdl::companion_teleport::active_mask())companion_teleport.reset(rd,wr);
                    } else {
                        for(const auto &req:reqs)companion_teleport.enqueue(req,machine.time_cycles());
                        companion_teleport.step(machine.time_cycles(),input->offline_companions(),true,rd,wr);
                    }
                }
                if(network_rebased.exchange(false)) {wall_origin=std::chrono::steady_clock::now();cycle_start=machine.time_cycles();pacing_slips=0;}
                // Online guest: stay just behind the host's ticks (a long stall is never repaid by the pacing below).
                if(const auto nudge=platform->multiplayer_take_clock_nudge_us())wall_origin-=std::chrono::microseconds(nudge);
                const auto fast_paused_for=input->wait_until_running();
                fast_load.paused_now=fast_paused_for>std::chrono::steady_clock::duration::zero();
                wall_origin+=fast_paused_for;
                if(input->stopped())return false;
                if(restart_requested.load()){
                    // A slow pause save can still be inside PassportPlayerCommit. Let it return
                    // before the board reset, with the same upper bound as closing the window.
                    if(g_new_game_wipe.load()||g_online_saves_held.load()||!gdl::console::save_busy())return false;
                    const auto now=std::chrono::steady_clock::now();
                    if(restart_deadline==std::chrono::steady_clock::time_point{})restart_deadline=now+std::chrono::seconds(4);
                    if(now>=restart_deadline){
                        std::cerr<<"Save: timed out waiting for hero commit before restart\n";
                        return false;
                    }
                }else restart_deadline={};
                // Pace modeled 250MHz CPU work independently of render/vsync.
                // Slow simulation retains its work; it never skips guest cycles.
                const uint64_t elapsed=machine.time_cycles()-cycle_start;
                platform->set_simulation_cycles(elapsed);
                input->guest_cycles.store(elapsed,std::memory_order_relaxed);
                if(g_fast_boot.load(std::memory_order_relaxed)) {
                    // Run startup unseen and unpaced; reveal only actual gameplay.
                    if(!fast_boot_armed){fast_boot_armed=true;boot_gate={};fast_boot_start=machine.ctx.cycles;}
                    if(prepare_castle&&castle_configured) {
                        const auto now=std::chrono::steady_clock::now();
                        if(now>=castle_heartbeat_next){castle_heartbeat_next=now+std::chrono::seconds(1);gdl::castle_pending_heartbeat(castle_cache.file);}
                    }
                    const uint32_t state=guest_word(machine,kAttractStateAddress);
                    const auto next_step=state==kAttractCredits?guest_word(machine,0x80201708u):UINT32_MAX;
                    if(next_step<18&&guest_word(machine,0x8012F7A4u+next_step*8u)==0x8001) {
                        uint32_t steps[18];
                        for(uint32_t i=0;i<18;++i)steps[i]=guest_word(machine,0x8012F7A4u+i*8u);
                        const auto load_step=gdl::fast_boot_load_step(state,next_step,steps,18);
                        if(load_step!=UINT32_MAX)machine.write(0x80201708u,4,load_step);
                    }
                    const bool attract_ready=boot_gate.ready(state,guest_word(machine,0x8021CC00u),guest_word(machine,0x8021CC94u),guest_word(machine,0x8021CCF4u),machine.ctx.cycles);
                    if(attract_ready&&capture_castle){capture_castle=false;throw gdl::Stop("castle_checkpoint","first castle gameplay",machine.ctx.pc,0);}
                    if(prepare_flyovers&&(flyover_started||attract_ready)) {
                        // The fly-over preparer: steer the unseen attract to each demo realm in turn.
                        flyover_started=true;
                        const auto rd=[&](uint32_t a){return guest_word(machine,a);};
                        const auto wr=[&](uint32_t a,uint32_t v){machine.write(a,4,v);};
                        if(!flyover_todo_known) {
                            flyover_todo_known=true;flyover_target_start=machine.ctx.cycles;
                            // Only the realms whose checkpoint for these saves is still missing: a preparer that a
                            // closed game cut short (background_children_stop) left the ones it finished, and the next
                            // one used to make them all again in a random order, redoing finished realms, so quick quits
                            // could keep the set from ever completing (2026-12-17 saves: two preparers cut short after
                            // two realms each, three realms still for older saves). One 72-byte header read per realm.
                            for(int i=0;i<int(gdl::AttractDirector::kRealmCount);++i)
                                if(gdl::AttractDirector::demo_realm(i)&&gdl::AttractDirector::realm_open(rd,i)&&
                                   (size_t(i)>=flyover_caches.size()||flyover_caches[size_t(i)].stored_key()!=castle_cache.key))
                                    flyover_director.prepare_mask|=1u<<i;
                        }
                        if(!flyover_director.prepare_mask) {
                            if(flyover_incomplete)throw gdl::Stop("flyover_incomplete","fly-over checkpoints incomplete",machine.ctx.pc,0);
                            throw gdl::Stop("flyover_done","fly-over checkpoints ready",machine.ctx.pc,0);
                        }
                        flyover_director.poll(true,false,rd,wr);
                        if(flyover_director.prepared){flyover_target=flyover_director.shown_realm;throw gdl::Stop("flyover_checkpoint","fly-over ready",machine.ctx.pc,0);}
                        if(flyover_director.prepare_failed||machine.ctx.cycles-flyover_target_start>240ull*250000000ull) {
                            int stalled=-1;
                            if(flyover_director.intended_realm>=0&&((flyover_director.prepare_mask>>flyover_director.intended_realm)&1u))
                                stalled=flyover_director.intended_realm;
                            else if(flyover_director.shown_realm>=0&&((flyover_director.prepare_mask>>flyover_director.shown_realm)&1u))
                                stalled=flyover_director.shown_realm;
                            else {
                                for(int i=0;i<int(gdl::AttractDirector::kRealmCount);++i)
                                    if((flyover_director.prepare_mask>>i)&1u){stalled=i;break;}
                            }
                            if(stalled>=0)flyover_director.prepare_mask&=~(1u<<stalled);
                            else flyover_director.prepare_mask=0;
                            flyover_director.prepare_failed=false;
                            flyover_director.leave_armed=false;
                            flyover_director.intended_realm=-1;
                            flyover_target_start=machine.ctx.cycles;
                            flyover_incomplete=true;
                            std::cout<<"Fast boot: fly-over checkpoint stalled for realm "<<stalled<<" (remaining mask 0x"
                                     <<std::hex<<flyover_director.prepare_mask<<std::dec<<")"<<std::endl;
                        }
                    }
                    else if(attract_ready||machine.ctx.cycles-fast_boot_start>180ull*250000000ull) {
                        if(prepare_castle)throw gdl::Stop("castle_timeout","castle gameplay did not qualify",machine.ctx.pc,0);
                        platform->set_game_status(game_status(machine,false));
                        g_fast_boot.store(false);fast_boot_armed=false;
                        wall_origin=std::chrono::steady_clock::now()-std::chrono::nanoseconds(elapsed*4);
                        std::cout<<"Fast boot: start-up screens skipped, real time from game time "<<double(machine.ctx.cycles)/250000000.0
                                 <<" s ("<<(attract_ready?"first attract gameplay":"time limit")<<"), "<<since_start()<<" ms after program start"<<std::endl;
                    }
                }
                else if(g_unpaced_until&&elapsed<g_unpaced_until) {
                    wall_origin=std::chrono::steady_clock::now()-std::chrono::nanoseconds(elapsed*4);   // pacing starts on time
                }
                else if(!demo_prepare&&!g_unpaced&&elapsed<=uint64_t(INT64_MAX)/4){
                    // Fast loading: a level-load screen with nothing to hear runs ahead of real time. The pacing origin is
                    // re-anchored at every poll (as fast boot does), so ending needs no catch-up and no slowdown.
                    const uint32_t gs_now=guest_word(machine,0x8021CC00u);
                    if(g_fast_loading_log&&gs_now!=fast_load.log_state) {
                        auto &act=g_dcs_activity;
                        if(fast_load.log_state==FastLoad::kLoadingState||fast_load.log_state==0x400Eu||fast_load.log_state==0x400Bu)
                            std::cout<<"Load state 0x"<<std::hex<<fast_load.log_state<<std::dec<<" lasted "<<double(elapsed-fast_load.log_state_cycles)/250e6<<" game s; DCS blocks "<<act.log_blocks<<" with sound "<<act.log_loud_blocks<<", peak "<<act.log_peak<<", silent "<<act.quiet_us/1000<<" ms at its end"<<std::endl;
                        if(g_fast_loading_log)std::cout<<"Load state 0x"<<std::hex<<gs_now<<std::dec<<" begins at game time "<<double(elapsed)/250e6<<" s, wall "<<since_start()<<" ms; DCS silent for "<<act.quiet_us/1000<<" ms"<<std::endl;
                        if(fast_load.log_state==FastLoad::kLoadingState){std::cout<<"Load state 0x400d gate, polls: run-ahead "<<fast_load.why_polls[0]<<", not allowed "<<fast_load.why_polls[1]<<", movie shown "<<fast_load.why_polls[3]<<", DCS not silent "<<fast_load.why_polls[4]<<", sound call "<<fast_load.why_polls[5]<<", host voice "<<fast_load.why_polls[6]<<std::endl;for(auto &n:fast_load.why_polls)n=0;}
                        act.log_peak=0;act.log_blocks=act.log_loud_blocks=0;
                        fast_load.log_state=gs_now;fast_load.log_state_cycles=elapsed;
                    }
                    // Input replays (tests, benchmarks) keep the arcade's timing unless GDL_FAST_LOADING=1 asks for it.
                    const bool fast_loading_allowed=g_fast_loading_env!=0&&(g_fast_loading_env==1||(g_fast_loading_pref.load(std::memory_order_relaxed)&&input_replay.empty()))&&!attract_demo_active&&!prepare_castle&&
                        !platform->multiplayer_active()&&!platform->multiplayer_launched()&&!platform->multiplayer_synchronizing();
                    fast_load.allowed=fast_loading_allowed;
                    if(fast_loading_allowed&&!fast_load.paused_now&&gs_now==FastLoad::kLoadingState)fast_load_skip(machine);
                    // A frame the game has not finished for six fields while no level is being played: a synchronous load.
                    const int32_t frame_vbl=int32_t(guest_word(machine,0x8021CBF4u));   // G_VBL_AT_LAST_FRAME (-1 after a load)
                    const bool load_stall=(gs_now&0xC000u)==0x4000u&&gs_now!=0x400Fu&&frame_vbl!=-1&&int32_t(guest_word(machine,0x8021CC94u))-frame_vbl>=6;
                    const bool fast_loading_run=fast_load.decide(gs_now,fast_loading_allowed,int32_t(guest_word(machine,0x801923D8u))==1,load_stall);
                    if(fast_loading_run) {
                        if(!fast_load.on){fast_load.begin(machine.ctx.cycles);
#ifdef _WIN32
                            gdl::gpu::set_scene_pacing_pressure(false);render_pressure=false;
#endif
                        }
                        wall_origin=std::chrono::steady_clock::now()-std::chrono::nanoseconds(elapsed*4);
                        lead_last_elapsed=elapsed;
                    }
                    else {
                    if(fast_load.on){fast_load.end(machine.ctx.cycles,"load finished");wall_origin=std::chrono::steady_clock::now()-std::chrono::nanoseconds(elapsed*4);lead_last_elapsed=elapsed;}
                    {
                        const uint32_t gs=gs_now;
                        const bool offline=!platform->multiplayer_active();
                        const bool reserve=!lead_off&&gs!=0x400Fu&&gs!=0x400Du&&gs!=0x400Bu&&offline;
                        platform->set_audio_reserve_ms(reserve?gdl::menu_reserve_ms:0.0);
                        const uint64_t passed=elapsed>=lead_last_elapsed?std::min<uint64_t>(elapsed-lead_last_elapsed,62500000ull):0ull;lead_last_elapsed=elapsed;   // elapsed restarts after a network rebase: no unsigned wrap
                        const double queue=lead_off?-1.0:platform->audio_queue_ms();
                        if(queue>=0.0) {
                            const double rate=gdl::audio_pacing_adjustment(queue,reserve,offline);
                            wall_origin+=std::chrono::nanoseconds(int64_t(double(passed)*4.0*rate));
                        }
                    }
                    for(;;){
                        wall_origin+=input->wait_until_running();
                        if(input->stopped())return false;
                        const auto deadline=wall_origin+std::chrono::nanoseconds(elapsed*4);
                        const auto remaining=deadline-std::chrono::steady_clock::now();
#ifdef _WIN32
                        const auto pressure_threshold = render_pressure ? std::chrono::milliseconds(-2) : std::chrono::milliseconds(-8);
                        const bool late = remaining < pressure_threshold;
                        if (late != render_pressure) {
                            render_pressure = late;
                            gdl::gpu::set_scene_pacing_pressure(late);
                        }
#endif
                        if(remaining<=std::chrono::steady_clock::duration::zero()) {
                            // Behind real time. Work is never skipped, but a long deficit is
                            // not repaid by running fast afterwards: that would burst audio
                            // and gameplay above 100% speed after a disk/level load. Keep at
                            // most 35 ms of debt (one frame); the audio queue's smooth DRC
                            // absorbs the rest seamlessly.
                            const auto behind=-remaining;const auto allowed=std::chrono::milliseconds(35);
                            if(behind>allowed) {
                                const auto given_up=std::chrono::duration_cast<std::chrono::steady_clock::duration>(behind-allowed);
                                wall_origin+=given_up;
                                pacing_slips+=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(given_up).count());
                            }
                            break;
                        }
                        // At most 2 ms per wait, so a pause or stop request is seen promptly.
                        pacing_sleep->sleep(std::min<std::chrono::steady_clock::duration>(remaining,std::chrono::milliseconds(2)));
                    }
                    }   // not fast loading
                }
                gdl::graphics::scanout_run_ahead.store(fast_load.on||g_fast_boot.load(std::memory_order_relaxed),std::memory_order_relaxed);
                if(pacing_trace && elapsed>=next_pacing_sample) {
                    const auto seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-wall_start).count();
                    std::printf("PACING %.6f %llu 0x%04X %llu\n",seconds,
                        static_cast<unsigned long long>(elapsed),guest_word(machine,0x8021CC00u),
                        static_cast<unsigned long long>(pacing_slips));
                    next_pacing_sample=elapsed+250000000ull;
                }
                update_enemy_contact(attract_demo_active);
                if(!prepare_castle&&!attract_demo_active&&!g_online_saves_held.load())play_saves.periodic(machine);
                // GDL_LOG_STREAMS=1: each music stream path the game hands its sound driver (G_GS_PATH_BUF), with game time.
                if(log_streams) {
                    const size_t o=0x8022BA50u&0x1FFFFFFFu;std::string path;
                    for(size_t i=0;i<48&&o+i<machine.ram.size()&&machine.ram[o+i];++i)path+=char(machine.ram[o+i]);
                    const uint32_t on=guest_word(machine,0x80154230u),busy=guest_word(machine,0x801540C8u);
                    if(path!=last_stream_path||on!=last_stream_on||busy!=last_stream_busy){last_stream_path=path;last_stream_on=on;last_stream_busy=busy;
                        std::cout<<"Stream "<<path<<" on="<<on<<" busy="<<busy<<" at game time "<<double(machine.ctx.cycles)/250e6<<" s"<<std::endl;}
                }
                if(replay_ckpt_next<replay_ckpts.size()&&machine.ctx.cycles-replay->origin_cycle()>=replay_ckpts[replay_ckpt_next].first)
                    throw gdl::Stop("replay_checkpoint","benchmark checkpoint",machine.ctx.pc,0);
                if(demo_prepare) {
                    const uint64_t at=machine.ctx.cycles;
                    if(!demo_prepare_saved&&at>=demo_prepare_spec.show_from)throw gdl::Stop("attract_demo_checkpoint","attract demo start",machine.ctx.pc,0);
                    if(demo_prepare_saved&&at>=demo_prepare_next&&at<demo_prepare_spec.show_to) {
                        demo_prepare_trace.push_back(gdl::attract_demo_sample([&](uint32_t a){return guest_word(machine,a);}));
                        while(demo_prepare_next<=at)demo_prepare_next+=gdl::kAttractDemoTraceStep;
                    }
                    if(at>=demo_prepare_spec.show_to)throw gdl::Stop("attract_demo_prepared","attract demo end",machine.ctx.pc,0);
                }
                if(attract_demo_active&&stale_castle) {
                    // The preparer's checkpoint for the current saves (checked every 50 ms): the real machine takes over.
                    const auto now=std::chrono::steady_clock::now();
                    if(now>=stale_next_check) {
                        stale_next_check=now+std::chrono::milliseconds(50);
                        if(castle_cache.stored_key()==castle_cache.key)throw gdl::Stop("stale_castle_ready","start-up for the current saves finished",machine.ctx.pc,0);
                        if(now>=stale_deadline||!gdl::castle_pending_active(castle_cache.file,castle_cache.key)||
                           gdl::castle_pending_quiet_seconds(castle_cache.file)>gdl::kCastlePendingQuietLimit)
                            throw gdl::Stop(castle_cache.stored_key()==castle_cache.key?"stale_castle_ready":"stale_castle_failed","background start-up ended",machine.ctx.pc,0);
                    }
                } else if(attract_demo_active) {
                    if(!attract_director_on.load(std::memory_order_relaxed))throw gdl::Stop("attract_demo_leave","the title took over",machine.ctx.pc,0);
                    if(demo_play.poll(gdl::attract_curtain(),machine.ctx.cycles,guest_word(machine,0x8021CC94u),[&](uint32_t a){return guest_word(machine,a);}))
                        throw gdl::Stop("attract_demo_leave","attract demo over",machine.ctx.pc,0);
                } else if(attract_director_allowed&&!(platform&&(platform->multiplayer_active()||platform->multiplayer_launched()||platform->multiplayer_synchronizing()))) {   // the flag below comes from the UI thread and can be a frame old
                    const bool showing=attract_director_on.load(std::memory_order_relaxed);
                    const bool booting=g_fast_boot.load(std::memory_order_relaxed);
                    if(attract_demos_scan.valid()&&attract_demos_scan.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
                        try {attract_demos=attract_demos_scan.get();}
                        catch(const std::exception &e){std::cerr<<"Attract demo runs unavailable: "<<e.what()<<'\n';}
                    }
                    if(showing&&!booting&&queued_demo<0&&!attract_demos.empty()) {
                        queued_demo=std::uniform_int_distribution<int>(0,int(attract_demos.size())-1)(attract_director.rng);
                        if(attract_demos.size()>1&&queued_demo==attract_demo_last)
                            queued_demo=(queued_demo+1)%int(attract_demos.size());
                        try {next_demo=std::async(std::launch::async,read_demo,attract_demos[queued_demo]);}
                        catch(const std::system_error&) {} // synchronous fallback on thread exhaustion
                    }
                    if(!showing&&queued_demo>=0&&(!next_demo.valid()||
                       next_demo.wait_for(std::chrono::seconds(0))==std::future_status::ready)) {
                        next_demo={};queued_demo=-1;
                    }
                    attract_director.poll(showing,booting,
                        [&](uint32_t a){return guest_word(machine,a);},[&](uint32_t a,uint32_t v){machine.write(a,4,v);},
                        [&]{
                            // Random demo run, never the one just shown while there is another.
                            if(queued_demo<0)return false;
                            if(next_demo.valid()&&next_demo.wait_for(std::chrono::seconds(0))!=std::future_status::ready)
                                return false; // continue the normal fly-over rather than stall on I/O
                            attract_demo_pending=queued_demo;queued_demo=-1;return true;
                        });
                    if(attract_demo_pending>=0)throw gdl::Stop("attract_demo_enter","attract demo run",machine.ctx.pc,0);
                }
                {
                    // A demo run is the attract to the front end: its game is nobody's (no saves, heroes or achievements).
                    const uint32_t status=attract_demo_active?attract_status_hold:game_status(machine,g_fast_boot.load(std::memory_order_relaxed),platform->multiplayer_active()?input->left_over_companions():0u);
                    platform->set_game_status(status);
                    {
                        // Player slot on the select screen (LB / RB, profile_play.h move_player): each record's state, who
                        // is in the game or told to wait, and whether the select screen is up. Read only.
                        uint32_t packed=0;
                        if(!attract_demo_active) {
                            for(unsigned p=0;p<4;++p)packed|=(std::min(guest_word(machine,0x8021E3F0u+p*0x964u+0xC8u),15u))<<(4u*p);
                            packed|=(guest_word(machine,0x8021CC44u)&0xFu)<<16|(guest_word(machine,0x8021CC20u)&0xFu)<<20;
                            if(guest_word(machine,0x8021CC00u)==0x400Au&&gdl_profile_no_timers)packed|=gdl::Platform::SelectScreenUp;
                        }
                        platform->set_select_players(packed);
                    }
                    // HD movies (runtime/movie_playback.h): which movie frame the game shows. Read only.
                    const gdl::MovieShown movie=gdl::read_movie_shown([&](uint32_t a){return guest_word(machine,a);},machine.ctx.cycles);
                    // Not during a start-up nobody sees: its movies would only be decoded in HD for nothing.
                    platform->set_movie_shown(g_fast_boot.load(std::memory_order_relaxed)?gdl::MovieShown{}:movie);
                    gdl::outfits::poll(machine.ram.data(),machine.ram.size());
                    if(!attract_demo_active)hero_roster_poll(machine);   // hero panels / saved-hero cards (read only)
                    gdl::achievements::tracker().set_player_mask(platform->local_human_seats());
                    gdl::achievements::tracker().set_character_cheat(gdl_cheat_unlock_characters!=0);
                    if(play&&!attract_demo_active)gdl::achievements::tracker().poll([&](uint32_t a){return guest_word(machine,a);});   // read only
                    if(play&&!attract_demo_active)gdl::kill_sound_tracker().poll([&](uint32_t a){return guest_word(machine,a);});      // read only
                    hide_attract_extras(machine,g_hide_attract_extras.load(std::memory_order_relaxed)&&
                        !(platform->multiplayer_active()||platform->multiplayer_launched()||platform->multiplayer_synchronizing()));
                    // Off again once no party runs; on from the first poll of one (the checkpoint handler holds it earlier).
                    hold_widescreen_gameplay(machine,platform->multiplayer_active()||platform->multiplayer_launched()||platform->multiplayer_synchronizing());
                    if(!(platform->multiplayer_active()||platform->multiplayer_launched()||platform->multiplayer_synchronizing()))gdl_hardware_set_party_video(0);
                    if(play&&!attract_demo_active)lock_cabinet_volume(machine);   // play only: tests and replays keep the arcade's CMOS volume
                    if(play&&!attract_demo_active)silence_insert_coins_voice(machine);
                    if(play&&!attract_demo_active)retitle_insert_coins_text(machine);
                    if(play&&!attract_demo_active&&!prepare_castle&&input_replay.empty()&&!(platform->multiplayer_active()||platform->multiplayer_launched()||platform->multiplayer_synchronizing()))hold_map_for_announcer(machine,fast_load.allowed);
                    if(play&&!attract_demo_active&&!prepare_castle){
                        // Keep boot checkpoints, scripted replays and network boards free of local profile overrides.
                        if(input_replay.empty()&&!g_fast_boot.load(std::memory_order_relaxed)&&board_started(machine)&&
                           !g_online_saves_held.load()&&!platform->multiplayer_active()&&!platform->multiplayer_launched()&&
                           !platform->multiplayer_synchronizing()&&guest_word(machine,gdl::console::kGameState)!=0x8009u)
                            arcade_options.apply({machine.ram.data(),machine.ram.size()},g_console_style.arcade);
                        console_play_poll(machine,play_saves,platform.get(),movie);
                    }
                    // split screen is local only and ends with its game: an online party (also opened from the pause menu, which
                    // main never sees) or the attract demo after a game over switches it off
                    if(gdl::splitscreen::party()&&!(platform->multiplayer_active()||platform->multiplayer_launched()||platform->multiplayer_synchronizing())){
                        gdl::splitscreen::party_end();platform->request_split_off();   // the party is over: this PC alone again
                        std::cout<<"Split screen off: party ended"<<std::endl;
                    }
                    if(gdl::splitscreen::enabled()&&!gdl::splitscreen::party()&&(attract_demo_active||platform->multiplayer_active()||platform->multiplayer_launched()||platform->multiplayer_synchronizing())){
                        gdl::splitscreen::set_enabled(false);platform->request_split_off();   // simulation thread: the UI thread applies it
                        std::cout<<"Split screen off: "<<(attract_demo_active?"attract demo":"online party")<<std::endl;
                    }
                    if(play)gdl::boss_pace::apply(machine.ram.data(),machine.ram.size(),attract_demo_active||prepare_castle?uint8_t(0):g_console_style.boss_pace);   // demos keep the arcade table
                    if(play&&!prepare_castle) {
                        // Named heroes (docs/save_game.md). A party keeps every rule the same on every PC: the time
                        // limits stay, and only this PC's own seat goes into its save.
                        const bool online=platform->multiplayer_active()||platform->multiplayer_launched();
                        if(online&&!attract_demo_active&&!g_online_saves_held.load())hold_local_saves(machine,play_saves);
                        gdl_profile_hooks=uint8_t(!attract_demo_active);
                        gdl_profile_no_timers=uint8_t(!attract_demo_active);
                        g_players_joined.store(guest_word(machine,0x8021CC44u)&0xFu,std::memory_order_relaxed);
                        // Disconnect can drop the service flags before the local board has been restored.
                        // Never treat the other party members as local heroes during that gap.
                        // The network thread can end the party between two of these calls, and then the seat reads as player 1
                        // (the host's): the seat counts only while the party is still up after it was read.
                        const unsigned own=1u<<(platform->multiplayer_local_player()&3u);
                        const bool still_online=platform->multiplayer_active()||platform->multiplayer_launched();
                        if(!attract_demo_active&&(online?still_online:!g_online_saves_held.load()))
                            profile_capture(machine,online?own:0xFu);
                    }
                    const uint32_t state=guest_word(machine,0x8021CC00u);
                    if(log_game_state&&state!=last_game_state){last_game_state=state;std::cout<<"Game state 0x"<<std::hex<<state<<std::dec<<" at game time "<<double(machine.ctx.cycles)/250000000.0<<" s"<<std::endl;}
                    const uint32_t in_game=guest_word(machine,0x8021CC44u)&0xFu;
                    // Vibration (setting pN_rumble): a playing character's health (player record +0x758, float;
                    // docs/game_state_map.md) dropping by more than its slow drain is a hit. Read only.
                    for(unsigned p=0;p<4;++p){
                        const uint32_t base=0x8021E3F0u+p*0x964u;
                        uint32_t bits=guest_word(machine,base+0x758u);float health;std::memcpy(&health,&bits,4);
                        const bool playing=!attract_demo_active&&((in_game>>p)&1u)&&guest_word(machine,base+0xC8u)==1u&&(state&0xC000u)==0x4000u;
                        if(playing&&std::isfinite(health)&&std::isfinite(last_health[p])&&last_health[p]-health>=2.0f){
                            const float hit=std::min(1.0f,(last_health[p]-health)/40.0f);
                            // Short crisp taps for chip damage, a heavier low motor for big hits.
                            platform->rumble(int(p),0.18f+0.82f*hit,0.36f+0.39f*hit,unsigned(48+210*hit*hit));
                        }
                        // Food: health rising by a meal (40..160) while alive.
                        if(playing&&std::isfinite(health)&&std::isfinite(last_health[p])&&health-last_health[p]>=40.0f&&health-last_health[p]<=160.0f)
                            platform->rumble(int(p),0.15f,0.35f,120,gdl::Platform::RumblePickup);
                        last_health[p]=playing?health:NAN;
                        {
                            // Every other event: counters and states of the player record (docs/game_state_map.md section 2,
                            // achievements.cpp P_*). Gains count only from one alive sample to the next, so a saved hero
                            // loading or counters resetting between levels plays nothing.
                            RumbleWatch &w=rumble_watch[p];
                            const uint32_t pstate=guest_word(machine,base+0xC8u);
                            const bool present=!attract_demo_active&&((in_game>>p)&1u)&&pstate!=0&&(state&0xC000u)==0x4000u;
                            if(!present){w=RumbleWatch{};}
                            else {
                                const uint32_t kills=guest_word(machine,base+0x1CCu),gens=guest_word(machine,base+0x1D0u),gold=guest_word(machine,base+0x1D4u),
                                               keys=guest_word(machine,base+0x1D8u),pots=guest_word(machine,base+0x1DCu),magic=guest_word(machine,base+0x778u),
                                               runes=uint32_t(std::bitset<13>(guest_word(machine,base+0x7B8u)&0x1FFFu).count()),level=guest_word(machine,base+0x7A0u);
                                uint32_t powers=0;
                                for(unsigned i=0;i<10;++i){const uint32_t b=guest_word(machine,base+0x108u+i*16u);float secs;std::memcpy(&secs,&b,4);if(std::isfinite(secs)&&secs>0.5f)powers|=1u<<i;}
                                if(w.seen) {
                                    const bool alive=pstate==1u&&w.state==1u;
                                    auto gained=[&](uint32_t now_v,uint32_t last){return alive&&now_v>last&&now_v-last<5000u?now_v-last:0u;};
                                    if(w.state==1u&&(pstate==10u||pstate==11u))platform->rumble(int(p),1.0f,0.8f,650,gdl::Platform::RumbleHit);       // died / fell
                                    if((w.state==10u||w.state==11u)&&pstate==1u)platform->rumble(int(p),0.25f,0.5f,180,gdl::Platform::RumbleHit);     // revived
                                    if(const uint32_t k=gained(kills,w.kills))platform->rumble(int(p),std::min(0.6f,0.12f+0.08f*float(k)),0.45f,60,gdl::Platform::RumbleCombat);
                                    if(gained(gens,w.gens))platform->rumble(int(p),0.7f,0.55f,240,gdl::Platform::RumbleCombat);
                                    if(alive&&magic<w.magic&&w.magic-magic<=2u)platform->rumble(int(p),1.0f,1.0f,550,gdl::Platform::RumbleCombat); // magic potion blast
                                    if(gained(gold,w.gold))platform->rumble(int(p),0.0f,0.3f,45,gdl::Platform::RumblePickup);
                                    if(gained(keys,w.keys))platform->rumble(int(p),0.1f,0.45f,80,gdl::Platform::RumblePickup);
                                    if(gained(pots,w.pots))platform->rumble(int(p),0.2f,0.5f,100,gdl::Platform::RumblePickup);
                                    if(alive&&(powers&~w.powers))platform->rumble(int(p),0.2f,0.55f,150,gdl::Platform::RumblePickup);
                                    if(alive&&runes>w.runes)platform->rumble(int(p),0.4f,0.6f,250,gdl::Platform::RumblePickup);
                                    if(alive&&level>w.level&&level>=1u&&level<=99u)platform->rumble(int(p),0.5f,0.7f,350,gdl::Platform::RumbleProgress);
                                }
                                {   // turbo attack: rage falling by a tier's worth (25+) at once while alive; the slow drain is far smaller
                                    uint32_t rb=guest_word(machine,base+0x75Cu);float r;std::memcpy(&r,&rb,4);
                                    if(w.seen&&pstate==1u&&w.state==1u&&std::isfinite(r)&&std::isfinite(w.rage)&&w.rage-r>=25.0f)
                                        platform->rumble(int(p),0.9f,0.9f,400,gdl::Platform::RumbleCombat);
                                    w.rage=std::isfinite(r)?r:NAN;
                                }
                                w.seen=true;w.state=pstate;w.kills=kills;w.gens=gens;w.gold=gold;w.keys=keys;w.pots=pots;w.magic=magic;w.runes=runes;w.level=level;w.powers=powers;
                            }
                        }
                    }
                    // Level complete (play -> tally 0x4011): a pulse for everyone in it, a long heavy one after a boss lair
                    // (level type 0x8021D16C 0x1E..0x28, as achievements.cpp counts bosses).
                    if(!attract_demo_active&&state==0x4011u&&rumble_last_game_state!=0x4011u&&(rumble_last_game_state&0xC000u)==0x4000u) {
                        const int type=int32_t(guest_word(machine,0x8021D16Cu));
                        const bool boss=type>=0x1E&&type<=0x28;
                        for(unsigned p=0;p<4;++p)if((in_game>>p)&1u)
                            platform->rumble(int(p),boss?1.0f:0.4f,boss?0.8f:0.6f,boss?900u:300u,gdl::Platform::RumbleProgress);
                    }
                    rumble_last_game_state=state;
                    if(log_game_state&&in_game!=last_players_in_game){last_players_in_game=in_game;std::cout<<"Players in game: mask 0x"<<std::hex<<in_game<<std::dec<<" at game time "<<double(machine.ctx.cycles)/250000000.0<<" s"<<std::endl;}
                    // Character class (+0x08) and state (+0xC8) of each joined player (read only; docs/cheats.md checks).
                    for(unsigned p=0;log_game_state&&p<4;++p){
                        const uint32_t base=0x8021E3F0u+p*0x964u;
                        const uint32_t who=((in_game>>p)&1u)?(guest_word(machine,base+0xC8u)<<8)|(guest_word(machine,base+0x08u)&0xFFu):~0u;
                        if(who==last_player_class[p])continue;
                        last_player_class[p]=who;
                        if(who!=~0u){std::ostringstream line;line<<"Player "<<p+1<<" state "<<(who>>8)<<" class "<<(who&0xFFu)<<" at game time "<<double(machine.ctx.cycles)/250000000.0<<" s\n";std::cout<<line.str()<<std::flush;}
                    }
                }
                if(test_stall_period.count()&&std::chrono::steady_clock::now()>=test_stall_next) {
                    // GDL_PACING_STALL: a deliberate hitch of the simulation thread, to
                    // measure how host audio rides through stalls of a known length.
                    std::this_thread::sleep_for(test_stall_length);
                    test_stall_next=std::chrono::steady_clock::now()+test_stall_period;
                }
                const bool polled=input->poll_guest(machine,g_fast_boot.load(std::memory_order_relaxed)&&
                    (guest_word(machine,0x8021CC94u)%12u)<6u&&
                    gdl::skip_attract_intro(guest_word(machine,kAttractStateAddress),guest_word(machine,0x8021D048u)!=0));
                // companion_leaving: an AI team-mate set to Off, or all of them before a party starts.
                if(polled)retire_unseated_heroes(machine,std::uint16_t((platform->multiplayer_active()?input->unseated_players():0u)|input->companion_leaving()));
                if(polled)if(const auto tick=input->state_check_tick();tick&&platform->multiplayer_active()) {
                    // In-session divergence check: every peer is at the same instruction with the same guest state
                    // here (the first host poll of this tick), or the party is no longer playing one game.
                    const auto fnv=[](std::uint64_t hash,const void *data,size_t size){
                        const auto *bytes=static_cast<const uint8_t*>(data);
                        for(size_t i=0;i<size;++i){hash^=bytes[i];hash*=1099511628211ull;}
                        return hash;
                    };
                    const std::uint64_t exec_words[3]={std::uint64_t(machine.ctx.pc),std::uint64_t(machine.ctx.instructions),std::uint64_t(machine.ctx.cycles)};
                    std::uint64_t exec_hash=fnv(14695981039346656037ull,exec_words,sizeof exec_words);
                    {   // CPU registers: a register-only split shows here before it reaches memory. Count and Random
                        // (cp0 9 and 1) are brought up to date lazily, and FCSR's sticky flags live in the host's
                        // MXCSR until read: those are left out.
                        const auto &c=machine.ctx;
                        exec_hash=fnv(exec_hash,c.regs,sizeof c.regs);exec_hash=fnv(exec_hash,c.fregs,sizeof c.fregs);
                        const std::uint64_t words[3]={c.hi,c.lo,std::uint64_t(c.fcr31&0x01000F83u)};
                        exec_hash=fnv(exec_hash,words,sizeof words);exec_hash=fnv(exec_hash,c.fcc,sizeof c.fcc);
                        for(unsigned r=0;r<32;++r)if(r!=1&&r!=9)exec_hash=fnv(exec_hash,&c.cp0[r],sizeof c.cp0[r]);
                    }
                    // The game's own state: the game-state words (state, players in the game, ...) and the four
                    // player records (position, health, action, inventory; docs/game_state_map.md).
                    std::uint64_t game_hash=14695981039346656037ull;
                    for(const auto &[from,size]:{std::pair<size_t,size_t>{0x21CC00u,0x100u},std::pair<size_t,size_t>{0x21E3F0u,4u*0x964u}})
                        if(from+size<=machine.ram.size())game_hash=fnv(game_hash,machine.ram.data()+from,size);
                    // The whole guest memory, eight bytes at a step (about a millisecond a second): what the two
                    // narrow hashes cannot see (enemies, the random seed, level state).
                    std::uint64_t ram_hash=0x9E3779B97F4A7C15ull;
                    {
                        const uint8_t *bytes=machine.ram.data();const size_t words=machine.ram.size()/8u;
                        for(size_t i=0;i<words;++i){std::uint64_t w;std::memcpy(&w,bytes+i*8u,8);ram_hash=(ram_hash^w)*0x100000001B3ull;ram_hash^=ram_hash>>32;}
                    }
                    gdl::net::report_state_hash(*tick,exec_hash,game_hash,ram_hash);
                    static unsigned dump_count=0;   // one file per timeline (checkpoint) of this run
                    if(static const char *dump=std::getenv("GDL_PARTY_TEST_DUMP");dump&&*dump&&*tick==std::strtoull(dump,nullptr,10)) {
                        // party test: the raw memory at one tick, to diff two PCs (GDL_PARTY_TEST_DUMP=TICK, file in the save folder)
                        const auto file=std::filesystem::temp_directory_path()/("gdl_party_ram_"+std::to_string(*tick)+"_"+std::to_string(platform->multiplayer_local_player())+"_"+std::to_string(dump_count++)+".bin");
                        std::ofstream(file,std::ios::binary).write(reinterpret_cast<const char*>(machine.ram.data()),std::streamsize(machine.ram.size()));
                        std::cout<<"Party test: memory of tick "<<*tick<<" written to "<<file.string()<<std::endl;
                    }
                }
                return polled;
            };
            // Front end actions for the host (UI thread): Start Game and Add
            // Health as inputs, Exit to Menu as a board reset; --ui-capture.
            bool start_waiting=false,game_seen=false,couch_start=false;
            bool hero_start=false;   // player 1's named hero is being started: the title stays black until the character select
            // Start Game / Add Health chosen while an attract demo run plays: held until the attract state is back,
            // because the recorded inputs own the cabinet ports until then.
            gdl::FrontEndAction held_action=gdl::FrontEndAction::None;
            std::chrono::steady_clock::time_point couch_started{};
            // The save (docs/save_game.md): the save screen shown (keyboard, hero list, New Game question) and the hero
            // player 1 starts with once the attract is free.
            std::shared_ptr<gdl::ProfileScreen> profile_screen;
            std::string pending_start;
            bool profile_split=false;
            bool erase_pending=false;   // New Game over a save: the erase waits for the new hero's name
            uint64_t continue_generation=0;
            const auto show_profile=[&](std::shared_ptr<gdl::ProfileScreen> screen){
                screen->set_sound_hook([&](gdl::UiSound sound){platform->play_ui_sound(sound);});
                profile_screen=screen;platform->show_screen(std::move(screen));
            };
            // A slot plays this hero: its initials and code are entered for it, its name shown. A hero whose block came
            // back from a party brings that progress into the game here (save_profile.h "pending").
            const auto seat_hero=[](int slot,const gdl::profile::Hero &hero){
                gdl::profile_play::Seat seat;seat.name=hero.name;seat.initials=hero.initials;seat.code=hero.code;
                if(gdl::profile::valid_block(hero.block)){seat.inject=hero.block;seat.inject_found=hero.pending;}
                gdl::profile_play::set_seat(slot,seat);
                std::cout<<"Save: player "<<slot+1<<" plays "<<hero.name<<" ("<<hero.initials<<" "<<hero.code<<")"<<(hero.pending?", bringing in progress made in a party":"")<<std::endl;
            };
            const auto erase_and_restart=[&]{
                g_new_game_wipe.store(true);input->cancel_injection();start_waiting=false;pending_start.clear();
                restart_requested.store(true);game_seen=false;
            };
            struct Capture {const char *name;bool done=false;std::chrono::steady_clock::time_point since{};};
            std::array<Capture,5> captures{{{"title"},{"pause"},{"confirm"},{"options_from_pause"},{"options_from_title"}}};
            // --ui-capture: transition mid-frames and title slot states (couch join).
            struct PhaseCapture {const char *name,*phase;float from,to;bool done=false;};
            std::array<PhaseCapture,8> phase_captures{{{"boot_lift","lift",0.35f,0.65f},{"start_black","start_black",0.45f,0.7f},
                {"title_in_game","start_lift",0.5f,1.0f},
                {"title_joining","start_hold",0.0f,1.0f},{"start_lift","start_lift",0.2f,0.5f},{"pause_enter","enter",0.3f,0.7f},
                {"pause_leave","leave",0.3f,0.7f},{"exit_black","exit_black",0.35f,0.7f}}};
            const auto front_end_tick=[&]{
                const uint32_t status=platform->game_status();
                const bool start_ready=platform->front_end_start_black();
                const bool director_on=attract_director_allowed&&platform->front_end_screen()==gdl::FrontEndScreen::Title&&!start_waiting&&
                    !(held_action!=gdl::FrontEndAction::None&&start_ready)&&!(!pending_start.empty()&&start_ready)&&!profile_screen&&
                    !platform->screen_active()&&!platform->multiplayer_active()&&!platform->multiplayer_launched()&&!platform->multiplayer_synchronizing();
                attract_director_on.store(director_on,std::memory_order_relaxed);
                // The boot black belongs to the director once it runs; left before it ever did (a start, a join): release it.
                if(boot_cover.load(std::memory_order_relaxed)&&(director_on||platform->front_end_screen()!=gdl::FrontEndScreen::Title)) {
                    boot_cover.store(false);
                    if(!director_on)gdl::attract_curtain().fade_to(0.0f,gdl::AttractDirector::kRelease);
                }
                if(platform->take_multiplayer_launch()) {
                    input->cancel_injection();
                    platform->hide_front_end();
                    if(input->request_start(int(platform->multiplayer_local_player()),true))
                        std::cout<<"Multiplayer: starting as player "<<platform->multiplayer_local_player()+1<<std::endl;
                }
                gdl::FrontEndAction action=held_action!=gdl::FrontEndAction::None?held_action:platform->take_front_end_action();
                held_action=gdl::FrontEndAction::None;
                if(attract_demo_live.load()&&(action==gdl::FrontEndAction::StartGame||action==gdl::FrontEndAction::BuyHealth)){
                    held_action=action;action=gdl::FrontEndAction::None;
                    if(platform->front_end_start_black())attract_director_on.store(false);
                }
                // Player 1 is already being started: a press that reaches the title meanwhile chooses nothing.
                if((start_waiting||!pending_start.empty())&&(action==gdl::FrontEndAction::Continue||action==gdl::FrontEndAction::ContinueSplit||action==gdl::FrontEndAction::NewGame||action==gdl::FrontEndAction::LoadGame||
                    action==gdl::FrontEndAction::NewSplit||action==gdl::FrontEndAction::LoadSplit))
                    action=gdl::FrontEndAction::None;
                switch(action) {
                case gdl::FrontEndAction::StartGame:{
                    // Couch join: every slot claimed on the title joins with its own coin and START.
                    const auto joins=platform->take_title_joins();
                    if(joins.empty()){
                        if(input->request_start(0,true)){start_waiting=true;couch_start=false;std::cout<<"Front end: Start Game"<<std::endl;}
                    }else for(const auto &join:joins){
                        if(input->queue_start(join.slot)){
                            if(!start_waiting||!couch_start)couch_started=std::chrono::steady_clock::now();
                            start_waiting=true;couch_start=true;
                            std::cout<<"Front end: Start Game for player "<<join.slot+1<<(join.keyboard?" (keyboard)":" (controller)")<<std::endl;
                        }
                    }
                    break;
                }
                case gdl::FrontEndAction::BuyHealth:{
                    const int buy_p=platform->front_end_player();
                    platform->hide_front_end();
                    if(input->request_start(buy_p,false))std::cout<<"Front end: Add Health for player "<<buy_p+1<<std::endl;
                    break;
                }
                case gdl::FrontEndAction::Continue:
                case gdl::FrontEndAction::ContinueSplit:
                    if(const auto hero=gdl::profile::last()){
                        // split screen is a run-time choice of this session (not saved); never online
                        const bool split=action==gdl::FrontEndAction::ContinueSplit&&!platform->multiplayer_active();
                        gdl::splitscreen::set_enabled(split);platform->set_split_mode(split);
                        pending_start=hero->name;platform->hold_title_start(true);
                        std::cout<<"Front end: Continue"<<(split?" (Splitscreen)":"")<<" as "<<hero->name<<std::endl;
                    }
                    break;
                case gdl::FrontEndAction::NewSplit:
                case gdl::FrontEndAction::NewGame:{
                    // New Game adds a saved game under the name typed; the other saved games stay (Load Game lists them and
                    // deletes one at a time). Only saves from before named heroes are forgotten, once a name is committed.
                    if(play_saves.active()&&g_saves_before_profile&&!gdl::profile::has_save())erase_pending=true;
                    profile_split=action==gdl::FrontEndAction::NewSplit;
                    show_profile(gdl::ProfileScreen::keyboard(0,gdl::ProfilePurpose::NewGame,{},erase_pending));
                    break;
                }
                case gdl::FrontEndAction::LoadSplit:
                case gdl::FrontEndAction::LoadGame:
                    profile_split=action==gdl::FrontEndAction::LoadSplit;
                    show_profile(gdl::ProfileScreen::list(0,gdl::ProfilePurpose::Load));break;
                case gdl::FrontEndAction::ChangeHero:show_profile(gdl::ProfileScreen::list(0,gdl::ProfilePurpose::Online));break;
                case gdl::FrontEndAction::Multiplayer:
                    gdl::splitscreen::set_enabled(false);platform->set_split_mode(false);   // never online
                    // The lobby needs a hero (the party's name for this player): name one first.
                    show_profile(gdl::ProfileScreen::keyboard(0,gdl::ProfilePurpose::Online));
                    break;
                case gdl::FrontEndAction::ExitToMenu:
                    gdl::splitscreen::set_enabled(false);platform->set_split_mode(false);
                    std::cout<<"Front end: Exit to Menu confirmed; the board restarts"<<std::endl;
                    pending_start.clear(); // simulation thread clears seats after the final capture
                    input->cancel_injection();start_waiting=false;
                    restart_requested.store(true);game_seen=false;
                    platform->show_title();
                    break;
                default:break;
                }
                // After a game the arcade returns to its attract sequence; the
                // title screen comes back with it.
                if(platform->front_end_screen()==gdl::FrontEndScreen::Title)game_seen=false;
                else if(status&gdl::Platform::StatusGameRunning)game_seen=true;
                else if(game_seen&&front_end&&!platform->multiplayer_launched()&&(status&gdl::Platform::StatusAttractReady)&&platform->front_end_screen()==gdl::FrontEndScreen::None&&!platform->settings_open()) {
                    game_seen=false;std::cout<<"Front end: the game ended; back to the title"<<std::endl;platform->show_title();
                    if(!platform->multiplayer_active())gdl::profile_play::clear_seats();
                }
                // A party's game over: the session lives on, so the party gets its lobby (roster, Back to game, Leave)
                // where single player gets the title.
                else if(game_seen&&front_end&&platform->multiplayer_launched()&&!platform->multiplayer_synchronizing()&&(status&gdl::Platform::StatusAttractReady)&&
                        platform->front_end_screen()==gdl::FrontEndScreen::None&&!platform->settings_open()&&!platform->screen_active()) {
                    game_seen=false;std::cout<<"Front end: the party's game ended; back to the lobby"<<std::endl;platform->open_multiplayer_screen();
                }
                platform->set_title_join_progress(input->joining_player());
                // ---- The save (docs/save_game.md).
                if(const uint64_t g=gdl::profile::generation();g!=continue_generation) {
                    continue_generation=g;
                    const auto hero=gdl::profile::last();
                    platform->set_title_continue(hero?hero->name:std::string());
                }
                if(profile_screen&&profile_screen->done()) {
                    const gdl::ProfileResult r=profile_screen->result();
                    profile_screen.reset();input->join_screen_open.store(false);
                    using K=gdl::ProfileResult::Kind;
                    if(r.kind==K::Erase) {
                        erase_pending=true;   // nothing is erased until the new hero's name is committed
                        std::cout<<"Front end: New Game - player 1 names a new hero; the save is erased once the name is committed"<<std::endl;
                        show_profile(gdl::ProfileScreen::keyboard(0,gdl::ProfilePurpose::NewGame,{},true));
                    } else if(r.kind==K::Hero) {
                        if(r.purpose==gdl::ProfilePurpose::Load||r.purpose==gdl::ProfilePurpose::NewGame){
                            const bool split=profile_split&&!platform->multiplayer_active();
                            gdl::splitscreen::set_enabled(split);platform->set_split_mode(split);
                        }
                        std::cout<<"Front end: "<<r.name<<(r.created?" made":" chosen")<<" for player "<<r.player+1<<std::endl;
                        if(r.purpose==gdl::ProfilePurpose::Join) {
                            if(const auto hero=gdl::profile::find(r.name)) {
                                seat_hero(r.player,*hero);gdl::profile::touch(hero->name,false);   // played now; Continue stays player 1's
                                if(!input->queue_start(r.player))std::cout<<"Front end: player "<<r.player+1<<" is already being pressed in"<<std::endl;
                            }
                        } else if(r.purpose==gdl::ProfilePurpose::Online) {
                            gdl::profile::touch(r.name);platform->open_multiplayer_screen();
                        } else if(erase_pending&&r.purpose==gdl::ProfilePurpose::NewGame) {
                            erase_pending=false;g_saves_before_profile=false;g_new_game_hero=r.name;
                            erase_and_restart();pending_start=r.name;platform->hold_title_start(true);
                            std::cout<<"Front end: New Game - the save is erased for "<<r.name<<std::endl;
                        } else {pending_start=r.name;platform->hold_title_start(true);}
                    } else if(r.kind==K::Cancel) {
                        if(erase_pending&&r.purpose==gdl::ProfilePurpose::NewGame){erase_pending=false;std::cout<<"Front end: New Game cancelled; the save is kept"<<std::endl;}
                        else if(r.purpose==gdl::ProfilePurpose::Join)std::cout<<"Front end: player "<<r.player+1<<" did not join"<<std::endl;
                        else if(r.purpose==gdl::ProfilePurpose::Online&&gdl::profile::last())platform->open_multiplayer_screen();   // hero kept: back to the lobby
                    }
                }
                // Players 2-4 (and a player 1 whose hero is not known) press Start in the game: the game holds still while
                // they choose a hero; then they join with it as on the cabinet.
                if(!profile_screen&&!platform->screen_active()&&!platform->settings_open()&&platform->front_end_screen()==gdl::FrontEndScreen::None)
                if(const int p=input->next_join_ask();p>=0) {
                    std::vector<std::string> busy;
                    for(int q=0;q<4;++q)if(q!=p)if(auto n=gdl::profile_play::seat_name(q);!n.empty())busy.push_back(n);
                    bool free_hero=false;
                    for(const auto &h:gdl::profile::heroes())if(std::find(busy.begin(),busy.end(),h.name)==busy.end()){free_hero=true;break;}
                    show_profile(free_hero?gdl::ProfileScreen::list(p,gdl::ProfilePurpose::Join,busy):gdl::ProfileScreen::keyboard(p,gdl::ProfilePurpose::Join,busy));
                    input->join_screen_open.store(true);
                    std::cout<<"Front end: player "<<p+1<<" pressed Start; the game waits while they choose a hero"<<std::endl;
                }
                // Player 1's hero is chosen: the game starts with it once the title has faded to black (and after an attract demo run gives the ports back).
                if(!pending_start.empty()&&platform->front_end_start_black()&&!profile_screen&&!attract_demo_live.load()&&!g_new_game_wipe.load()&&!restart_requested.load()) {
                    if(const auto hero=gdl::profile::find(pending_start);!hero) {
                        std::cout<<"Front end: hero "<<pending_start<<" is not in the save; nothing started"<<std::endl;
                        pending_start.clear();platform->hold_title_start(false);
                    } else if(!input->join_busy()) {
                        gdl::profile_play::clear_seats();
                        seat_hero(0,*hero);gdl::profile::touch(hero->name);
                        if(input->request_start(0,true)){start_waiting=true;couch_start=false;hero_start=true;std::cout<<"Front end: Start Game as "<<hero->name<<std::endl;}
                        else{platform->hold_title_start(false);gdl::profile_play::clear_seat(0);}   // no game starts: the seat must not let player 1 join without a hero choice
                        pending_start.clear();
                    }
                }
                for(const int player:input->take_failed_joins()){
                    platform->release_title_join(player);
                    // Never leave the player in an attract whose coin and START are the title's: bring the title back.
                    if(platform->front_end_screen()==gdl::FrontEndScreen::None&&!(status&gdl::Platform::StatusGameRunning)&&!platform->multiplayer_active())
                        platform->show_title();
                    platform->set_front_end_status("Player "+std::to_string(player+1)+" could not join: the arcade took no credit.");
                }
                if(start_waiting&&couch_start) {
                    // Couch join: the title (black, with the player slots) stays until the arcade's
                    // own screens are there, then it lifts; later players still join as on the cabinet.
                    const bool shown=(status&gdl::Platform::StatusValid)&&(status&gdl::Platform::StatusGameRunning);
                    const bool overdue=std::chrono::steady_clock::now()-couch_started>std::chrono::seconds(15);
                    if(platform->front_end_screen()!=gdl::FrontEndScreen::Title)start_waiting=false;
                    else if(shown||overdue){platform->hide_front_end();start_waiting=false;
                        std::cout<<"Front end: the arcade's screens are up; the title lifts"<<(overdue&&!shown?" (time limit)":"")<<std::endl;}
                    else if(!input->join_busy())start_waiting=false; // every join was given up: the title is back
                }else if(start_waiting&&hero_start) {
                    // A named hero (New Game, Continue, Load Game): the title stays black through the board's boot and the
                    // START, and lifts only on the game's own screen (the initials and password are entered by the seat,
                    // so that is the character select). A start given up brings the title back (failed joins above).
                    const bool shown=(status&gdl::Platform::StatusValid)&&(status&gdl::Platform::StatusGameRunning);
                    if(platform->front_end_screen()!=gdl::FrontEndScreen::Title){start_waiting=false;hero_start=false;}
                    else if(shown){platform->hide_front_end();start_waiting=false;hero_start=false;std::cout<<"Front end: the character select is up; the title lifts"<<std::endl;}
                    else if(!input->join_busy()){platform->hold_title_start(false);start_waiting=false;hero_start=false;}
                }else if(start_waiting) {
                    // The title stays up until the arcade can take the start.
                    if(status&gdl::Platform::StatusAttractReady){platform->hide_front_end();start_waiting=false;}
                    else platform->set_front_end_status("Starting as soon as the arcade is ready...");
                }
                if(ui_capture.empty())return;
                const auto now=std::chrono::steady_clock::now();
                // --ui-capture: each save screen once it has been up for a moment (docs/save_game.md).
                {
                    static std::shared_ptr<gdl::ProfileScreen> seen;static std::chrono::steady_clock::time_point since;static int shots=0;
                    if(profile_screen!=seen){seen=profile_screen;since=now;}
                    else if(seen&&shots<6&&now-since>std::chrono::milliseconds(900)) {
                        platform->request_capture((std::filesystem::path(ui_capture)/("ui_profile_"+std::to_string(shots++)+".ppm")).string());
                        since=now+std::chrono::hours(1);
                    }
                }
                const auto screen=platform->front_end_screen();
                const bool options=platform->settings_open();
                const bool want[5]={screen==gdl::FrontEndScreen::Title&&!options&&(status&gdl::Platform::StatusAttractReady),
                    screen==gdl::FrontEndScreen::Pause&&!options&&!platform->front_end_confirming(),
                    screen==gdl::FrontEndScreen::Pause&&!options&&platform->front_end_confirming(),
                    screen==gdl::FrontEndScreen::Pause&&options,screen==gdl::FrontEndScreen::Title&&options};
                for(size_t i=0;i<captures.size();++i) {
                    auto &c=captures[i];
                    if(c.done)continue;
                    if(!want[i]){c.since={};continue;}
                    if(c.since==std::chrono::steady_clock::time_point{})c.since=now;
                    if(now-c.since>=std::chrono::milliseconds(i==0?2500:900)){c.done=true;platform->request_capture((std::filesystem::path(ui_capture)/(std::string("ui_")+c.name+".ppm")).string());}
                }
                {
                    float progress=0;const std::string phase=platform->front_end_transition(&progress);
                    for(auto &c:phase_captures) {
                        // The joining slots: late in the fade to black or once it is black.
                        const bool joining_shot=std::string(c.name)=="title_joining"&&phase=="start_black"&&progress>=0.5f;
                        if(c.done||(!joining_shot&&(phase!=c.phase||progress<c.from||progress>c.to)))continue;
                        // The pause entrance is the pause menu's; the title's entrance is not wanted here.
                        if(std::string(c.name)=="pause_enter"&&screen!=gdl::FrontEndScreen::Pause)continue;
                        if(std::string(c.name)=="title_joining"){
                            const auto slots=platform->title_join_slots();
                            if(std::none_of(slots.begin(),slots.end(),[](const gdl::JoinSlot &x){return x.state==gdl::JoinSlotState::Joining;}))continue;
                        }
                        if(std::string(c.name)=="title_in_game"){
                            const auto slots=platform->title_join_slots();
                            if(std::none_of(slots.begin(),slots.end(),[](const gdl::JoinSlot &x){return x.state==gdl::JoinSlotState::InGame;}))continue;
                        }
                        c.done=true;platform->request_capture((std::filesystem::path(ui_capture)/(std::string("ui_")+c.name+".ppm")).string());
                    }
                }
            };
            bool players_captured=false;
            auto simulation=std::async(std::launch::async,[&]{raise_thread_priority();return run_with_board_resets();});
            bool first_picture_reported=false,probe_reported=false;
            // GDL_BOOT_PROBE_HOLD=seconds: after "menu ready" the probe keeps running that long with the window still
            // hidden (nothing is handed to the window; the presenter thread still renders), e.g. to see a background
            // Streamline start take over the swap chain and DLSS without a visible window.
            const double probe_hold=[]{const char *v=std::getenv("GDL_BOOT_PROBE_HOLD");return v?std::atof(v):0.0;}();
            std::chrono::steady_clock::time_point probe_stop_at{};
            try{
                std::string controller_assignment="?";
                uint64_t controller_revision=0;
                PreciseSleep ui_sleep;
                bool pad_assignment_reported=false;auto pad_last_event=std::chrono::steady_clock::now();
                while(simulation.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready){
                    if(pad_event_next<pad_events.size()) {
                        const uint64_t guest_ms=input->guest_cycles.load(std::memory_order_relaxed)/250000;
                        for(;pad_event_next<pad_events.size();++pad_event_next) {
                            const auto &event=pad_events[pad_event_next];
                            if(event.wall_relative?std::chrono::steady_clock::now()-pad_last_event<std::chrono::milliseconds(event.guest_ms):event.guest_ms>guest_ms)break;
                            pad_last_event=std::chrono::steady_clock::now();
                            if(event.plug) {
                                const size_t slot=size_t(event.pad);
                                if(virtual_pads.size()<=slot)virtual_pads.resize(slot+1,0);
                                if(event.plug<0&&virtual_pads[slot]){platform->detach_virtual_gamepad(virtual_pads[slot]);virtual_pads[slot]=0;}
                                else if(event.plug>0&&!virtual_pads[slot])virtual_pads[slot]=event.style=="default"?platform->attach_virtual_gamepad():platform->attach_virtual_gamepad(event.style);
                                if(slot==0)virtual_pad=virtual_pads[0];
                                std::cout<<"Virtual pad script: pad"<<slot+1<<(event.plug>0?" attached ("+event.style+")":" detached")<<" at guest ms "<<guest_ms<<"\n";continue;
                            }
                            if(!event.host.empty()){
                                try{platform->open_host_screen(event.host);}catch(const std::exception &e){std::cout<<"Host action "<<event.host<<" failed: "<<e.what()<<"\n";}
                                std::cout<<"Virtual pad script: host action "<<event.host<<" at guest ms "<<guest_ms<<"\n";continue;
                            }
                            const uint32_t target=size_t(event.pad)<virtual_pads.size()?virtual_pads[size_t(event.pad)]:virtual_pad;
                            if(!target)continue;   // that pad is unplugged (detach): its inputs go nowhere, as on the cabinet
                            if(event.axis)platform->set_virtual_axis(target,event.index,(int16_t)event.value);
                            else platform->set_virtual_button(target,event.index,event.value!=0);
                            const auto state=platform->input_diagnostics();
                            std::cout<<"Virtual pad "<<event.pad+1<<" event at guest ms "<<guest_ms<<": "<<(event.axis?"axis ":"button ")<<event.index<<" = "<<event.value
                                     <<"; window focused="<<state.focused<<" menu_open="<<state.settings_open<<" release_pending="<<state.gameplay_release_pending<<"\n";
                        }
                    }
                    input->poll_host();bool presented=false;
                    front_end_tick();
                    g_hide_attract_extras.store(front_end&&platform->title_menu_shown(),std::memory_order_relaxed);
                    gdl::hero_overlay::service(*platform);   // hero thumbnails (display only)
                    gdl::select3d::service(*platform);       // select3d hook: diagnostic pictures (GDL_SELECT3D_CAPTURE)
                    // --ui-capture: the players screen once every slot is taken.
                    if(!ui_capture.empty()&&!players_captured&&platform->players_screen_slots()=="xxxx"){
                        players_captured=true;platform->request_capture((std::filesystem::path(ui_capture)/"ui_players.ppm").string());}
                    if(const auto revision=platform->controller_revision();revision!=controller_revision){
                        // Avoid copying every controller name and serial on every input poll.
                        controller_revision=revision;
                        std::string assignment;
                        for(const auto &controller:platform->controllers())
                            assignment+="  "+controller.name+" -> "+(controller.assigned_player<0?std::string("not assigned to a player"):"player "+std::to_string(controller.assigned_player+1))+"\n";
                        if(assignment!=controller_assignment){controller_assignment=assignment;std::cout<<(assignment.empty()?std::string("Controllers: none connected; keyboard only"+std::string("\n")):"Controllers:"+std::string("\n")+assignment);}
                    }
                    if(virtual_pad&&!pad_assignment_reported) {
                        for(const auto &controller:platform->controllers())if(controller.instance_id==virtual_pad) {
                            std::cout<<"Virtual gamepad \""<<controller.name<<"\" assigned to player "<<(controller.assigned_player+1)<<"\n";pad_assignment_reported=true;
                        }
                    }
                    deliver_title_theme();
                    auto frame=video->frames.latest();
                    const bool booting=g_fast_boot.load(std::memory_order_relaxed);
                    if(boot_probe&&!probe_reported&&frame&&!booting){
                        // The moment a player's window would show the title gameplay (reveal_on_first_frame).
                        probe_reported=true;std::cout<<"Timing: menu ready "<<since_start()<<" ms after program start\n";
                        if(probe_hold>0)probe_stop_at=std::chrono::steady_clock::now()+std::chrono::milliseconds(int64_t(probe_hold*1000));
                        else input->request_stop();
                    }
                    if(probe_stop_at!=std::chrono::steady_clock::time_point{}&&std::chrono::steady_clock::now()>=probe_stop_at){
                        probe_stop_at={};std::cout<<"Timing: probe hold ended "<<since_start()<<" ms after program start\n";input->request_stop();
                    }
                    const bool probe_hidden=boot_probe&&probe_hold>0&&virtual_pad_script.empty();   // a scripted session needs its menus
                    // Headless runs present through the SDL software renderer, which needs pixels; the GPU
                    // renderer's frames carry none (the picture stays on the GPU), so show the idle screen.
                    const bool no_pixels=frame&&(!frame->width||!frame->height||uint64_t(frame->width)*frame->height!=frame->rgba.size());
                    // The hidden castle preparer has nobody to draw for: its software-drawn screens took a whole core, and the
                    // memory bandwidth, from the boot a first start is waiting for ("ready" does need its GPU pictures).
                    const bool undrawn=prepare_castle&&!prepare_graphics&&headless;
                    const auto delay=undrawn?std::chrono::steady_clock::duration(std::chrono::milliseconds(4)):platform->presentation_delay(frame.get());
                    const bool due=!undrawn&&delay==std::chrono::steady_clock::duration::zero();
                    if(undrawn){}
                    else if(frame&&headless&&no_pixels){if(!booting&&due){platform->present_idle();presented=true;}}
                    else if(frame&&!booting&&!probe_hidden&&due){
                        const bool showing_window=platform->waiting_for_first_frame();
                        platform->present_frame(frame);presented=true;
                        if(showing_window)platform->request_focus();
                        if(!first_picture_reported){first_picture_reported=true;std::cout<<"Timing: first picture "<<since_start()<<" ms after program start\n";}
                    }
                    else if(platform->waiting_for_first_frame()&&front_end&&(!frame||booting)&&!probe_hidden&&!(boot_probe&&!headless)&&
                            std::chrono::steady_clock::now()-wall_start>kHiddenStart) {
                        show_waiting_window();presented=true;
                        if(boot_probe)std::cout<<"Timing: loading screen "<<since_start()<<" ms after program start\n";
                    }
                    else if(!platform->waiting_for_first_frame()&&(!frame||booting)&&(platform->settings_open()||platform->front_end_screen()!=gdl::FrontEndScreen::None)&&due){
                        platform->present_idle();presented=true;
                    }
                    // During boot there may be no frame at all. Keep the idle
                    // poll bounded there too, even with an expired deadline.
                    if(!presented)ui_sleep.poll_wait(due?std::chrono::milliseconds(1):delay);
                }
                // The window is closing: a game thread that does not stop cannot be saved from either.
                arm_exit_deadline(30000,3,"stopping the game");
                result=simulation.get();host_pacing_slips=pacing_slips;
                // Saving and reporting; other stops may show an error box, which waits for the player.
                if(result.kind=="user_exit")arm_exit_deadline(180000,3,"saving the game");
                else g_exit_deadline_ms.store(std::numeric_limits<long long>::max());
            }catch(...){input->request_stop();arm_exit_deadline(30000,3,"stopping the game");if(simulation.valid())simulation.wait();throw;}
        }else
#endif
        result=run_with_board_resets();
        if(prepare_castle||demo_prepare){
#ifdef _WIN32
            gdl::gpu::stop_offscreen_presenter();
#endif
            arm_exit_deadline(10000,prepare_castle?(prepared_castle?0:1):(demo_prepare_ok?0:1),"the preparer's shutdown");
            return prepare_castle?(prepared_castle?0:1):(demo_prepare_ok?0:1);
        }
        // Closed while the previous castle checkpoint was still shown: nothing of that machine is the player's, and the
        // save files are already what this start read. They are left as they are.
        const bool stale_closed=stale_castle;
        if(stale_closed){std::cout<<"Play saves: closed before the start-up for the current saves finished; the save files are kept as they were"<<std::endl;attract_demo_active=false;attract_saved.clear();}
        // Closed during a demo run: the player's own machine state (saves) comes back first.
        if(attract_demo_active&&!attract_saved.empty()) {
            try{machine.load_network_state(attract_saved);}catch(const std::exception &e){std::cerr<<"Attract state restore failed: "<<e.what()<<'\n';}
            attract_demo_active=false;
        }
        if(board_resets)std::cout<<"Board resets handled: "<<board_resets<<"\n";
        const auto run_finished_ms=since_start();
        if(replay)replay->finish(input_replay_audit,outputs);
#ifdef GDL_HAS_SDL
        if(input)input->report(live_input_audit,outputs);
        if(platform) {
            const auto a=platform->audio_diagnostics();
            std::cout<<"Host pacing: "<<host_pacing_slips/1000<<" ms of real time given up beyond the 35 ms catch-up limit\n";
            std::cout<<"Host audio: device "<<(a.device_opened?"opened":"not opened")<<" at "<<a.device_rate<<" Hz x"<<a.device_channels
                     <<"; game PCM "<<a.source_rate<<" Hz; blocks="<<a.blocks<<" frames="<<a.frames<<" dropped_blocks="<<a.dropped_blocks
                     <<" dry_episodes="<<a.dry_episodes<<" dry_blocks="<<a.dry_blocks<<" silence_ms="<<a.silence_ms<<" cushion_ms="<<a.cushion_ms
                     <<" trimmed_blocks="<<a.trimmed_blocks<<" resyncs="<<a.resyncs<<" queue_ms min="<<a.min_queue_ms<<" max="<<a.max_queue_ms<<" last="<<a.last_queue_ms<<"\n";
            const auto level=gdl::host_output_level_stats();
            std::cout<<"Host audio level: boost="<<gdl::host_output_gain_db()<<" dB frames="<<level.frames<<" limited_frames="<<level.limited_frames
                     <<" peak_in="<<level.peak_in<<" peak_out="<<level.peak_out<<"\n";
            if(const auto music=gdl::host_music_stats();music.blocks)std::cout<<"Music remaster: "<<music.replaced<<" of "<<music.blocks
                     <<" blocks played from the disk's recording, locks="<<music.locks<<" losses="<<music.losses<<"\n";
        }
#endif
        if(dsp_profiler){dsp_profiler->save(dsp_profile,outputs);std::cout<<"Saved scalar DSP diagnostic profile: "<<dsp_profile<<"\n";}
        if(options.mame_drc_hotspots)std::cout<<"MAME DRC hotspot matches="<<machine.hotspot_matches
            <<" charged_hits="<<machine.hotspot_charged_hits<<" extra_cycles="<<machine.hotspot_extra_cycles
            <<" pending_extra_cycles="<<machine.pending_hotspot_cycles<<"\n";
        if(audio)audio->finish();
        if(audio&&audio->capture){audio->capture->finish();std::cout<<"Captured "<<audio->capture->frames()<<" real DCS frames in "<<audio->capture->records()<<" rate-labelled blocks: "<<audio_capture<<"\n";}
        if(!frame_capture.empty()){
            if(video->frames.save_last(frame_capture,&outputs))std::cout<<"Saved actual GPU scanout: "<<frame_capture<<"\n";
            else std::cout<<"No GPU frame was produced; no frame image was created\n";
        }
        if(gallery) {
            const auto images=gallery->save(frame_gallery,&outputs);
            std::cout<<"Frame gallery: "<<images.size()<<" retained from "<<gallery->seen()<<" actual scanouts; first/every "
                     <<gdl::FrameGallery::every_frames<<" frames; limit "<<gdl::FrameGallery::max_frames<<" frames, "
                     <<gallery->byte_limit()<<" bytes; retained frame data "<<gallery->retained_bytes()
                     <<" bytes; selected frames omitted at limits "<<gallery->skipped()<<"\n";
            for(const auto &image:images)std::cout<<"Saved actual GPU gallery scanout: "<<image<<" + "<<image<<".json\n";
        }
        gdl_video_diagnostics gpu{};
        if(gdl_hardware_video_diagnostics(&gpu))std::cout<<"GPU actual frames="<<gpu.frames<<" draws="<<gpu.draws<<" swaps="<<gpu.swaps<<" packets="<<gpu.packets
            <<" timing="<<(gpu.timing_configured?"configured":"unconfigured")<<" dimensions="<<gpu.width<<'x'<<gpu.height<<"\n";
#ifdef GDL_HAS_SDL
        // The first disk-overlay save of a process takes about 10 s; the player
        // has already closed the window, so take it off the screen meanwhile.
        if(platform&&play_saves.active()){platform->hide();platform->pump();}
#endif
        if(play_saves.active()&&!g_online_saves_held.load()&&!stale_closed)profile_capture(machine,0xFu);
        const bool profile_saved=gdl::profile::flush();
        play_saves.flush(machine);   // background writes of this session are on disk before the final, synchronous ones
        if(castle_write.valid())castle_write.wait();
        if(play_saves.active())std::cout<<"Play saves: "<<play_saves.writes<<" periodic writes during the session; writing final state\n";
        // A party's machine state is the host's, not this PC's save (docs/save_game.md): it is never written over it.
        const bool party_state=g_online_saves_held.load()||stale_closed;
        if(party_state&&!stale_closed)std::cout<<"Play saves: a party ran last; this PC's save files are kept as they were"<<std::endl;
        if(!disk_overlay.empty()&&!party_state){machine.save_disk_overlay(disk_overlay);std::cout<<"Saved completed disk-sector writes to overlay: "<<disk_overlay<<"\n";}
        if(!save_nvram.empty()&&!party_state){machine.save_nvram_image(save_nvram);std::cout<<"Saved CMOS image: "<<save_nvram<<"\n";}
        if(!save_pic_nvram.empty()&&!party_state){machine.save_pic_nvram_image(save_pic_nvram);std::cout<<"Saved PIC2 NVRAM: "<<save_pic_nvram<<"\n";}
        if(!profile_saved)throw std::runtime_error("Could not save hero progress. Check the save folder and free space.");
        // Nothing is left running once the game is closed: no checkpoint preparer is started here (the next start
        // after a played session boots the arcade start-up and stores its own castle checkpoint), and one started
        // earlier in this session is ended.
        gdl::background_children_stop();
        std::cout<<"STOP "<<result.kind<<": "<<result.message<<"\nPC=0x"<<std::hex<<result.pc<<" address=0x"<<result.address
                 <<" status=0x"<<machine.ctx.cp0[12]<<" cause=0x"<<machine.ctx.cp0[13]<<" EPC=0x"<<machine.ctx.cp0[14]
                 <<std::dec<<" instructions="<<result.instructions<<" cycles="<<result.cycles<<"\n";
        std::cout<<"Exact idle batches="<<machine.idle_batches<<" iterations="<<machine.idle_iterations
                 <<" instructions="<<machine.idle_instructions<<"\n";
        std::cout<<"Exact idle runner entries="<<machine.idle_runner_entries
                 <<" instructions="<<machine.idle_runner_instructions<<"\n";
        std::cout<<"Exact quiet instruction hooks="<<machine.quiet_hook_instructions<<"\n";
        std::cout<<"Fast block instructions="<<machine.quiet_state.fast_instructions<<" blocks="<<machine.quiet_state.fast_blocks
                 <<" refusals="<<machine.quiet_state.fast_refusals<<" cold="<<machine.quiet_state.cold_accesses<<"\n";
        std::cout<<"Exact arithmetic prefixes="<<machine.arithmetic_prefixes
                 <<" attempts="<<machine.arithmetic_prefix_attempts
                 <<" instructions="<<machine.arithmetic_prefix_instructions<<"\n";
        if(!snapshot.empty()){machine.save_snapshot(snapshot);std::cout<<"Snapshot: "<<snapshot<<"\n";}
        std::cout<<"Timing: saving and reporting took "<<since_start()-run_finished_ms<<" ms after the game stopped\n";
#ifdef GDL_HAS_SDL
        if(platform){
            if(result.kind!="user_exit"){auto frame=video->frames.latest();if(frame&&!(headless&&(!frame->width||!frame->height||uint64_t(frame->width)*frame->height!=frame->rgba.size())))platform->present_frame(frame);}
            const auto presentation=platform->presentation_diagnostics();
            std::cout<<"Host presentation count="<<presentation.presentations<<" texture_uploads="<<presentation.texture_uploads<<" (independent of guest simulation)\n";
#ifdef _WIN32
            gdl::gpu::stop_offscreen_presenter();   // before static destruction (docs/benchmark1.md)
#endif
            platform->title("GDL bring-up: "+result.kind);platform->pump();
            if(play&&!std::getenv("GDL_NO_MESSAGE_BOX")&&!std::getenv("RECOMPLAUNCHER")&&result.kind!="user_exit"&&result.kind!="halted"&&result.kind!="cycle_slice"&&result.kind!="instruction_budget") {
                std::ostringstream text;
                text<<"The game stopped: "<<result.kind<<"\n"<<result.message<<"\n\nPC 0x"<<std::hex<<result.pc<<", address 0x"<<result.address;
                gdl::Platform::show_error("Gauntlet Dark Legacy",text.str());
            }
        }
#endif
        // Everything the player keeps is written; what is left is tearing down threads, the window and the GPU.
        arm_exit_deadline(10000,result.kind=="halted"||result.kind=="user_exit"?0:2,"the shutdown");
        return result.kind=="halted"||result.kind=="user_exit"?0:2;
    }catch(const std::exception&e){
        std::cerr<<"ERROR: "<<e.what()<<"\n";
        gdl::background_children_stop();
        // The box waits for the player: a deadline armed while the game was stopping or saving would end the process
        // (and the message) under it. main() arms the next one.
        g_exit_deadline_ms.store(std::numeric_limits<long long>::max());
#ifdef GDL_HAS_SDL
        if(error_box&&!std::getenv("GDL_NO_MESSAGE_BOX")&&!std::getenv("RECOMPLAUNCHER"))gdl::Platform::show_error("Gauntlet Dark Legacy",e.what());
#endif
        return 1;
    }
}
}
