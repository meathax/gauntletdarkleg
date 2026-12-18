// SPDX-License-Identifier: BSD-3-Clause
// NEC VRC5074 register/timer model for the GDL native host.
// Register/IRQ behavior derived from MAME vrc5074.cpp (Aaron Giles, Ted Green).
// See THIRD_PARTY_NOTICES.md. Unsupported transfers fail explicitly.
#include <cstdio>
#include <cstdlib>
#include "hardware.h"
#include "state_archive.h"
#include "ide.h"
#include "vegas_io.h"
#include "ioasic.h"
#include "dcs2.h"
#include "voodoo_device.h"
#include "voodoo_raster.h"
#include "uart16550.h"
#include <memory>
#include <string>
#include <filesystem>
#include <array>
#include <algorithm>
#include <deque>
#include <stdexcept>
#include <optional>
#include <vector>
namespace {
constexpr uint32_t Base=0x1fa00000u;
constexpr unsigned IC=0x88/4,IS=0x90/4,CLR=0xa0/4,TB=0x1c0/4;
std::array<uint32_t,128> regs{};
// Bumped whenever the CPU-side window registers (CS2..CS8 configs, PCI windows
// 0/1) may have changed: write_reg, reset, capture load, checkpoint restore.
// The decoded window table below is a pure function of those registers.
uint64_t decode_generation=1;
std::array<uint64_t,4> remain{};
std::unique_ptr<gdl::Uart16550> uart;
std::deque<char> output;
uint16_t pending=0;
uint8_t lines=0;
// Cached derived Nile routing only; device clocks and pending sources remain live.
bool routing_valid=false;
uint16_t routed_pending=0;
uint64_t routed_controls=0;
// Only intervals proven to contain no device event may be deferred. MMIO and
// callbacks always observe materialized clocks, and event-bearing caller slices
// retain the original whole-board ordering below.
uint64_t deferred_ticks=0,quiet_remaining=0;
bool quiet_valid=false;
unsigned advance_depth=0,access_depth=0;
// Per-device lazy delivery of the quiet prefix. deferred_ticks is the length
// of the prefix since every device was last at the same time; applied[d] is
// how much of it device d has consumed. Inside a proved quiet prefix no device
// raises an event or callback, so delivering it to each device commutes and a
// bus access only has to bring the devices it touches up to date.
// bound[d] is the cached end of device d's own quiet interval as a position in
// the prefix (applied[d] + its quiet_bus_ticks() when computed). It stays
// valid until that device is accessed, called back or advanced with events.
enum Device:unsigned {DevUart,DevIde,DevVegas,DevIoasic,DevDcs,DevVoodoo,DevTimers,DeviceCount};
constexpr uint32_t AllDevices=(1u<<DeviceCount)-1;
constexpr uint32_t device_bit(Device d){return 1u<<d;}
std::array<uint64_t,DeviceCount> applied{},bound{};
uint32_t bound_valid=0;
// Set only while a top-level bus access publishes the CPU clock before it
// touches any device: board state is then still the idle between-access state.
bool entering_access=false;
unsigned catchup_depth=0;
uint32_t callback_generation=0;
const char* error="";
std::string error_detail;
std::unique_ptr<gdl::IdeController> ide;
std::unique_ptr<gdl::Dcs2> dcs;
struct NativeDcsSubmission {
    gdl_native_dcs_completion callback; void* opaque;
    std::deque<uint16_t> words;
};
std::deque<NativeDcsSubmission> native_dcs_completions;
bool dispatching_dcs_completion=false;
bool pending_dcs_completion=false;
bool pumping_dcs_submission=false;
std::unique_ptr<gdl::graphics::VoodooDevice> voodoo;
bool party_video=false;   // gdl_hardware_set_party_video
unsigned host_render_workers=0,host_anisotropy=1;
bool voodoo_pci_irq=false;
void (*frame_callback)(const uint32_t*,uint32_t,uint32_t,uint64_t,uint64_t,uint64_t,void*)=nullptr;
void* frame_opaque=nullptr;
void (*frame_take_callback)(void*,uint32_t,uint32_t,uint64_t,uint64_t,uint64_t,void*)=nullptr;
void* frame_take_opaque=nullptr;
void (*pcm_callback)(const int16_t*,size_t,uint32_t,uint32_t,void*)=nullptr;
void* pcm_opaque=nullptr;
void (*stem_callback)(const int16_t*,const int16_t* const*,unsigned,size_t,uint32_t,uint32_t,void*)=nullptr;
void* stem_opaque=nullptr;
std::vector<uint8_t> stem_roles_wanted;
void (*dcs_instruction_callback)(uint16_t,uint32_t,void*)=nullptr;
void* dcs_instruction_opaque=nullptr;
void (*dma_callback)(uint32_t,size_t,void*)=nullptr;
void* dma_opaque=nullptr;
gdl::VegasIo vegas_io({2000,1,1,7,0,0,0},100000000);
gdl::PicClock pic_base_time{2000,1,1,7,0,0,0};
gdl::Pic2Seed reference_pic_seed(){
    // Explicit profile captured from pinned MAME :ioasic 0/m_data. Source and
    // original capture: docs/ioasic_backend.md, build/reference/device_items/.
    gdl::Pic2Seed seed{{{0xb8,0x89,0x03,0x1f,0xb1,0xcb,0x0f,0xa2,
        0x34,0x9a,0x1c,0xfc,0xf2,0xbe,0,0}},pic_base_time,80,{}};
    seed.nvram.fill(0xff);return seed;
}
gdl::Ioasic ioasic(reference_pic_seed());
gdl::GauntdlInputs default_inputs;
uint32_t (*input_callback)(unsigned,void*)=nullptr;
uint16_t (*sio_input_callback)(unsigned,void*)=nullptr;
void* sio_input_opaque=nullptr;
void* input_opaque=nullptr;
void (*cpu_wait_callback)(uint32_t,void*)=nullptr;
void* cpu_wait_opaque=nullptr;
void (*cpu_observe_callback)(void*)=nullptr;
void* cpu_observe_opaque=nullptr;
bool observing_cpu=false;
void (*reset_callback)(unsigned,bool,void*)=nullptr;
void* reset_opaque=nullptr;
std::array<std::array<uint32_t,64>,3> pci{};
std::array<uint32_t,2> sdram_target{};
constexpr unsigned IdeSizes[5]={8,4,8,4,16};
constexpr uint32_t IdeLegacy[4]={0x1f0,0x3f4,0x170,0x374};
// GDL_DCS_LOCKSTEP=1 keeps the sound DSP on the previous lock-step schedule
// (diagnostic baseline). Results are identical either way.
const bool dcs_run_ahead=std::getenv("GDL_DCS_LOCKSTEP")==nullptr;
// Counters of a detached sound board, so the exit report still has them.
gdl::Dcs2::Stats retired_dcs_stats;
bool retired_dcs_valid=false;
void retire_dcs_stats(){if(dcs){retired_dcs_stats=dcs->stats();retired_dcs_valid=true;}}
// Diagnostic counters for the board clock. Printed at exit with GDL_CLOCK_STATS=1.
struct ClockStats {
    uint64_t accesses=0,access_nile=0,access_ide=0,access_voodoo=0,access_config=0;
    uint64_t cs6_ioasic=0,cs6_fifo=0;
    std::array<uint64_t,9> access_cs{};
    uint64_t flushes=0,flush_ticks=0,events=0,event_ticks=0,zero_advances=0;
    uint64_t quiet_builds=0;
    std::array<uint64_t,6> limiter{};          // vegas, dcs, uart, ide, voodoo, timers
    std::array<uint64_t,20> quiet_log2{};      // bucket = bit width of the quiet window
    std::array<uint64_t,6> short_limiter{};    // same split, windows under 64 bus ticks only
    // Why an advance could not be deferred: nested in a device callback or
    // bus access, interrupt routing not yet derived, or longer than the
    // window (split by the device that bounded that window).
    uint64_t event_nested=0,event_routing=0;
    // Lazy delivery: full and targeted synchronisations that had work to do,
    // single-device deliveries, and callbacks raised while a device was only
    // consuming a quiet prefix (must stay zero by the definition of quiet).
    uint64_t sync_full=0,sync_targeted=0,device_deliveries=0,catchup_callbacks=0;
    uint64_t targeted_voodoo=0,targeted_vegas=0,targeted_ioasic=0,bound_queries=0;
    std::array<uint64_t,6> event_limiter{};
    unsigned last_limiter=0;
    bool enabled=std::getenv("GDL_CLOCK_STATS")!=nullptr;
    ~ClockStats(){
        if(!enabled)return;
        std::fprintf(stderr,"CLOCK accesses=%llu nile=%llu ide=%llu voodoo=%llu config=%llu",
            (unsigned long long)accesses,(unsigned long long)access_nile,(unsigned long long)access_ide,
            (unsigned long long)access_voodoo,(unsigned long long)access_config);
        for(unsigned c=2;c<9;++c)std::fprintf(stderr," cs%u=%llu",c,(unsigned long long)access_cs[c]);
        std::fprintf(stderr,"\nCLOCK flushes=%llu flush_ticks=%llu events=%llu event_ticks=%llu zero_advances=%llu quiet_builds=%llu\n",
            (unsigned long long)flushes,(unsigned long long)flush_ticks,(unsigned long long)events,
            (unsigned long long)event_ticks,(unsigned long long)zero_advances,(unsigned long long)quiet_builds);
        static const char* names[6]={"vegas","dcs","uart","ide","voodoo","timers"};
        std::fprintf(stderr,"CLOCK limiter");
        for(unsigned i=0;i<6;++i)std::fprintf(stderr," %s=%llu",names[i],(unsigned long long)limiter[i]);
        std::fprintf(stderr,"\nCLOCK lazy sync_full=%llu sync_targeted=%llu device_deliveries=%llu bound_queries=%llu "
            "catchup_callbacks=%llu access_voodoo_only=%llu access_vegas_only=%llu access_sound_group=%llu",
            (unsigned long long)sync_full,(unsigned long long)sync_targeted,(unsigned long long)device_deliveries,
            (unsigned long long)bound_queries,(unsigned long long)catchup_callbacks,(unsigned long long)targeted_voodoo,
            (unsigned long long)targeted_vegas,(unsigned long long)targeted_ioasic);
        std::fprintf(stderr,"\nCLOCK short_limiter");
        for(unsigned i=0;i<6;++i)std::fprintf(stderr," %s=%llu",names[i],(unsigned long long)short_limiter[i]);
        std::fprintf(stderr,"\nCLOCK event_cause nested=%llu routing=%llu",
            (unsigned long long)event_nested,(unsigned long long)event_routing);
        for(unsigned i=0;i<6;++i)std::fprintf(stderr," %s=%llu",names[i],(unsigned long long)event_limiter[i]);
        std::fprintf(stderr,"\nCLOCK quiet_bits");
        for(unsigned i=0;i<20;++i)std::fprintf(stderr," %u:%llu",i,(unsigned long long)quiet_log2[i]);
        std::fprintf(stderr,"\n");
        if(!dcs&&!retired_dcs_valid)return;
        const gdl::Dcs2::Stats& d=dcs?dcs->stats():retired_dcs_stats;
        const auto n=[](uint64_t value){return (unsigned long long)value;};
        std::fprintf(stderr,"DCS run_ahead=%d cs6_ioasic=%llu cs6_fifo=%llu\n",int(dcs_run_ahead),n(cs6_ioasic),n(cs6_fifo));
        std::fprintf(stderr,"DCS host data_writes=%llu (hle=%llu) data_reads=%llu (empty=%llu) acks=%llu status_reads=%llu "
            "reset_asserts=%llu reset_releases=%llu fifo_notifies=%llu fifo_words=%llu\n",
            n(d.host_data_writes),n(d.host_data_writes_hle),n(d.host_data_reads),n(d.host_empty_reads),n(d.host_acks),
            n(d.host_status_reads),n(d.host_reset_asserts),n(d.host_reset_releases),n(d.host_fifo_notifies),n(d.host_fifo_words));
        std::fprintf(stderr,"DCS dsp output_writes=%llu input_reads=%llu input_acks=%llu control_writes=%llu control_reads=%llu "
            "status_reads=%llu fifo_reads=%llu sdrc_reads=%llu sdrc_writes=%llu register_reads=%llu register_writes=%llu "
            "poll_reads=%llu poll_writes=%llu program_writes=%llu sport_transmits=%llu timer_enables=%llu\n",
            n(d.dsp_output_writes),n(d.dsp_input_reads),n(d.dsp_input_acks),n(d.dsp_control_writes),n(d.dsp_control_reads),
            n(d.dsp_status_reads),n(d.dsp_fifo_reads),n(d.dsp_sdrc_reads),n(d.dsp_sdrc_writes),n(d.dsp_register_reads),
            n(d.dsp_register_writes),n(d.dsp_poll_reads),n(d.dsp_poll_writes),n(d.dsp_program_writes),
            n(d.dsp_sport_transmits),n(d.dsp_timer_enables));
        std::fprintf(stderr,"DCS board flag_callbacks=%llu pcm_blocks=%llu pcm_frames=%llu timers",
            n(d.flag_callbacks),n(d.pcm_blocks),n(d.pcm_frames));
        static const char* timer_names[8]={"sport0","internal","audio","ack1","ack2","ack_stage2","hle_watchdog","irq1_clear"};
        for(unsigned i=0;i<8;++i)std::fprintf(stderr," %s=%llu",timer_names[i],n(d.timers[i]));
        std::fprintf(stderr,"\nDCS exec scalar=%llu prefix=%llu polling_fold=%llu self_jump_fold=%llu ahead=%llu ahead_cycles=%llu "
            "sessions=%llu commits=%llu rollbacks=%llu discarded=%llu reexecuted=%llu\n",
            n(d.scalar_steps),n(d.prefix_instructions),n(d.polling_folds),n(d.self_jump_folds),n(d.ahead_instructions),n(d.ahead_cycles),
            n(d.ahead_sessions),n(d.ahead_commits),n(d.rollbacks),n(d.rollback_discarded),n(d.rollback_reexecuted));
        std::fprintf(stderr,"DCS stops unsafe=%llu deadline=%llu cap=%llu mailbox_fifo=%llu sdrc=%llu poll=%llu registers=%llu unmapped=%llu\nDCS unsafe_opcodes",
            n(d.stop_unsafe),n(d.stop_deadline),n(d.stop_cap),n(d.stop_address[0]),n(d.stop_address[1]),
            n(d.stop_address[2]),n(d.stop_address[3]),n(d.stop_address[4]));
        for(unsigned i=0;i<256;++i)if(d.unsafe_opcode[i])std::fprintf(stderr," %02x:%llu",i,n(d.unsafe_opcode[i]));
        std::fprintf(stderr,"\n");
    }
} clock_stats;
// Soak-test diagnostics (tools/soak, docs/soak_coverage.md). Everything here is
// inert unless its environment variable is set, and none of it feeds back into
// the machine except the explicit system-port override.
//   GDL_SOAK_DIR=DIR          save every GDL_SOAK_FRAME_EVERY-th scanout (default
//                             600) as DIR/frame_<sequence>_<seconds>.ppm and write
//                             DIR/soak.log: scanouts that stayed identical and
//                             audio that stayed silent for 10 s or longer.
//   GDL_SOAK_SYSTEM=a-b:mask[,a-b:mask...]
//                             drive IOASIC SYSTEM port bits low (pressed) from
//                             board second a to b. 0x10 is the test switch,
//                             0x40 service credit, 0x800/0x1000 volume down/up.
struct SoakState {
    std::string directory;
    uint64_t frame_every=600,board_ticks=0;
    struct Window {uint64_t first,last;uint32_t mask;};
    std::vector<Window> system_windows;
    std::FILE* log=nullptr;
    uint64_t last_hash=0,same_since_sequence=0,same_since_ticks=0,same_count=0,frames=0;
    uint64_t silent_since_ticks=0,silent_blocks=0,pcm_blocks=0,last_frame_ticks=0;
    bool silent=false;
    SoakState(){
        if(const char* dir=std::getenv("GDL_SOAK_DIR")){
            directory=dir;
            std::filesystem::create_directories(std::filesystem::u8path(directory));
            log=std::fopen((directory+"/soak.log").c_str(),"w");
            if(const char* every=std::getenv("GDL_SOAK_FRAME_EVERY"))frame_every=std::max<uint64_t>(1,std::strtoull(every,nullptr,10));
        }
        if(const char* text=std::getenv("GDL_SOAK_SYSTEM")){
            // Strict "a-b:mask" list; anything else disables the override.
            const char* p=text;
            while(*p){
                char* end=nullptr;
                const double first=std::strtod(p,&end);if(end==p||*end!='-'){system_windows.clear();break;}
                p=end+1;const double last=std::strtod(p,&end);if(end==p||*end!=':'){system_windows.clear();break;}
                p=end+1;const unsigned long mask=std::strtoul(p,&end,0);if(end==p){system_windows.clear();break;}
                system_windows.push_back({uint64_t(first*100000000.0),uint64_t(last*100000000.0),uint32_t(mask)&0xffffu});
                p=*end==','?end+1:end;if(*end&&*end!=',')break;
            }
        }
    }
    ~SoakState(){
        if(!log)return;
        flush_static(last_frame_ticks);
        if(silent)flush_silence(board_ticks);
        std::fprintf(log,"END frames=%llu pcm_blocks=%llu board_seconds=%.3f\n",(unsigned long long)frames,
            (unsigned long long)pcm_blocks,double(board_ticks)/1e8);
        std::fclose(log);
    }
    uint32_t system_port(uint32_t value)const{
        for(const auto& window:system_windows)
            if(board_ticks>=window.first&&board_ticks<window.last)value&=~window.mask;
        return value;
    }
    void flush_static(uint64_t now){
        // 570 scanouts is about 10 s at the game's 57 Hz refresh.
        if(same_count>=570)std::fprintf(log,"STATIC scanouts=%llu from_sequence=%llu from=%.2f to=%.2f\n",
            (unsigned long long)same_count,(unsigned long long)same_since_sequence,double(same_since_ticks)/1e8,double(now)/1e8);
    }
    void flush_silence(uint64_t now){
        if(now-silent_since_ticks>=1000000000ull)std::fprintf(log,"SILENT blocks=%llu from=%.2f to=%.2f\n",
            (unsigned long long)silent_blocks,double(silent_since_ticks)/1e8,double(now)/1e8);
    }
    void frame(const gdl::graphics::VoodooDevice::Frame& f){
        if(!log)return;
        ++frames;last_frame_ticks=f.bus_ticks;
        uint64_t hash=1469598103934665603ull;
        for(const uint32_t pixel:f.rgba){hash^=pixel;hash*=1099511628211ull;}
        // A frame without pixels cannot be compared: every such frame would hash alike and log a false STATIC run.
        if(frames>1&&!f.rgba.empty()&&hash==last_hash)++same_count;
        else{flush_static(f.bus_ticks);same_count=1;same_since_sequence=f.sequence;same_since_ticks=f.bus_ticks;last_hash=hash;}
        // A GPU-resident frame carries no pixels (empty vector): there is nothing to write, and indexing it reads out of bounds.
        if((frames==1||f.sequence%frame_every==0)&&f.rgba.size()>=size_t(f.width)*f.height){
            char name[96];
            std::snprintf(name,sizeof name,"/frame_%08llu_%07.1f.ppm",(unsigned long long)f.sequence,double(f.bus_ticks)/1e8);
            if(std::FILE* out=std::fopen((directory+name).c_str(),"wb")){
                std::fprintf(out,"P6\n%u %u\n255\n",f.width,f.height);
                std::vector<unsigned char> row(size_t(f.width)*3);
                for(uint32_t y=0;y<f.height;++y){
                    for(uint32_t x=0;x<f.width;++x){
                        const uint32_t pixel=f.rgba[size_t(y)*f.width+x];
                        row[x*3]=uint8_t(pixel);row[x*3+1]=uint8_t(pixel>>8);row[x*3+2]=uint8_t(pixel>>16);
                    }
                    std::fwrite(row.data(),1,row.size(),out);
                }
                std::fclose(out);
            }
        }
    }
    void pcm(const int16_t* samples,size_t frames_in_block){
        if(!log)return;
        ++pcm_blocks;
        bool quiet=true;
        for(size_t n=0;n<frames_in_block*2;++n)if(samples[n]!=samples[0]){quiet=false;break;}
        if(quiet){
            if(!silent){silent=true;silent_since_ticks=board_ticks;silent_blocks=0;}
            ++silent_blocks;
        }else if(silent){flush_silence(board_ticks);silent=false;}
    }
} soak;
bool reject(const char* s){error=s;return false;}
// Set when the failed access fell through every VRC5074 CPU-side window
// (SDRAM, CS2..CS8 decoded offsets, PCI windows) and the boot ROM: MAME
// 0.289 vrc5074_device::map_cpu_space unmaps 0..0x1f9fffff and
// 0x1fa00400..0x1fbfffff before installing those, so such an access reads the
// space unmap value 0 and a write is dropped. The runtime decides what to do
// (gdl_hardware_last_access_unmapped).
bool last_unmapped=false;
// Boot EPROM, read-only at physical 0x1fc00000 (MAME vegas.cpp maps the same
// 512 KiB region there). Attached by the host, or for diagnostics loaded from
// the raw file named by GDL_BOOT_ROM on first use.
constexpr uint32_t BootRomBase=0x1fc00000u,BootRomSize=0x80000u;
std::vector<uint8_t> boot_rom;
bool boot_rom_read(uint32_t physical,unsigned size,uint64_t& value){
    if(physical<BootRomBase||uint64_t(physical)+size>uint64_t(BootRomBase)+BootRomSize)return false;
    if(boot_rom.empty()){
        if(const char* path=std::getenv("GDL_BOOT_ROM")){
            if(std::FILE* file=std::fopen(path,"rb")){
                std::vector<uint8_t> bytes(BootRomSize);
                if(std::fread(bytes.data(),1,bytes.size(),file)==bytes.size()&&std::fgetc(file)==EOF)boot_rom=std::move(bytes);
                std::fclose(file);
            }
        }
    }
    if(boot_rom.empty())return false;
    value=0;
    for(unsigned n=0;n<size;++n)value|=uint64_t(boot_rom[physical-BootRomBase+n])<<(8*n);
    return true;
}
// A device is about to be called from another device's callback: deliver its
// share of the quiet prefix first and drop its cached bound. During an
// event-bearing advance every device is already at the slice start.
void touch_device(Device device);
inline void note_callback(){++callback_generation;if(catchup_depth)++clock_stats.catchup_callbacks;}
template<class F> bool voodoo_result(F &&operation){
    try{operation();error="";return true;}
    catch(const std::exception& e){error_detail=std::string("Voodoo2: ")+e.what();error=error_detail.c_str();return false;}
}
bool native_renderer_mode(){
    const char* mode=std::getenv("GDL_RENDERER");
    return mode&&std::string_view(mode)=="native";
}
void connect_voodoo(){
    if(voodoo)return;
    gdl::graphics::VoodooDevice::Callbacks callbacks;
    callbacks.cpu_wait=[](uint32_t cycles){
        note_callback();
        if(!cpu_wait_callback)throw std::runtime_error("Voodoo CPU wait requires a bound main-CPU cycle callback");
        cpu_wait_callback(cycles,cpu_wait_opaque);
    };
    callbacks.vblank=[](bool active){note_callback();touch_device(DevVegas);vegas_io.vblank(active);};
    callbacks.pci_irq=[](bool active){
        note_callback();
        // The pinned Vegas driver binds vblank through SIO but leaves the
        // generic Voodoo PCI interrupt callback unconnected. Retain its state
        // diagnostically without inventing a direct Nile PCI A connection.
        voodoo_pci_irq=active;
    };
    callbacks.frame=[](const gdl::graphics::VoodooDevice::Frame &frame){
        note_callback();
        soak.frame(frame);
        // An empty pixel vector (a GPU-resident frame) may still have capacity: pass nullptr, never stale storage.
        if(frame_callback)frame_callback(frame.rgba.empty()?nullptr:frame.rgba.data(),frame.width,frame.height,
            frame.sequence,frame.bus_ticks,frame.refresh_attoseconds,frame_opaque);
    };
    // GPU renderer frames: the consumer may take the pixel vector instead of copying it.
    callbacks.frame_owned=[](gdl::graphics::VoodooDevice::Frame &frame){
        note_callback();
        soak.frame(frame);
        if(frame_take_callback)frame_take_callback(&frame.rgba,frame.width,frame.height,
            frame.sequence,frame.bus_ticks,frame.refresh_attoseconds,frame_take_opaque);
        else if(frame_callback)frame_callback(frame.rgba.empty()?nullptr:frame.rgba.data(),frame.width,frame.height,
            frame.sequence,frame.bus_ticks,frame.refresh_attoseconds,frame_opaque);
    };
    voodoo=std::make_unique<gdl::graphics::VoodooDevice>(std::move(callbacks));
    voodoo->raster().set_render_options(host_render_workers,host_anisotropy);
    if(party_video)voodoo->set_party_statistics(true);
}
bool dcs_result(bool ok){
    if(!ok){error_detail=dcs?std::string(dcs->last_error()):"DCS2 is not attached";error=error_detail.c_str();}
    else error="";
    return ok;
}
bool vegas_result(bool ok){
    if(ok&&dcs&&!dcs->last_error().empty())return dcs_result(false);
    if(!ok){error_detail=vegas_io.last_error();error=error_detail.c_str();}
    else error="";
    return ok;
}
bool ioasic_result(bool ok){
    if(!ok){error_detail=ioasic.last_error();error=error_detail.c_str();}
    else error="";
    return ok;
}
bool pic_result(bool ok){
    if(!ok){error_detail=ioasic.pic().last_error();error=error_detail.c_str();}
    else error="";
    return ok;
}
void connect_dcs_trace(){
    if(!dcs)return;
    // An instruction observer must see every instruction at bus time: return
    // the DSP to its bus-time state before the hook changes. A traced core
    // never runs ahead.
    dcs->set_run_ahead(dcs_run_ahead);
    if(dcs_instruction_callback){
        dcs->cpu().trace=[](const gdl::Adsp2104& cpu,uint32_t opcode){
            dcs_instruction_callback(cpu.pc(),opcode,dcs_instruction_opaque);
        };
    }else dcs->cpu().trace={};
}
void dispatch_native_dcs_completions(){
    pending_dcs_completion=true;
    if(dispatching_dcs_completion)return;
    dispatching_dcs_completion=true;
    while(pending_dcs_completion&&!native_dcs_completions.empty()){
        pending_dcs_completion=false;
        const auto event=native_dcs_completions.front();
        uint16_t control=0,reply=0;
        if(!dcs->control_read(control)||!dcs->data_read(reply)||!dcs->acknowledge()){
            pending_dcs_completion=true;
            break;
        }
        native_dcs_completions.pop_front();
        try{
            if(event.callback)event.callback(1,reply,event.opaque);
        }catch(...){
            error_detail="native DCS completion callback threw";
            error=error_detail.c_str();
        }
    }
    dispatching_dcs_completion=false;
}
bool pump_native_dcs_submission(){
    if(pumping_dcs_submission||!dcs)return true;
    pumping_dcs_submission=true;
    while(!native_dcs_completions.empty()&&dcs->input_empty()&&
          !native_dcs_completions.front().words.empty()){
        const uint16_t word=native_dcs_completions.front().words.front();
        native_dcs_completions.front().words.pop_front();
        if(!dcs_result(dcs->data_write(word))){
            pumping_dcs_submission=false;return false;
        }
    }
    pumping_dcs_submission=false;
    return true;
}
void connect_ioasic(){
    for(unsigned p=0;p<4;++p)ioasic.set_input_callback(p,[p]{
        const uint32_t value=input_callback?input_callback(p,input_opaque):default_inputs.port(p);
        return p==1&&!soak.system_windows.empty()?soak.system_port(value):value;
    });
    ioasic.set_irq_callback([](bool active){note_callback();touch_device(DevVegas);vegas_io.set_ioasic_irq(active);});
    vegas_io.set_sio_8way_inputs(default_inputs.sio_ports());
    ioasic.set_dcs(dcs.get());
    if(dcs){
        connect_dcs_trace();
        dcs->set_input_empty_callback([](bool state){
            note_callback();touch_device(DevIoasic);ioasic.sound_input_empty(state);
            if(state)pump_native_dcs_submission();
        });
        dcs->set_output_full_callback([](bool state){
            note_callback();touch_device(DevIoasic);ioasic.sound_output_full(state);
        });
        dcs->set_output_event_callback([](){
            if(!native_dcs_completions.empty()&&
               native_dcs_completions.front().words.empty())
                dispatch_native_dcs_completions();
        });
        dcs->set_fifo_snapshot_callback([](std::vector<uint16_t>& words,bool& full,uint32_t& force_empty_pc){
            ioasic.export_fifo(words,full,force_empty_pc);
        });
        dcs->set_fifo_callbacks([](uint32_t pc){note_callback();touch_device(DevIoasic);return ioasic.fifo_read(pc);},
            [](uint32_t pc){note_callback();touch_device(DevIoasic);return ioasic.fifo_status_for_dsp(pc);});
        dcs->set_host_wait_callback([](uint32_t cycles){
            note_callback();
            if(!cpu_wait_callback)throw std::runtime_error("DCS2 mailbox wait requires a bound main-CPU cycle callback");
            cpu_wait_callback(cycles,cpu_wait_opaque);
        });
        dcs->set_stem_pcm_callback([](const int16_t* mix,const int16_t* const* stems,unsigned count,size_t frames,
                                      uint32_t numerator,uint32_t denominator){
            note_callback();
            if(!pcm_callback)throw std::runtime_error("real DCS stereo PCM is ready but no host audio sink is bound");
            soak.pcm(mix,frames);
            if(stem_callback)stem_callback(mix,stems,count,frames,numerator,denominator,stem_opaque);
            else pcm_callback(mix,frames,numerator,denominator,pcm_opaque);
        });
        {
            std::vector<gdl::StemRole> roles;
            for(const uint8_t role:stem_roles_wanted)roles.push_back(gdl::StemRole(role));
            dcs->set_stem_roles(std::move(roles));
        }
        dcs->set_pcm_callback([](const int16_t* samples,size_t frames,uint32_t numerator,uint32_t denominator){
            note_callback();
            if(!pcm_callback)throw std::runtime_error("real DCS stereo PCM is ready but no host audio sink is bound");
            soak.pcm(samples,frames);
            pcm_callback(samples,frames,numerator,denominator,pcm_opaque);
        });
    }
}
void connect_vegas(){
    static bool connected=false;
    if(connected)return;
    connected=true;
    vegas_io.set_irq_callback([](bool level){note_callback();gdl_hardware_pci_irq(2,level);});
    vegas_io.set_cpu_wait_callback([](uint32_t cycles){
        note_callback();
        if(cpu_wait_callback)cpu_wait_callback(cycles,cpu_wait_opaque);
    });
    vegas_io.set_reset_callback([](gdl::VegasResetLine line,bool asserted){
        note_callback();
        if(line==gdl::VegasResetLine::Ioasic&&asserted){touch_device(DevIoasic);touch_device(DevDcs);ioasic.reset();}
        if(line==gdl::VegasResetLine::Audio&&dcs){
            touch_device(DevIoasic);touch_device(DevDcs);dcs_result(dcs->reset_line(asserted));
        }
        if(reset_callback)reset_callback(unsigned(line),asserted,reset_opaque);
    });
    connect_ioasic();
}
void update(){
    if(uart&&uart->irq())pending|=0x10;else pending&=uint16_t(~0x10u);
    const uint64_t controls=uint64_t(regs[IC])|(uint64_t(regs[IC+1])<<32);
    if(routing_valid&&routed_pending==pending&&routed_controls==controls)return;
    for(unsigned i=0;i<4;++i)regs[IS+i]=0;
    lines=0;
    for(unsigned s=0;s<16;++s){
        if(!(pending&(1u<<s)))continue;
        unsigned route=(regs[IC+s/8]>>(4*(s%8)))&15,line=route&7;
        if((route&8)&&line<6){
            lines|=uint8_t(1u<<line);
            regs[IS+line/2]|=1u<<(s+16*(line&1));
        }
    }
    // No callbacks occur in this calculation. Publish the cache only after all
    // derived outputs agree; a nested device callback sees the current inputs.
    routed_pending=pending;routed_controls=controls;routing_valid=true;
}

int pci_index(unsigned dev){return dev==0?0:dev==3?1:dev==5?2:-1;}
void pci_reset(){
    for(auto& c:pci)c.fill(0);
    pci[0][0]=0x005a1033; pci[0][1]=0x02800000;
    pci[0][2]=0x06000004; pci[0][3]=0x00010000; pci[0][15]=0xff;
    pci[1][0]=0x0002121a; pci[1][2]=0x03800002;
    pci[1][4]=0xff000008; pci[1][15]=0x100;
    pci[2][0]=0x06461095; pci[2][1]=3; pci[2][2]=0x01018a05;
    for(unsigned n=0;n<4;++n)pci[2][4+n]=IdeLegacy[n]|1;
    pci[2][8]=0xf01; pci[2][15]=0x10e; pci[2][0x50/4]=0x0c40;
    sdram_target.fill(0);
}
bool pci_read_word(unsigned dev,unsigned off,uint32_t& value){
    int index=pci_index(dev);
    // An absent PCI function returns all ones during configuration enumeration.
    if(index<0){value=0xffffffffu;return true;}
    if(off>=256||(off&3))return reject("invalid PCI configuration offset");
    if(index==0 && off>=0x18 && off<=0x24){value=0;return true;}
    if(index==2 && off>=0x70 && off<0x78){
        if(!ide)return reject("IDE configuration DMA access without disk attachment");
        value=ide->busmaster_read(off-0x70,4);return true;
    }
    if(index==2 && off>=0x78 && off<0x80)
        return reject("secondary IDE DMA channel not implemented");
    value=pci[index][off/4];
    if(index==1&&off==0x40)value=(value&~0xff000u)|0x44000u;
    // Pinned MAME0.289 voodoo_pci.cpp:255-260 returns the SiProcess
    // oscillator result, rather than the last stored configuration write.
    // The original Glide initialization polls this register at offset0x54.
    if(index==1&&off==0x54)value=0x00006002u;
    if(index==2 && off>=0x10 && off<=0x20){
        unsigned bar=(off-0x10)/4;
        value=(value&~uint32_t(IdeSizes[bar]-1))|1;
    }else if(index==1 && off==0x10)value=(value&0xff000000u)|8;
    return true;
}
bool pci_write_word(unsigned dev,unsigned off,uint32_t data,uint32_t mask){
    int index=pci_index(dev);
    if(index<0)return true; // A configuration write cannot create an absent device.
    if(off>=256||(off&3))return reject("invalid PCI configuration offset");
    auto& c=pci[index];unsigned word=off/4;
    auto merge=[&](uint32_t m){c[word]=(c[word]&~(mask&m))|(data&mask&m);};
    if(index==0 && off>=0x18 && off<=0x24){
        if(off==0x18||off==0x20){
            auto& target=sdram_target[(off-0x18)/8];
            target=(target&~mask)|(data&mask);
        }
        return true;
    }
    if(off==4){merge(index==1?2:index==2?0x1bc:0x1bf);if(index==1)++decode_generation;return true;}
    if(off==8){
        if(index==2)merge(0x0000ff00); // Programming interface selects native BARs.
        return true;
    }
    if(off>=0x10 && off<=0x24){
        if(index==1 && off==0x10){merge(0xffffffffu);++decode_generation;}
        else if(index==2 && off<=0x20)merge(0xffffffffu);
        return true;
    }
    if(index==2 && off>=0x70 && off<0x78){
        if(!ide)return reject("IDE configuration DMA access without disk attachment");
        // Use byte writes so masked PCI lanes preserve DMA W1C status semantics.
        for(unsigned n=0;n<4;++n)if(mask&(0xffu<<(n*8)))
            ide->busmaster_write(off-0x70+n,1,(data>>(n*8))&0xff);
        return true;
    }
    if(index==2 && off>=0x78 && off<0x80)
        return reject("secondary IDE DMA channel not implemented");
    if(index==0 && off>=0x28 && off<=0x30){merge(0xffffffffu);return true;}
    if(off==0x3c){merge(0x0000ffffu);return true;}
    if((index==1||index==2)&&off>=0x40&&off<0x60){
        merge(0xffffffffu);
        if(index==1&&off==0x40){
            if(!voodoo)return reject("Voodoo2 initEnable write before board initialization");
            // MAME pcictrl_w merges the readable PCI copy, but passes raw data
            // (not the merged copy or lane mask) to the device initEnable.
            return voodoo_result([&]{voodoo->set_init_enable(data);});
        }
        if(index==2&&off==0x50&&(data&mask&4))c[word]&=~4u;
        return true;
    }
    if(index==2&&off==0x2c&&(c[0x4c/4]&0x01000000u)){
        merge(0xffffffffu);return true;
    }
    // Nile exposes no device-specific configuration handlers above 0x3f.
    // MAME leaves those writes unmapped (ignored), including startup SD +0x40.
    if(index==0 && off>=0x40)return true;
    // Standard read-only identity/status and unimplemented BAR/ROM registers.
    if(off<=0x3c)return true;
    return reject("unsupported PCI device-specific configuration write");
}
bool config_transfer(unsigned dev,unsigned off,unsigned size,uint64_t& value,bool write){
    unsigned aligned=off&~3u,shift=(off&3)*8;
    if(size==8){
        uint32_t lo=0,hi=0;
        if(write)return pci_write_word(dev,off,uint32_t(value),0xffffffffu)&&
            pci_write_word(dev,off+4,uint32_t(value>>32),0xffffffffu);
        if(!pci_read_word(dev,off,lo)||!pci_read_word(dev,off+4,hi))return false;
        value=lo|(uint64_t(hi)<<32);return true;
    }
    uint32_t mask=size==4?0xffffffffu:uint32_t(((1ULL<<(8*size))-1)<<shift);
    if(write)return pci_write_word(dev,aligned,uint32_t(value<<shift),mask);
    uint32_t v=0;if(!pci_read_word(dev,aligned,v))return false;
    value=(v&mask)>>shift;return true;
}
bool ide_io(uint32_t address,unsigned size,uint64_t& value,bool write){
    if(size>4)return reject("unsupported 64-bit IDE transfer");
    uint32_t pif=(pci[2][2]>>8)&0xff;
    for(unsigned bar=0;bar<5;++bar){
        uint32_t base=pci[2][4+bar]&~uint32_t(IdeSizes[bar]-1);
        if(bar<4 && !(pif&(bar<2?1:4)))base=IdeLegacy[bar];
        if(address<base || uint64_t(address)>=uint64_t(base)+IdeSizes[bar])continue;
        if(!ide)return reject("IDE I/O access without disk attachment");
        unsigned off=address-base;
        if(bar==0){
            if(write)ide->taskfile_write(off,size,uint32_t(value));
            else value=ide->taskfile_read(off,size);
        }else if(bar==1){
            if(write)ide->control_write(off+4,size,uint32_t(value));
            else value=ide->control_read(off+4,size);
        }else if(bar==4 && off<8){
            if(off+size>8)return reject("IDE DMA register crossing channel boundary");
            if(write)ide->busmaster_write(off,size,uint32_t(value));
            else value=ide->busmaster_read(off,size);
        }else return reject("secondary IDE channel not implemented");
        return true;
    }
    return reject("unmapped PCI I/O address");
}
bool voodoo_memory(uint32_t address,unsigned size,uint64_t& value,bool write){
    if(!(pci[1][1]&2))return reject("Voodoo2 PCI memory command is disabled");
    const uint32_t base=pci[1][4]&0xff000000u;
    if(address<base||uint64_t(address)+size>uint64_t(base)+0x1000000u)
        return reject("unmapped PCI memory address outside the active Voodoo2 BAR");
    if(!voodoo)return reject("Voodoo2 memory access before board initialization");
    return voodoo_result([&]{
        const uint32_t off=address-base;
        auto write_word=[&](uint32_t at,uint32_t data,uint32_t mask){
            voodoo->write(at,data,mask);
            while(voodoo->stalled()){
                const uint32_t wait=voodoo->cpu_cycles_until_progress();
                if(!wait)throw std::runtime_error("stalled FIFO has no scheduled progress event");
                if(!cpu_wait_callback)throw std::runtime_error("Voodoo FIFO stall requires a main-CPU cycle callback");
                cpu_wait_callback(wait,cpu_wait_opaque);
            }
        };
        if(size==8){
            if(write){write_word(off,uint32_t(value),0xffffffffu);write_word(off+4,uint32_t(value>>32),0xffffffffu);}
            else{const uint32_t lo=voodoo->read(off);const uint32_t hi=voodoo->read(off+4);value=lo|(uint64_t(hi)<<32);}
        }else{
            const unsigned shift=(off&3)*8;
            const uint32_t mask=size==4?0xffffffffu:uint32_t(((uint64_t(1)<<(size*8))-1)<<shift);
            if(write)write_word(off&~3u,uint32_t(value<<shift),mask);
            else value=(voodoo->read(off&~3u,mask)&mask)>>shift;
        }
    });
}
bool cs_mapped(unsigned cs,uint32_t offset,unsigned size,bool write){
    // install_device_delegate installs only each map's declared subranges.
    // A hole in a later CS mapping must not hide an earlier CS's handler.
    const auto intersects=[&](uint32_t first,uint32_t last){
        return offset<=last&&uint64_t(offset)+size>first;
    };
    switch(cs){
    case 2:return intersects(0,0x7003);
    case 3:return intersects(0,3);
    case 4:return intersects(0,0x7fff);
    case 5:return intersects(0,3)||(!write&&intersects(0x100000,0x1fffff));
    case 6:return intersects(0,0x3f)||intersects(0x7000,0x7003)||
        (write&&(intersects(0x1000,0x1003)||intersects(0x3000,0x3003)||intersects(0x5000,0x5003)));
    case 7:return intersects(0x1000,0x100f)||intersects(0x7000,0x7003)||
        (write&&intersects(0x5000,0x5003));
    case 8:return intersects(0x1000000,0x100001f)||intersects(0x1400000,0x140001f)||
        intersects(0x1800000,0x180001f)||(write&&intersects(0x1c00000,0x1c00000));
    default:return false;
    }
}
// Enabled CPU windows in MAME's priority order (PCI window 1, window 0, then
// CS8..CS2), rebuilt from regs[] only when decode_generation moves. Each
// access then tests at most the enabled windows with precomputed bounds, and
// the decode is done once per access for both the device pre-sync and the
// dispatch (previously both walked every window register).
struct DecodedWindow {uint64_t base,length;unsigned index;};
std::array<DecodedWindow,2> decoded_pci{};
std::array<DecodedWindow,7> decoded_cs{};
unsigned decoded_pci_count=0,decoded_cs_count=0;
uint64_t decoded_generation=0;
// Fast-path cache for the active Voodoo2 PCI memory BAR mapping (99%+ of MMIO writes).
bool voodoo_fast_valid=false;
uint64_t voodoo_fast_phys_base=0,voodoo_fast_phys_end=0;
uint32_t voodoo_fast_addr_hi=0,voodoo_fast_addr_mask=0,voodoo_fast_bar=0;
void rebuild_decode(){
    decoded_pci_count=decoded_cs_count=0;
    voodoo_fast_valid=false;
    for(int n=1;n>=0;--n){
        const uint32_t window=regs[(0x60+n*8)/4],select=window&15;
        if(select<5)continue; // Smaller selector values disable this CPU mapping.
        const uint64_t base=window&0xffe00000u,length=1ULL<<(36-select);
        decoded_pci[decoded_pci_count++]={base,length,unsigned(n)};
        // Window 1 wins where the two CPU mappings overlap (see decode()), so window 0 may feed the
        // fast path only when window 1, already listed first, does not cover any of it.
        const bool shadowed=n==0&&decoded_pci_count==2&&
            base<decoded_pci[0].base+decoded_pci[0].length&&decoded_pci[0].base<base+length;
        if(!voodoo_fast_valid&&!shadowed&&(pci[1][1]&2)){
            const uint32_t init=regs[(0xf0+n*8)/4];
            if((init&14)==6){
                const uint32_t bar=pci[1][4]&0xff000000u;
                const uint32_t addr_hi=init&~uint32_t(length-1);
                // Valid if the entire mapped PCI window (or a non-empty prefix) lands inside the 16 MiB Voodoo BAR
                // and does not overlap the Nile register region [Base, Base+0x340).
                if(base>=Base+0x340||base+length<=Base){
                    voodoo_fast_phys_base=base;
                    voodoo_fast_phys_end=base+length;
                    voodoo_fast_addr_hi=addr_hi;
                    voodoo_fast_addr_mask=uint32_t(length-1);
                    voodoo_fast_bar=bar;
                    voodoo_fast_valid=true;
                }
            }
        }
    }
    for(int cs=8;cs>=2;--cs){
        const uint32_t config=regs[cs*2],select=config&15;
        if(select<5)continue;
        decoded_cs[decoded_cs_count++]={config&0xffe00000u,1ULL<<(36-select),unsigned(cs)};
    }
    decoded_generation=decode_generation;
}
enum class RouteKind:uint8_t {None,Pci,Cs};
struct Route {uint64_t generation=0;uint64_t base=0,length=0;unsigned index=0;RouteKind kind=RouteKind::None;};
Route decode(uint32_t physical,unsigned size,bool write){
    if(decoded_generation!=decode_generation)rebuild_decode();
    Route route;route.generation=decode_generation;
    const uint64_t last=uint64_t(physical)+size;
    // MAME installs window 1 last; it wins if the CPU mappings overlap.
    for(unsigned i=0;i<decoded_pci_count;++i){
        const DecodedWindow& w=decoded_pci[i];
        if(physical<w.base||last>w.base+w.length)continue;
        route.kind=RouteKind::Pci;route.base=w.base;route.length=w.length;route.index=w.index;return route;
    }
    // CS2..CS8 precede PCI windows in MAME's install order. Later CS entries
    // win only for their mapped subranges; all device offsets remain local.
    for(unsigned i=0;i<decoded_cs_count;++i){
        const DecodedWindow& w=decoded_cs[i];
        if(physical<w.base||last>w.base+w.length)continue;
        if(!cs_mapped(w.index,physical-uint32_t(w.base),size,write))continue;
        route.kind=RouteKind::Cs;route.base=w.base;route.length=w.length;route.index=w.index;return route;
    }
    return route;
}
bool pci_window(uint32_t physical,unsigned size,uint64_t& value,bool write,Route route){
    // A route decoded before the access is reused unless the window registers
    // changed since (generation 0 = not decoded).
    if(route.generation!=decode_generation)route=decode(physical,size,write);
    if(route.kind==RouteKind::Pci){
        const unsigned n=route.index;
        const uint64_t length=route.length,base=route.base;
        uint32_t init=regs[(0xf0+n*8)/4];
        uint32_t address=(init&~uint32_t(length-1))|uint32_t((physical-base)&(length-1));
        switch(init&14){
        case 10:
            ++clock_stats.access_config;
            for(unsigned dev=0;dev<10;++dev)
                if(address&(1u<<(21+dev)))return config_transfer(dev,address&255,size,value,write);
            return reject("PCI configuration transfer without IDSEL");
        case 2:++clock_stats.access_ide;return ide_io(address,size,value,write);
        case 6:++clock_stats.access_voodoo;return voodoo_memory(address,size,value,write);
        default:return reject("unsupported VRC5074 PCI cycle type");
        }
    }
    if(route.kind==RouteKind::Cs){
        const unsigned cs=route.index;
        const uint32_t offset=physical-uint32_t(route.base);
        connect_vegas();++clock_stats.access_cs[cs];
        if(cs==6){
            if(offset<0x40){
                ++clock_stats.cs6_ioasic;
                return ioasic_result(write?ioasic.write_packed(offset,size,value):
                    ioasic.read_packed(offset,size,value));
            }
            ++clock_stats.cs6_fifo;
            if(write&&offset>=0x1000&&uint64_t(offset)+size<=0x1004){
                // vegas_state::asic_fifo_w is a 32-bit handler without a mask;
                // its uint16_t FIFO input receives the aligned low halfword.
                return ioasic_result(ioasic.fifo_write(uint16_t(value<<((offset&3)*8))));
            }
            if(write&&offset>=0x3000&&uint64_t(offset)+size<=0x3004)
                return ioasic_result(ioasic.fifo_full_write());
        }
        // Sample diagnostic/controller SIO actions at the actual bus read.
        // No callback runs on unrelated registers or on the CPU hot path.
        if(!write&&cs==2&&offset<0x6000&&uint64_t(offset)+size>0x5000&&sio_input_callback){
            std::array<uint16_t,4> ports{};
            for(unsigned p=0;p<4;++p)ports[p]=sio_input_callback(p,sio_input_opaque);
            vegas_io.set_sio_8way_inputs(ports);
        }
        return vegas_result(write?vegas_io.write_cs(cs,offset,size,value):
            vegas_io.read_cs(cs,offset,size,value));
    }
    last_unmapped=true;
    return reject(write?"unmapped physical write (no VRC5074 SDRAM, chip-select or PCI window decodes it)":
        "unmapped physical read (no VRC5074 SDRAM, chip-select or PCI window decodes it)");
}

bool defined(unsigned off){
    if(off>=0x200||(off&3))return false;
    unsigned b=off&~7u;
    return b<=0x40||(b>=0x60&&b<=0xa8)||b==0xb8||
      (b>=0xc0&&b<=0xd0)||(b>=0xe0&&b<=0x100)||
      (b>=0x110&&b<=0x140)||b==0x150||b==0x158||
      b==0x178||(b>=0x180&&b<=0x1f8);
}
bool read_reg(unsigned off,uint32_t& value){
    if(!defined(off))return reject("undefined VRC5074 register read");
    unsigned i=off/4;
    if(off>=0x1c8&&off<=0x1f8&&((off-0x1c8)%16)==0){
        unsigned t=(off-0x1c8)/16;
        value=(regs[TB+t*4+1]&1)?uint32_t(remain[t]):regs[i];
    }else value=regs[i];
    return true;
}
bool validate_write(unsigned off,uint32_t data,uint32_t mask){
    if(!defined(off))return reject("undefined VRC5074 register write");
    uint32_t after=(regs[off/4]&~mask)|(data&mask);
    if((off==0x180||off==0x198)&&(after&0x10000000u))
        return reject("VRC5074 DMA transfers not implemented");
    if(off==0x80&&(data&mask&3))return reject("VRC5074 reset requested");
    if(off>=0x1c4&&off<=0x1f4&&((off-0x1c4)%16)==0&&(after&2))
        return reject("VRC5074 cascaded timing not verified");
    return true;
}
bool write_reg(unsigned off,uint32_t data,uint32_t mask){
    if(!validate_write(off,data,mask))return false;
    unsigned i=off/4;
    uint32_t before=regs[i],after=(before&~mask)|(data&mask);
    if(off>=0x1c4&&off<=0x1f4&&((off-0x1c4)%16)==0){
        unsigned t=(off-0x1c4)/16;
        if(!(before&1)&&(after&1))remain[t]=regs[i+1];
        if((before&1)&&!(after&1))regs[i+1]=uint32_t(remain[t]);
    }
    regs[i]=after;
    if(i<=16||i==0x60/4||i==0x68/4||i==0xf0/4||i==0xf8/4)++decode_generation; // CS2..CS8 configs, PCI windows 0/1 & inits
    // Direct IS writes remain readable until the next ordinary update, even
    // when no pending bit or route changes. Byte/halfword/64-bit lanes use this.
    if(i>=IS&&i<IS+4)routing_valid=false;
    if(off>=0x1c8&&off<=0x1f8&&((off-0x1c8)%16)==0){
        unsigned t=(off-0x1c8)/16;
        if(regs[i-1]&1)remain[t]=after;
    }
    if(i==CLR)pending&=uint16_t(~(after&~0x0f00u));
    if(i==IC||i==IC+1||i==CLR)update();
    return true;
}
bool read_uart(unsigned r,uint8_t& v){
    if(r>7)return false;
    if(!uart)return reject("UART board state is not initialized");
    try{v=uart->read(r);update();error="";return true;}
    catch(const std::exception& e){error_detail=std::string("UART: ")+e.what();error=error_detail.c_str();return false;}
}
bool write_uart(unsigned r,uint8_t v){
    if(r>7)return false;
    if(!uart)return reject("UART board state is not initialized");
    try{uart->write(r,v);update();error="";return true;}
    catch(const std::exception& e){error_detail=std::string("UART: ")+e.what();error=error_detail.c_str();return false;}
}
void observe_cpu(){
    if(!cpu_observe_callback||observing_cpu)return;
    struct Guard {Guard(){observing_cpu=true;}~Guard(){observing_cpu=false;}} guard;
    cpu_observe_callback(cpu_observe_opaque);
}
void advance_timers(uint64_t ticks){
    for(unsigned t=0;t<4;++t){
        if(!(regs[TB+t*4+1]&1))continue;
        if(ticks<remain[t]){remain[t]-=ticks;continue;}
        uint64_t overdue=ticks-remain[t];
        if(t>=2){
            pending|=uint16_t(1u<<(t==2?6:5));
            uint64_t p=uint64_t(regs[TB+t*4])+1;
            remain[t]=p-(overdue%p);
        }else remain[t]=0;
    }
}
// One device's share of a slice. The same calls, in the same per-device form,
// serve event-bearing slices (in the original board order) and quiet catch-up.
bool advance_device(Device device,uint64_t ticks){
    switch(device){
    case DevUart:
        if(uart&&uart->clock_running()){
            try{uart->advance(ticks);}
            catch(const std::exception& e){error_detail=std::string("UART clock: ")+e.what();error=error_detail.c_str();return false;}
        }
        return true;
    case DevIde:if(ide)ide->advance(ticks);return true;
    case DevVegas:vegas_io.advance(ticks);return true;
    case DevIoasic:ioasic.advance(ticks);return true;
    case DevDcs:return !dcs||dcs_result(dcs->advance_bus_ticks(ticks));
    case DevVoodoo:return !voodoo||voodoo_result([&]{voodoo->advance(ticks);});
    case DevTimers:advance_timers(ticks);return true;
    case DeviceCount:break;
    }
    return true;
}
uint64_t device_quiet(Device device){
    switch(device){
    case DevUart:return uart?uart->quiet_bus_ticks():UINT64_MAX;
    case DevIde:return ide?ide->quiet_bus_ticks():UINT64_MAX;
    case DevVegas:return vegas_io.quiet_bus_ticks();
    case DevIoasic:return UINT64_MAX; // The PIC clock raises no event.
    case DevDcs:return dcs?dcs->quiet_bus_ticks():UINT64_MAX;
    case DevVoodoo:return voodoo?voodoo->quiet_bus_ticks():UINT64_MAX;
    case DevTimers:{
        uint64_t quiet=UINT64_MAX;
        for(unsigned t=0;t<4;++t){
            if(!(regs[TB+t*4+1]&1))continue;
            // Timers0/1 stop at zero without an IRQ. Timers2/3 expire immediately
            // at zero, including the first tick after a zero-counter enable.
            if(t>=2||remain[t])quiet=std::min(quiet,remain[t]?remain[t]-1:0);
        }
        return quiet;
    }
    case DeviceCount:break;
    }
    return UINT64_MAX;
}
void invalidate_bounds(uint32_t devices){bound_valid&=~devices;quiet_valid=false;}
// Deliver the outstanding quiet prefix to the selected devices. With every
// device selected the prefix is finished and the bookkeeping restarts.
bool sync_devices(uint32_t devices){
    if(!deferred_ticks)return true;
    struct Depth {Depth(){++catchup_depth;}~Depth(){--catchup_depth;}} depth;
    bool worked=false;
    if(devices==AllDevices&&dcs&&!dcs->last_error().empty())return dcs_result(false);
    // Selected devices only, in ascending device order as before.
    for(uint32_t selected=devices&AllDevices;selected;selected&=selected-1){
        const unsigned d=unsigned(__builtin_ctz(selected));
        const uint64_t lag=deferred_ticks-applied[d];
        if(!lag)continue;
        applied[d]=deferred_ticks;worked=true;++clock_stats.device_deliveries;
        if(!advance_device(Device(d),lag))return false;
    }
    if(devices!=AllDevices){if(worked)++clock_stats.sync_targeted;return true;}
    ++clock_stats.flushes;clock_stats.flush_ticks+=deferred_ticks;++clock_stats.sync_full;
    // Cached bounds are positions in the prefix: rebase them to its end.
    for(unsigned d=0;d<DeviceCount;++d)
        if((bound_valid&(1u<<d))&&bound[d]!=UINT64_MAX)bound[d]=bound[d]>deferred_ticks?bound[d]-deferred_ticks:0;
    applied.fill(0);deferred_ticks=0;
    update();return true;
}
void touch_device(Device device){
    if(!sync_devices(device_bit(device)))throw std::runtime_error(error);
    invalidate_bounds(device_bit(device));
}
// An event-bearing slice. Every device is at the slice start (the caller
// delivered the whole quiet prefix), and devices advance in the original order
// so a callback from an earlier device sees later devices at that start.
bool advance_devices(uint64_t ticks){
    struct Guard {
        Guard(){++advance_depth;quiet_valid=false;}
        ~Guard(){invalidate_bounds(AllDevices);--advance_depth;}
    } guard;
    observe_cpu();
    if(deferred_ticks&&!sync_devices(AllDevices))return false;
    if(ticks){++clock_stats.events;clock_stats.event_ticks+=ticks;}
    else ++clock_stats.zero_advances;
    if(dcs&&!dcs->last_error().empty())return dcs_result(false);
    if(!advance_device(DevUart,ticks))return false;
    if(!ticks){
        if(dcs&&!dcs_result(dcs->advance_bus_ticks(0)))return false;
        if(voodoo&&!voodoo_result([&]{voodoo->advance(0);}))return false;
        update();return true;
    }
    for(const Device device:{DevIde,DevVegas,DevIoasic,DevDcs,DevVoodoo,DevTimers})
        if(!advance_device(device,ticks))return false;
    update();return true;
}
// Which devices a bus access can read or change. Pure decode of the same
// windows pci_window walks; anything not recognised synchronises everything.
uint32_t access_devices(uint32_t physical,unsigned size,bool write,Route& route){
    if(size!=1&&size!=2&&size!=4&&size!=8)return AllDevices;
    if(physical>=Base&&physical<Base+0x340)return AllDevices; // Nile, UART, Nile PCI config
    route=decode(physical,size,write);
    switch(route.kind){
    // Voodoo memory touches only the Voodoo; its callbacks (vblank to the
    // Vegas I/O board, CPU wait) synchronise their own targets.
    case RouteKind::Pci:return (regs[(0xf0+route.index*8)/4]&14)==6?device_bit(DevVoodoo):AllDevices;
    // CS6 is the IOASIC with its DCS mailbox/FIFO and its interrupt into
    // the Vegas I/O board. The other chip selects are Vegas I/O alone;
    // its reset and interrupt callbacks synchronise their own targets.
    case RouteKind::Cs:return route.index==6?device_bit(DevVegas)|device_bit(DevIoasic)|device_bit(DevDcs):device_bit(DevVegas);
    case RouteKind::None:break;
    }
    return AllDevices;
}
struct HardwareAccess {
    bool ok;
    uint32_t devices;
    uint32_t voodoo_gen=0,cb_gen=0;
    bool track_voodoo=false;
    explicit HardwareAccess(uint32_t touched=AllDevices):ok(false),devices(touched){
        ++access_depth;
        try{
            if(access_depth==1){
                // Publishing the CPU clock hands the CPU's own deferred bus
                // cycles to the board. No device has been touched yet, so
                // they may join the proved quiet prefix instead of forming a
                // separate event-bearing slice.
                struct Entering {Entering(){entering_access=true;}~Entering(){entering_access=false;}} entering;
                observe_cpu();
            }
            ok=sync_devices(devices);
            if(ok&&devices==device_bit(DevVoodoo)&&voodoo){
                track_voodoo=true;
                voodoo_gen=voodoo->event_generation();
                cb_gen=callback_generation;
            }
            if(clock_stats.enabled&&access_depth==1&&devices!=AllDevices){
                if(devices==device_bit(DevVoodoo))++clock_stats.targeted_voodoo;
                else if(devices==device_bit(DevVegas))++clock_stats.targeted_vegas;
                else ++clock_stats.targeted_ioasic;
            }
        }catch(...){invalidate_bounds(AllDevices);--access_depth;throw;}
    }
    HardwareAccess(const HardwareAccess&)=delete;
    HardwareAccess& operator=(const HardwareAccess&)=delete;
    ~HardwareAccess(){
        if(!(track_voodoo&&ok&&voodoo&&voodoo->event_generation()==voodoo_gen&&callback_generation==cb_gen))
            invalidate_bounds(devices);
        --access_depth;
    }
    explicit operator bool()const{return ok;}
    void checked()const{if(!ok)throw std::runtime_error(error);}
};
bool quiet_query_allowed(){
    return !advance_depth&&(!access_depth||(access_depth==1&&entering_access));
}
uint64_t quiet_bus_ticks(){
    if(!quiet_query_allowed()||!routing_valid)return 0;
    if(quiet_valid)return quiet_remaining;
    for(uint32_t invalid=AllDevices&~bound_valid;invalid;invalid&=invalid-1){
        const unsigned d=unsigned(__builtin_ctz(invalid));
        const uint64_t quiet=device_quiet(Device(d));
        bound[d]=quiet>UINT64_MAX-applied[d]?UINT64_MAX:applied[d]+quiet;
        ++clock_stats.bound_queries;
    }
    bound_valid=AllDevices;
    // Bounds are positions in the prefix; a device that has not consumed it
    // yet was promised quiet from its own, earlier, position.
    const uint64_t quiet=std::min({bound[DevVegas],bound[DevDcs],bound[DevUart],bound[DevIde],bound[DevVoodoo],bound[DevTimers]});
    quiet_remaining=quiet==UINT64_MAX?UINT64_MAX:quiet>deferred_ticks?quiet-deferred_ticks:0;quiet_valid=true;
    if(clock_stats.enabled){
        // Same tie order as the original poll: vegas, dcs, uart, ide, voodoo, timers.
        static constexpr Device order[6]={DevVegas,DevDcs,DevUart,DevIde,DevVoodoo,DevTimers};
        unsigned limiter=0;
        for(unsigned i=1;i<6;++i)if(bound[order[i]]<bound[order[limiter]])limiter=i;
        ++clock_stats.quiet_builds;++clock_stats.limiter[limiter];
        if(quiet_remaining<64)++clock_stats.short_limiter[limiter];
        clock_stats.last_limiter=limiter;
        unsigned bits=0;for(uint64_t v=quiet_remaining;v&&bits<19;v>>=1)++bits;
        ++clock_stats.quiet_log2[bits];
    }
    return quiet_remaining;
}
}
extern "C" {
void gdl_hardware_reset(void){
    HardwareAccess access;access.checked();
    native_dcs_completions.clear();
    connect_vegas();
    regs.fill(0);remain.fill(0);pending=0;lines=0;routing_valid=false;++decode_generation;
    // This API creates a cold board for a new Machine. It must not substitute
    // the component's warm-reset behavior, which deliberately retains latches.
    uart=std::make_unique<gdl::Uart16550>();
    uart->set_tx_byte_callback([](uint8_t value){
        if(output.size()>=65536)output.pop_front();
        output.push_back(char(value));
    });
    output.clear();error="";pci_reset();
    if(ide)ide->reset();
    vegas_io.reset();
    ioasic.reset();
    if(native_renderer_mode())voodoo.reset();
    else {const bool had_voodoo=bool(voodoo);connect_voodoo();if(had_voodoo)voodoo->reset();}
    voodoo_pci_irq=false;
}
bool gdl_hardware_load_uart_state(const uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    if(!uart)return reject("UART board state is not initialized");
    try{uart->load_idle_state(bytes,length);update();error="";return true;}
    catch(const std::exception& e){error_detail=std::string("UART idle state: ")+e.what();error=error_detail.c_str();return false;}
}
bool gdl_hardware_load_nile_registers(const uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    if(!bytes||length!=512)return reject("Nile register capture must be exactly 512 bytes");
    std::array<uint32_t,128> restored{};
    std::array<uint64_t,4> counters{};
    std::array<uint32_t,4> expected_status{};
    uint16_t restored_pending=0;
    for(unsigned i=0;i<restored.size();++i){
        const auto* p=bytes+i*4;
        restored[i]=uint32_t(p[0])|(uint32_t(p[1])<<8)|
            (uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
    }
    for(unsigned i=0;i<4;++i){
        restored_pending|=uint16_t(restored[IS+i]|(restored[IS+i]>>16));
        counters[i]=restored[TB+i*4+2];
        if(restored[TB+i*4+1]&2)
            return reject("Nile capture contains unsupported cascaded timer state");
    }
    for(unsigned source=0;source<16;++source){
        if(!(restored_pending&(1u<<source)))continue;
        const unsigned route=(restored[IC+source/8]>>(4*(source%8)))&15;
        const unsigned line=route&7;
        if(!(route&8)||line>=6)
            return reject("Nile capture interrupt status contradicts routing registers");
        expected_status[line/2]|=1u<<(source+16*(line&1));
    }
    for(unsigned i=0;i<4;++i)
        if(restored[IS+i]!=expected_status[i])
            return reject("Nile capture interrupt appears on an inconsistent CPU line");
    // update() derives the UART source from its actual interrupt state. Do not fabricate
    // UART state from a register-only capture that omitted the UART registers.
    const unsigned uart_route=(restored[IC]>>16)&15;
    if((uart_route&8)&&(uart_route&7)<6&&bool(restored_pending&0x10)!=bool(uart&&uart->irq()))
        return reject("Nile capture UART IRQ requires matching UART peripheral state");
    regs=restored;remain=counters;pending=restored_pending;routing_valid=false;++decode_generation;
    update();error="";return true;
}
const char* gdl_hardware_last_error(void){return error;}
bool gdl_hardware_last_access_unmapped(void){return last_unmapped;}
bool gdl_hardware_attach_disk(const char* path,uint8_t* ram,size_t bytes){
    return gdl_hardware_attach_disk_geometry(path,ram,bytes,6256,16,63);
}
bool gdl_hardware_attach_disk_geometry(const char* path,uint8_t* ram,size_t bytes,
    uint32_t cylinders,uint32_t heads,uint32_t sectors){
    HardwareAccess access;if(!access)return false;
    if(!path||!*path)return reject("empty IDE disk path");
    try{
        auto next=std::make_unique<gdl::IdeController>(100000000);
        next->attach(std::filesystem::u8path(path),ram,bytes,{cylinders,heads,sectors});
        next->set_irq_callback([](bool active){
            note_callback();
            if(active)pci[2][0x50/4]|=4;else pci[2][0x50/4]&=~4u;
            gdl_hardware_pci_irq(3,active);
        });
        next->set_dma_write_callback([](uint32_t p,size_t n){
            if(dma_callback)dma_callback(p,n,dma_opaque);
        });
        // Whole runs of words per call; the owner callback accepts any even length.
        next->set_dma_write_range_callback([](uint32_t p,size_t n){
            if(dma_callback)dma_callback(p,n,dma_opaque);
        });
        ide=std::move(next);error="";return true;
    }catch(const std::exception& e){error_detail=e.what();error=error_detail.c_str();return false;}
}
bool gdl_hardware_load_disk_overlay(const char* path){
    HardwareAccess access;if(!access)return false;
    if(!ide||!ide->attached())return reject("cannot load overlay without an attached disk");
    if(!path||!*path)return reject("empty IDE overlay path");
    try{ide->load_overlay(std::filesystem::u8path(path));error="";return true;}
    catch(const std::exception& e){error_detail=e.what();error=error_detail.c_str();return false;}
}
bool gdl_hardware_discard_disk_overlay(void){
    HardwareAccess access;if(!access)return false;
    if(!ide||!ide->attached())return reject("cannot discard the overlay without an attached disk");
    ide->discard_overlay();error="";return true;
}
bool gdl_hardware_save_disk_overlay(const char* path){
    HardwareAccess access;if(!access)return false;
    if(!ide||!ide->attached())return reject("cannot save overlay without an attached disk");
    if(!path||!*path)return reject("empty IDE overlay path");
    try{ide->save_overlay(std::filesystem::u8path(path));error="";return true;}
    catch(const std::exception& e){error_detail=e.what();error=error_detail.c_str();return false;}
}
// Raster work still queued when the game stops runs here, before the process's static objects go: the device is one
// of them, and its queued spans read tables that are destroyed before it (an access violation at exit).
void gdl_hardware_finish_video(void){if(voodoo){try{voodoo->raster().flush();}catch(...){}}}
// Online party on or off (simulation thread): see VoodooDevice::set_party_statistics.
void gdl_hardware_set_party_video(int on){
    if(party_video==(on!=0))return;
    party_video=on!=0;
    if(voodoo)voodoo->set_party_statistics(party_video);
}
void gdl_hardware_detach_disk(void){
    HardwareAccess access;access.checked();
    ide.reset();pci[2][0x50/4]&=~4u;gdl_hardware_pci_irq(3,false);dma_callback=nullptr;dma_opaque=nullptr;
}
void gdl_hardware_set_dma_write_callback(void (*callback)(uint32_t,size_t,void*),void* opaque){
    HardwareAccess access;access.checked();
    dma_callback=callback;dma_opaque=opaque;
}
void gdl_hardware_set_cpu_wait_callback(void (*callback)(uint32_t,void*),void* opaque){
    HardwareAccess access;access.checked();
    connect_vegas();cpu_wait_callback=callback;cpu_wait_opaque=opaque;
}
void gdl_hardware_set_cpu_observe_callback(void (*callback)(void*),void* opaque){
    HardwareAccess access;access.checked();
    cpu_observe_callback=callback;cpu_observe_opaque=opaque;
}
void gdl_hardware_set_reset_callback(void (*callback)(unsigned,bool,void*),void* opaque){
    HardwareAccess access;access.checked();
    connect_vegas();reset_callback=callback;reset_opaque=opaque;
    if(callback)for(unsigned line=0;line<4;++line)
        callback(line,vegas_io.reset_level(gdl::VegasResetLine(line)),opaque);
}
bool gdl_hardware_set_rtc(unsigned year,unsigned month,unsigned day,
    unsigned weekday,unsigned hour,unsigned minute,unsigned second){
    HardwareAccess access;if(!access)return false;
    connect_vegas();
    // Validate both devices before changing either; PIC2's GDL year offset is 80.
    auto next_pic=ioasic.pic();
    const gdl::PicClock time{year,month,day,weekday,hour,minute,second};
    if(!next_pic.set_base_time(time)){
        error_detail=next_pic.last_error();error=error_detail.c_str();return false;
    }
    if(!vegas_result(vegas_io.set_time({year,month,day,weekday,hour,minute,second})))return false;
    ioasic.pic()=std::move(next_pic);pic_base_time=time;return true;
}
bool gdl_hardware_load_nvram(const uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    connect_vegas();return vegas_result(vegas_io.load_nvram(bytes,length));
}
bool gdl_hardware_load_rtc_state(const uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    connect_vegas();return vegas_result(vegas_io.load_rtc_state(bytes,length));
}
bool gdl_hardware_copy_nvram(uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    if(!bytes||length!=gdl::VegasIo::nvram_size)
        return reject("M48T37 NVRAM destination must be exactly 32768 bytes");
    const auto& nvram=vegas_io.nvram();std::copy(nvram.begin(),nvram.end(),bytes);
    error="";return true;
}
bool gdl_hardware_load_pic_seed(const uint8_t* serial,size_t serial_length,
    const uint8_t* nvram,size_t nvram_length){
    HardwareAccess access;if(!access)return false;
    if(!serial||serial_length!=16||!nvram||nvram_length!=256)
        return reject("PIC seed requires exactly 16 serial bytes and 256 NVRAM bytes");
    try{
        gdl::Pic2Seed seed{{},pic_base_time,80,{}};
        std::copy_n(serial,16,seed.serial.begin());std::copy_n(nvram,256,seed.nvram.begin());
        gdl::Ioasic next(seed);ioasic=std::move(next);
        connect_vegas();connect_ioasic();error="";return true;
    }catch(const std::exception& e){error_detail=e.what();error=error_detail.c_str();return false;}
}
bool gdl_hardware_load_pic_nvram(const uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    return pic_result(ioasic.pic().load_nvram(bytes,length));
}
bool gdl_hardware_copy_pic_nvram(uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    if(!bytes||length!=256)return reject("PIC NVRAM destination must be exactly 256 bytes");
    const auto& nvram=ioasic.pic().nvram();std::copy(nvram.begin(),nvram.end(),bytes);error="";return true;
}
bool gdl_hardware_copy_pic_serial(uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    if(!bytes||length!=16)return reject("PIC serial destination must be exactly 16 bytes");
    const auto& serial=ioasic.pic().serial();std::copy(serial.begin(),serial.end(),bytes);error="";return true;
}
void gdl_hardware_set_ioasic_input_callback(uint32_t (*callback)(unsigned,void*),void* opaque){
    HardwareAccess access;access.checked();
    input_callback=callback;input_opaque=opaque;
}
void gdl_hardware_set_sio_input_callback(uint16_t (*callback)(unsigned,void*),void* opaque){
    HardwareAccess access;access.checked();
    sio_input_callback=callback;sio_input_opaque=opaque;
}
bool gdl_hardware_set_sio_8way_inputs(const uint16_t* ports,size_t count){
    HardwareAccess access;if(!access)return false;
    if(!ports||count!=4)return reject("SIO input update requires exactly four raw port words");
    connect_vegas();std::array<uint16_t,4> raw{};std::copy_n(ports,4,raw.begin());
    vegas_io.set_sio_8way_inputs(raw);error="";return true;
}
uint8_t gdl_hardware_irq_lines(void){return lines;}
void gdl_hardware_pci_irq(unsigned pin,bool asserted){
    // Raised from a device callback this only changes Nile interrupt state,
    // which no device clock or quiet bound depends on; the enclosing access or
    // advance invalidates the window. A top-level caller synchronises fully.
    std::optional<HardwareAccess> access;
    if(!access_depth&&!advance_depth){access.emplace();access->checked();}
    if(pin>=5)return;
    uint16_t bit=uint16_t(1u<<(pin+8));
    pending=asserted?uint16_t(pending|bit):uint16_t(pending&~bit);update();
}
bool gdl_hardware_advance_checked(uint64_t ticks){
    soak.board_ticks+=ticks; // diagnostic time base only
    if(ticks&&quiet_query_allowed()&&ticks<=quiet_bus_ticks()&&ticks<=UINT64_MAX-deferred_ticks){
        deferred_ticks+=ticks;quiet_remaining-=ticks;
        if(dcs||voodoo)error="";
        return true;
    }
    if(clock_stats.enabled&&ticks){
        if(advance_depth||access_depth)++clock_stats.event_nested;
        else if(!routing_valid)++clock_stats.event_routing;
        else ++clock_stats.event_limiter[clock_stats.last_limiter];
    }
    // Do not combine the prefix with an event-bearing slice. A callback from
    // an earlier device must see later devices at the original slice's start,
    // after all preceding quiet ticks have reached those devices.
    if(!sync_devices(AllDevices))return false;
    return advance_devices(ticks);
}
uint64_t gdl_hardware_quiet_bus_ticks(void){return quiet_bus_ticks();}
void gdl_hardware_advance(uint64_t ticks){
    if(!gdl_hardware_advance_checked(ticks))throw std::runtime_error(gdl_hardware_last_error());
}
bool gdl_hardware_attach_boot_rom(const uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    if(!bytes||length!=BootRomSize)return reject("boot ROM image must be exactly 524288 bytes");
    boot_rom.assign(bytes,bytes+length);error="";return true;
}
bool gdl_hardware_attach_dcs_rom(const uint8_t* bytes,size_t length){
    HardwareAccess access;if(!access)return false;
    try{
        auto next=std::make_unique<gdl::Dcs2>(bytes,length);
        retire_dcs_stats();
        dcs=std::move(next);native_dcs_completions.clear();pending_dcs_completion=false;connect_vegas();connect_ioasic();
        dcs->set_run_ahead(dcs_run_ahead);
        return dcs_result(dcs->reset_line(vegas_io.reset_level(gdl::VegasResetLine::Audio)));
    }catch(const std::exception& e){error_detail=e.what();error=error_detail.c_str();return false;}
}
void gdl_hardware_detach_dcs(void){
    HardwareAccess access;access.checked();ioasic.set_dcs(nullptr);retire_dcs_stats();
    native_dcs_completions.clear();pending_dcs_completion=false;dcs.reset();
}
bool gdl_native_dcs_submit(const uint16_t* words,size_t count,
                           gdl_native_dcs_completion completion,void* opaque){
    HardwareAccess access;if(!access)return false;
    if(!words||!count)return reject("native DCS command requires nonempty word input");
    if(!dcs)return reject("native DCS command requires an attached DCS board");
    uint16_t pending_reply=0;
    if(dcs->peek_output(pending_reply)&&pending_reply==0x000a){
        uint16_t control=0,consumed=0;
        if(!dcs->control_read(control)||!dcs->data_read(consumed)||
           !dcs->acknowledge()||consumed!=0x000a)
            return dcs_result(false);
    }
    NativeDcsSubmission submission{completion,opaque,{}};
    for(size_t i=0;i<count;++i)submission.words.push_back(words[i]);
    native_dcs_completions.push_back(std::move(submission));
    if(!pump_native_dcs_submission()){
        native_dcs_completions.pop_back();
        return false;
    }
    error="";return true;
}
bool gdl_native_dcs_control(uint16_t* value){
    HardwareAccess access;if(!access)return false;
    if(!value||!dcs)return reject("native DCS status requires an attached board and destination");
    return dcs_result(dcs->control_read(*value));
}
bool gdl_native_dcs_reset(bool asserted){
    HardwareAccess access;if(!access)return false;
    if(!dcs)return reject("native DCS reset requires an attached board");
    if(asserted){native_dcs_completions.clear();pending_dcs_completion=false;}
    return dcs_result(dcs->reset_line(asserted));
}
bool gdl_native_ioasic_input(unsigned port,uint32_t* value){
    HardwareAccess access;if(!access)return false;
    if(!value)return reject("native IOASIC input requires a destination");
    connect_ioasic();
    return ioasic_result(ioasic.input_port(port,*value));
}
void gdl_hardware_set_dcs_pcm_callback(void (*callback)(const int16_t*,size_t,uint32_t,uint32_t,void*),void* opaque){
    HardwareAccess access;access.checked();
    pcm_callback=callback;pcm_opaque=opaque;
}
void gdl_hardware_set_dcs_stems(const uint8_t* roles,unsigned count){
    // Light: stores the request; the board applies it at its next outermost call (safe from inside a PCM callback).
    stem_roles_wanted.assign(roles,roles+(roles?count:0u));
    if(dcs){
        std::vector<gdl::StemRole> list;
        for(const uint8_t role:stem_roles_wanted)list.push_back(gdl::StemRole(role));
        dcs->set_stem_roles(std::move(list));
    }
}
void gdl_hardware_set_dcs_stem_callback(void (*callback)(const int16_t*,const int16_t* const*,unsigned,size_t,uint32_t,uint32_t,void*),void* opaque){
    stem_callback=callback;stem_opaque=opaque;
}
unsigned gdl_hardware_dcs_stem_state(uint64_t* blocks,uint64_t* desyncs,double* shadow_seconds,uint64_t* fifo_overflow){
    if(!dcs){if(blocks)*blocks=0;if(desyncs)*desyncs=0;if(shadow_seconds)*shadow_seconds=0;if(fifo_overflow)*fifo_overflow=0;return 0;}
    if(fifo_overflow)*fifo_overflow=dcs->stem_stats().fifo_overflow;
    if(shadow_seconds)*shadow_seconds=dcs->stem_stats().replay_seconds;
    if(blocks)*blocks=dcs->stem_stats().blocks;
    if(desyncs)*desyncs=dcs->stem_stats().desyncs;
    return dcs->stem_shadow_count();
}
void gdl_hardware_set_dcs_instruction_callback(void (*callback)(uint16_t,uint32_t,void*),void* opaque){
    HardwareAccess access;access.checked();
    dcs_instruction_callback=callback;dcs_instruction_opaque=opaque;connect_dcs_trace();
}
bool gdl_hardware_copy_dcs_program(uint32_t* words,size_t count){
    HardwareAccess access;if(!access)return false;
    if(!dcs)return reject("DSP program diagnostics require an attached DCS board");
    if(!words||count!=0x4000)return reject("DSP program destination must contain exactly 16384 words");
    // Run-ahead may hold speculative stores to program SRAM: return to bus time.
    dcs->set_run_ahead(dcs_run_ahead);
    for(unsigned pc=0;pc<0x4000;++pc)words[pc]=dcs->read_program(uint16_t(pc));
    error="";return true;
}
void gdl_hardware_set_frame_callback(void (*callback)(const uint32_t*,uint32_t,uint32_t,uint64_t,uint64_t,uint64_t,void*),void* opaque){
    HardwareAccess access;access.checked();
    frame_callback=callback;frame_opaque=opaque;
}
void gdl_hardware_set_frame_take_callback(void (*callback)(void*,uint32_t,uint32_t,uint64_t,uint64_t,uint64_t,void*),void* opaque){
    HardwareAccess access;access.checked();
    frame_take_callback=callback;frame_take_opaque=opaque;
}
bool gdl_hardware_video_pci_irq(void){HardwareAccess access;access.checked();return voodoo_pci_irq;}
bool gdl_hardware_set_render_options(unsigned workers,unsigned anisotropy){
    HardwareAccess access;if(!access)return false;
    if(workers>8||(anisotropy!=1&&anisotropy!=2&&anisotropy!=4&&anisotropy!=8&&anisotropy!=16))return reject("invalid host renderer options");
    if(voodoo&&!voodoo_result([&]{voodoo->raster().set_render_options(workers,anisotropy);}))return false;
    host_render_workers=workers;host_anisotropy=anisotropy;return true;
}
bool gdl_hardware_video_diagnostics(gdl_video_diagnostics *state){
    HardwareAccess access;if(!access)return false;
    if(!state||!voodoo)return reject("video diagnostics require an initialized device and destination");
    const auto d=voodoo->diagnostic_state();
    *state={d.bus_ticks,d.frames,d.draws,d.swaps,d.packets,d.refresh_attoseconds,
        d.invalid_reads,d.invalid_writes,d.ignored_fifo_writes,d.status,d.init_enable,
        d.width,d.height,d.fifo_pointer,d.fifo_depth,d.fifo_holes,d.pci_words,
        d.memory_words,d.swaps_pending,d.busy,d.vblank,d.pci_irq,d.stalled,d.timing_configured};
    return true;
}
bool gdl_hardware_read(uint32_t p,unsigned size,uint64_t* value){
    last_unmapped=false;
    if(size==4&&!(p&3)&&decoded_generation==decode_generation&&voodoo_fast_valid&&voodoo&&value&&
       uint64_t(p)>=voodoo_fast_phys_base&&uint64_t(p)+4<=voodoo_fast_phys_end){
        const uint32_t address=voodoo_fast_addr_hi|(uint32_t(uint64_t(p)-voodoo_fast_phys_base)&voodoo_fast_addr_mask);
        if(address>=voodoo_fast_bar&&uint64_t(address)+4<=uint64_t(voodoo_fast_bar)+0x1000000u){
            HardwareAccess access(device_bit(DevVoodoo));if(!access)return false;
            ++clock_stats.accesses;++clock_stats.access_voodoo;
            const uint32_t off=address-voodoo_fast_bar;
            return voodoo_result([&]{
                *value=voodoo->read(off,0xffffffffu);
            });
        }
    }
    Route route;HardwareAccess access(access_devices(p,size,false,route));if(!access)return false;
    ++clock_stats.accesses;if(p>=Base&&p<Base+0x340)++clock_stats.access_nile;
    if(!value||(size!=1&&size!=2&&size!=4&&size!=8))return reject("invalid bus read width");
    if(p&(size-1))return reject("unaligned bus read");
    if(p>=Base&&uint64_t(p)+size<=uint64_t(Base)+0x200){
        unsigned off=p-Base;uint32_t lo=0,hi=0;
        if(!read_reg(off&~3u,lo))return false;
        if(size==8){if(!read_reg(off+4,hi))return false;*value=lo|(uint64_t(hi)<<32);}
        else *value=(lo>>((off&3)*8))&(size==4?0xffffffffULL:((1ULL<<(size*8))-1));
        return true;
    }
    if(p>=Base+0x300&&uint64_t(p)+size<=uint64_t(Base)+0x340){
        unsigned off=p-(Base+0x300);
        if((off&7)||size>4)return reject("unsupported UART lane");
        uint8_t v=0;if(!read_uart(off/8,v))return false;*value=v;return true;
    }
    if(p>=Base+0x200&&uint64_t(p)+size<=uint64_t(Base)+0x300)
        return config_transfer(0,p-Base-0x200,size,*value,false);
    if(pci_window(p,size,*value,false,route))return true;
    // Nile windows and chip selects are decoded first, as they are installed
    // over the fixed ROM mapping on the board.
    if(boot_rom_read(p,size,*value)){last_unmapped=false;error="";return true;}
    // MAME always has the boot EPROM mapped; a missing image is not unmapped.
    if(p>=BootRomBase&&uint64_t(p)+size<=uint64_t(BootRomBase)+BootRomSize)last_unmapped=false;
    return false;
}
bool gdl_hardware_write(uint32_t p,unsigned size,uint64_t value){
    last_unmapped=false;
    // Fast path for aligned 32-bit Voodoo2 PCI memory writes (99%+ of all MMIO writes).
    if(size==4&&!(p&3)&&decoded_generation==decode_generation&&voodoo_fast_valid&&voodoo&&
       uint64_t(p)>=voodoo_fast_phys_base&&uint64_t(p)+4<=voodoo_fast_phys_end){
        const uint32_t address=voodoo_fast_addr_hi|(uint32_t(uint64_t(p)-voodoo_fast_phys_base)&voodoo_fast_addr_mask);
        if(address>=voodoo_fast_bar&&uint64_t(address)+4<=uint64_t(voodoo_fast_bar)+0x1000000u){
            HardwareAccess access(device_bit(DevVoodoo));if(!access)return false;
            ++clock_stats.accesses;++clock_stats.access_voodoo;
            const uint32_t off=address-voodoo_fast_bar;
            return voodoo_result([&]{
                voodoo->write(off,uint32_t(value),0xffffffffu);
                while(voodoo->stalled()){
                    const uint32_t wait=voodoo->cpu_cycles_until_progress();
                    if(!wait)throw std::runtime_error("stalled FIFO has no scheduled progress event");
                    if(!cpu_wait_callback)throw std::runtime_error("Voodoo FIFO stall requires a main-CPU cycle callback");
                    cpu_wait_callback(wait,cpu_wait_opaque);
                }
            });
        }
    }
    Route route;HardwareAccess access(access_devices(p,size,true,route));if(!access)return false;
    ++clock_stats.accesses;if(p>=Base&&p<Base+0x340)++clock_stats.access_nile;
    if(size!=1&&size!=2&&size!=4&&size!=8)return reject("invalid bus write width");
    if(p&(size-1))return reject("unaligned bus write");
    if(p>=Base&&uint64_t(p)+size<=uint64_t(Base)+0x200){
        unsigned off=p-Base;
        if(size==8){
            if(!validate_write(off,uint32_t(value),0xffffffffu)||
               !validate_write(off+4,uint32_t(value>>32),0xffffffffu))return false;
            write_reg(off,uint32_t(value),0xffffffffu);
            return write_reg(off+4,uint32_t(value>>32),0xffffffffu);
        }
        unsigned shift=(off&3)*8;
        uint32_t mask=size==4?0xffffffffu:uint32_t(((1ULL<<(size*8))-1)<<shift);
        return write_reg(off&~3u,uint32_t(value<<shift),mask);
    }
    if(p>=Base+0x300&&uint64_t(p)+size<=uint64_t(Base)+0x340){
        unsigned off=p-(Base+0x300);
        if((off&7)||size>4)return reject("unsupported UART lane");
        return write_uart(off/8,uint8_t(value));
    }
    if(p>=Base+0x200&&uint64_t(p)+size<=uint64_t(Base)+0x300)
        return config_transfer(0,p-Base-0x200,size,value,true);
    return pci_window(p,size,value,true,route);
}
unsigned gdl_hardware_uart_read_output(char* buffer,unsigned capacity){
    HardwareAccess access;access.checked();
    if(!buffer)return 0;
    unsigned n=std::min<unsigned>(capacity,unsigned(output.size()));
    for(unsigned i=0;i<n;++i){buffer[i]=output.front();output.pop_front();}
    return n;
}
}

namespace gdl {
void hardware_checkpoint_barrier() {
    if(advance_depth||access_depth||catchup_depth||!native_dcs_completions.empty())
        throw std::runtime_error("hardware checkpoint is not at a safe boundary");
    if(!sync_devices(AllDevices))throw std::runtime_error(error);
    if(dcs)dcs->settle();
}
void hardware_network_state(StateArchive& ar) {
    if(advance_depth||access_depth||catchup_depth||!native_dcs_completions.empty())
        throw std::runtime_error("hardware checkpoint is not at a safe boundary");
    if(!ar.reading()&&!sync_devices(AllDevices))throw std::runtime_error(error);
    const auto expected_boot=checkpoint_hash(boot_rom);auto boot=expected_boot;ar(boot);
    if(boot!=expected_boot)throw std::runtime_error("checkpoint boot ROM mismatch");
    ar(regs,remain,pending,lines,pci,sdram_target,pic_base_time,voodoo_pci_irq);
    ++decode_generation;
    auto device=[&](auto& pointer) {
        bool present=bool(pointer);ar(present);
        if(present!=bool(pointer))throw std::runtime_error("checkpoint device profile mismatch");
        if(pointer)pointer->state(ar);
    };
    device(uart);device(ide);ar(vegas_io,ioasic);device(dcs);device(voodoo);
    if(ar.reading()) {
        deferred_ticks=quiet_remaining=0;applied.fill(0);bound.fill(0);bound_valid=0;
        quiet_valid=routing_valid=false;error="";error_detail.clear();output.clear();
        pending_dcs_completion=false;update();
    }
}
}
