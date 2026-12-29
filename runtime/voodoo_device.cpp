// SPDX-License-Identifier: BSD-3-Clause
// Voodoo device/FIFO/scanout behavior adapted from MAME0.289 voodoo.cpp and
// voodoo_2.cpp, copyright Aaron Giles. Beam-position and screen-period rules
// follow MAME screen.cpp (Aaron Giles). The original raster
// arithmetic lives in VoodooRaster; no guest graphics API is replaced by HLE.
#include "voodoo_device.h"
#include "voodoo_raster.h"
#include "voodoo_setup_math.h"
#include "voodoo_scanout.h"
#include "voodoo_fifo.h"
#include "glide_bridge.h"
#ifdef _WIN32
#include "gpu/live_renderer.h"
#include "video_output.h"
#endif
#include "emu.h"
namespace voodoo { class save_proxy; }
#include "voodoo_regs.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace gdl::graphics {
namespace {
using R=::voodoo::voodoo_regs;
constexpr uint64_t second=1000000000000000000ull;
constexpr uint64_t bus_hz=100000000, gpu_hz=90000000, cpu_hz=250000000;
constexpr uint64_t bus_tick=second/bus_hz, gpu_tick=second/gpu_hz;
#include "voodoo_readers.h"
[[noreturn]] void fail(const std::string& message) {
    throw std::runtime_error("Voodoo2 device: "+message);
}

// MAME uses integral attoseconds per GPU clock, including its truncation at
//90MHz. A seconds/fraction pair avoids long-run overflow and floating drift.
struct Time {
    uint64_t sec=0,atto=0;
    friend bool operator==(Time a,Time b){return a.sec==b.sec&&a.atto==b.atto;}
    friend bool operator<(Time a,Time b){return a.sec<b.sec||(a.sec==b.sec&&a.atto<b.atto);}
    friend bool operator<=(Time a,Time b){return a<b||a==b;}
    Time plus(uint64_t seconds,uint64_t attoseconds) const {
        seconds+=attoseconds/second;attoseconds%=second;
        uint64_t fraction=atto+attoseconds;
        if(fraction>=second){fraction-=second;++seconds;}
        if(seconds>std::numeric_limits<uint64_t>::max()-sec)fail("clock overflow");
        return {sec+seconds,fraction};
    }
    Time plus_atto(uint64_t delta)const{return plus(0,delta);}
    Time plus_bus(uint64_t ticks)const{return plus(ticks/bus_hz,(ticks%bus_hz)*bus_tick);}
    Time plus_gpu(uint64_t ticks)const{return plus(ticks/gpu_hz,(ticks%gpu_hz)*gpu_tick);}
};
uint64_t short_delta(Time later,Time earlier) {
    if(later<earlier)return 0;
    uint64_t sec=later.sec-earlier.sec,atto;
    if(later.atto<earlier.atto){--sec;atto=second+later.atto-earlier.atto;}
    else atto=later.atto-earlier.atto;
    if(sec>=18)return std::numeric_limits<uint64_t>::max();
    return sec*second+atto;
}
uint64_t difference(uint64_t a,uint64_t b){return a>b?a-b:b-a;}
// Only raster handlers are eligible for a shared device FP scope. Interrupt,
// swap, timing and FIFO-control handlers can call the owner; they must observe
// the caller CPU environment exactly as before this host-only optimization.
bool raster_only_register(uint16_t target) {
    static const auto eligible=[] {
        std::array<bool,256> flags{};
        for(unsigned index=0;index<flags.size();++index) {
            const auto handler=glide::register_info(uint16_t(index*4)).id;
            flags[index]=handler>=glide::RegisterHandler::passive&&handler<=glide::RegisterHandler::nop;
        }
        return flags;
    }();
    return eligible[target&255];
}
// Register read handlers, resolved once from the generated reader names so a
// read selects its handler without comparing strings.
enum class Reader:uint8_t { status,fbiinit2,vretrace,hvretrace,cmdfifoptr,cmdfifodepth,cmdfifoholes,passive,stats,invalid,unknown };
const std::array<Reader,256> reader_kinds=[] {
    std::array<Reader,256> kinds{};
    static constexpr std::pair<std::string_view,Reader> names[]={
        {"status",Reader::status},{"fbiinit2",Reader::fbiinit2},{"vretrace",Reader::vretrace},{"hvretrace",Reader::hvretrace},
        {"cmdfifoptr",Reader::cmdfifoptr},{"cmdfifodepth",Reader::cmdfifodepth},{"cmdfifoholes",Reader::cmdfifoholes},
        {"passive",Reader::passive},{"stats",Reader::stats},{"invalid",Reader::invalid}};
    for(unsigned index=0;index<256;++index) {
        kinds[index]=Reader::unknown;
        for(const auto& entry:names)if(std::string_view(raster_readers[index])==entry.first){kinds[index]=entry.second;break;}
    }
    return kinds;
}();
uint32_t bits(uint32_t x,unsigned start,unsigned count=1) {
    return (x>>start)&(count==32?~0u:((1u<<count)-1));
}
// Renderer selection, read once from the environment (no command-line plumbing):
//   GDL_RENDERER=soft   legacy name for the arcade-exact software path (default)
//   GDL_RENDERER=arcade-exact explicit name for the oracle software path
//   GDL_RENDERER=native readable geometry/state goes to the native adapter
//   GDL_RENDERER=both   software rasteriser draws and stays authoritative for the
//                       guest; the Direct3D 12 renderer draws what is displayed
//   GDL_RENDERER=gpu    the software rasteriser shades no pixels; costs, registers,
//                       texture memory and the LFB shadow are still maintained
//   GDL_RENDER_SCALE=N  internal resolution multiple for both/gpu (1..16)
//   GDL_RENDER_EXACT=1  bit-exact dithered RGB565 framebuffer on the GPU
//   GDL_RENDER_STATS=exact|fast  (gpu mode) exact: the four after-test pixel
//                       statistics registers keep the software values through a
//                       depth/alpha-test-only software pass; fast: no software
//                       pixel work at all, those registers do not count game triangles
//   GDL_RENDER_LOG=1    print renderer statistics to stderr at exit
enum class RenderMode { soft,both,gpu };
struct RenderConfig {
    RenderMode mode=RenderMode::soft;
    unsigned scale=1;
    bool exact=false,statistics=false,read_statistics=false,exact_pixel_statistics=false;
};
const RenderConfig& render_config() {
    static const RenderConfig config=[] {
        RenderConfig c;
        const char* mode=std::getenv("GDL_RENDERER");
        const std::string_view name=mode?mode:"";
        if(name=="native")
            fail("GDL_RENDERER=native cannot initialize the Voodoo arcade oracle");
        if(name.empty()||name=="soft"||name=="arcade-exact")c.mode=RenderMode::soft;
        else if(name=="both")c.mode=RenderMode::both;
        else if(name=="gpu")c.mode=RenderMode::gpu;
        else fail("GDL_RENDERER must be native, arcade-exact, soft, both or gpu");
        if(const char* scale=std::getenv("GDL_RENDER_SCALE");scale&&*scale) {
            long value=std::strtol(scale,nullptr,10);
#ifdef _WIN32
            // "match": the smallest multiple whose 384 lines cover the primary display's height.
            if(std::string_view(scale)=="match")value=std::clamp<long>((gpu::primary_display_height()+383)/384,1,16);
#endif
            if(value<1||value>16)fail("GDL_RENDER_SCALE must be 1..16 or match");
            c.scale=unsigned(value);
        }
        if(const char* exact=std::getenv("GDL_RENDER_EXACT"))c.exact=*exact&&std::string_view(exact)!="0";
        c.statistics=std::getenv("GDL_RENDER_LOG")!=nullptr;
        if(const char* stats=std::getenv("GDL_RENDER_STATS");stats&&*stats) {
            const std::string_view value=stats;
            if(value=="exact")c.exact_pixel_statistics=true;
            else if(value=="fast")c.exact_pixel_statistics=false;
            else fail("GDL_RENDER_STATS must be exact or fast");
        }
        c.read_statistics=std::getenv("GDL_VOODOO_READ_STATS")!=nullptr;
#ifndef _WIN32
        if(c.mode!=RenderMode::soft)fail("the Direct3D 12 renderer is only available on Windows");
#endif
        return c;
    }();
    return config;
}

// Ordered record stream of every executed device operation (format:
// docs/gpu_renderer.md). Two optional consumers: a GDL_VOODOO_DUMP=<file>
// capture and the live GPU renderer. It is a pure observer of the device: it
// never changes device state, costs or timing. With neither consumer the
// device holds a null pointer and none of this code runs.
struct VoodooDump {
    enum Tag:uint32_t { reg=1,vertex=2,texture=3,lfb=4,swap=5,frame=6,partial=7,layout=8,clut=9,fbraw=10,init_enable=11,lfb_read=12,reset=13 };
    std::FILE* file=nullptr;
#ifdef _WIN32
    std::unique_ptr<gpu::LiveRenderer> live;
#endif
    std::vector<uint32_t> pending;
    uint32_t pending_tag=0,next_address=0;
    explicit VoodooDump(const char* path) {
        if(path&&*path) {
            file=std::fopen(path,"wb");
            if(!file)fail(std::string("cannot create GDL_VOODOO_DUMP file ")+path);
            std::setvbuf(file,nullptr,_IOFBF,size_t(8)<<20);
            const uint32_t header[4]={0x564c4447u,0x31504d44u,1u,0u}; // "GDLVDMP1", version, flags
            std::fwrite(header,4,4,file);
        }
#ifdef _WIN32
        if(render_config().mode!=RenderMode::soft)live=gpu::LiveRenderer::create(render_config().scale,render_config().exact);
#endif
    }
    ~VoodooDump() {
        try{if(file)flush();}catch(...){}
        if(file)std::fclose(file);
        stop_live();
    }
    // Drains and joins the GPU renderer thread (stop_live_renderer). Also the fallback in the destructor.
    void stop_live() {
#ifdef _WIN32
        if(!live)return;
        const std::string text=render_config().statistics?live->statistics():std::string();
        live.reset();
        if(!text.empty())std::fprintf(stderr,"%s\n",text.c_str());
#endif
    }
    // The capture file goes through `pending`; the live renderer gets the same
    // words written straight into its ring (no intermediate copy).
    void flush() {
        if(pending_tag) {
            const uint32_t head=pending_tag|(uint32_t(pending.size())<<8);
            pending_tag=0;
            std::fwrite(&head,4,1,file);std::fwrite(pending.data(),4,pending.size(),file);
            pending.clear();
        }
#ifdef _WIN32
        if(live)live->publish();
#endif
    }
    void record(uint32_t tag,const uint32_t* words,size_t count) {
        if(count>=(1u<<24))fail("GDL_VOODOO_DUMP record too large");
        if(file) {
            flush();
            const uint32_t head=tag|(uint32_t(count)<<8);
            std::fwrite(&head,4,1,file);if(count)std::fwrite(words,4,count,file);
        }
#ifdef _WIN32
        if(live)live->record(tag,words,count);
#endif
    }
    void record(uint32_t tag,std::initializer_list<uint32_t> words){record(tag,words.begin(),words.size());}
    void open(uint32_t tag){if(pending_tag!=tag||pending.size()>=65536){flush();pending_tag=tag;}}
    void pair(uint32_t tag,uint32_t a,uint32_t b) {
        if(file){open(tag);pending.push_back(a);pending.push_back(b);}
#ifdef _WIN32
        if(live)live->append2(tag,a,b);
#endif
    }
    void triple(uint32_t tag,uint32_t a,uint32_t b,uint32_t c) {
        if(file){open(tag);pending.push_back(a);pending.push_back(b);pending.push_back(c);}
#ifdef _WIN32
        if(live)live->append3(tag,a,b,c);
#endif
    }
    // Consecutive word writes share one record: [first byte offset, words...].
    void run(uint32_t tag,uint32_t byte_offset,uint32_t value) {
        if(file) {
            if(pending_tag!=tag||byte_offset!=next_address||pending.size()>=65536){flush();pending_tag=tag;pending.push_back(byte_offset);}
            pending.push_back(value);next_address=byte_offset+4;
        }
#ifdef _WIN32
        if(live)live->append_run(tag,byte_offset,value);
#endif
    }
    void sync(){flush();if(file)std::fflush(file);}
};
// The dump once voodoo_dump() has made it (stop_live_renderer must not create one).
std::atomic<VoodooDump*> g_dump_made{nullptr};
VoodooDump* voodoo_dump() {
    static const std::unique_ptr<VoodooDump> dump=[]()->std::unique_ptr<VoodooDump> {
        const char* path=std::getenv("GDL_VOODOO_DUMP");
        if((path&&*path)||render_config().mode!=RenderMode::soft)return std::make_unique<VoodooDump>(path);
        return nullptr;
    }();
    g_dump_made.store(dump.get());
    return dump.get();
}
}

struct VoodooDevice::Impl {
    Callbacks callbacks;
    VoodooRaster pixels;
    CommandFifo command{pixels.framebuffer_storage()};
    WordFifo pci;
    WordFifo memory{std::span<uint8_t>{}};
    glide::Decoder decoder;
    struct CommandDecodeScratch { std::vector<uint32_t> words;glide::Packet packet; } command_scratch;
    bool command_scratch_active=false;
    // words_needed of the incomplete packet at the command FIFO read pointer. A
    // header-only decode is a pure function of (header word, read pointer), so a
    // matching key reuses it while the guest streams the rest of the packet.
    struct PendingHeader { bool valid=false;uint32_t header=0,read_pointer=0;size_t needed=0; } pending_header;
    Time now{};
    // Recomputed after every architectural access or handled event. No GPU or
    // screen event can occur during a smaller advance than this lower bound.
    // Mutable: quiet_bus_ticks() (const) fills the same cache advance_bus uses.
    mutable bool deadline_cached=false;
    mutable uint64_t event_remaining=0;
    uint32_t event_inputs_gen=0;
    // The deadline cache is invalid while an access runs (owner callbacks may
    // advance the device and must recompute it, as before). Afterwards it is
    // restored only when the access changed neither the clock nor any input of
    // next_event() (tracked by event_inputs_gen), avoiding a 120-byte copy/memcmp.
    struct DeadlineScope {
        Impl& p;bool was_cached;uint64_t remaining;uint32_t gen;
        explicit DeadlineScope(Impl& impl)
            :p(impl),was_cached(impl.deadline_cached),remaining(impl.event_remaining),gen(impl.event_inputs_gen) {
            p.deadline_cached=false;
        }
        ~DeadlineScope() {
            if(was_cached&&!p.deadline_cached&&p.event_inputs_gen==gen){p.event_remaining=remaining;p.deadline_cached=true;}
            else p.deadline_cached=false;
        }
    };

    std::optional<Time> operation_end;
    std::optional<Time> blank_start,blank_stop;
    Time screen_end{0,second/57},scanline_zero{0,second/57};
    uint64_t period=second/57,phase=0;
    uint32_t htotal=512,vtotal=384,width=512,height=384;
    uint32_t xoffs=0,yoffs=0,visible_bottom=383,visible_right=511,vsyncstart=0;
    uint64_t scantime=period/384,pixeltime=period/(512*384);
    uint32_t init_en=0,swaps_pending=0,blank_count=0,swap_command=0;
    bool in_flush=false,is_stalled=false,is_vblank=false,irq=false;
    bool swap_pending=false,timing_configured=false;
    uint64_t frame_count=0,packet_count=0,invalid_reads=0,invalid_writes=0,ignored_fifo_writes=0;
    uint64_t ignored_initialization_writes=0;
    std::array<uint32_t,33> clut{};
    std::array<uint8_t,32> dac{},red{},blue{};
    std::array<uint8_t,64> green{};
    uint8_t dac_result=0;
    bool clut_dirty=true;
    // RGB565 -> RGBA scanout colour for every pixel value, derived from red/green/blue (rebuilt when the
    // CLUT is recomputed): one lookup per pixel instead of three (Linux profile 2026-12-11).
    std::vector<uint32_t> scanout_lut;bool scanout_lut_dirty=true;
    int32_t last_partial_scanline=0;
    Frame scanout;
    VoodooDump* const dump=voodoo_dump();
    // Non-null when the GPU renderer draws what is displayed (both, gpu).
#ifdef _WIN32
    gpu::LiveRenderer* const live=dump?dump->live.get():nullptr;
#else
    void* const live=nullptr;
#endif
    Frame gpu_scanout;
#ifdef _WIN32
    gpu::LiveRenderer::FrameInfo last_request;
    bool last_request_valid=false;
    // Completed GPU frames -> frame callback, in request order. wait_all is used
    // only by the end-of-run drain (video_output.h) after the simulation stopped.
    void deliver_gpu_frames(bool wait_all) {
        if(!live||!callbacks.frame)return;
        // The latest scanout may be GPU-only or skipped during fast loading.
        // Fetch its pixels once if FrameStore::save_last now needs them.
        if(wait_all&&last_request_valid&&!last_request.cpu_copy&&cpu_frames_requested()) {
            last_request.cpu_copy=true;last_request_valid=false;
            live->request_frame(last_request);
        }
        gpu::LiveRenderer::FrameInfo info;
        while(live->take_frame(info,gpu_scanout.rgba,wait_all)) {
            gpu_scanout.width=info.width*live->scale();gpu_scanout.height=info.height*live->scale();
            gpu_scanout.sequence=info.sequence;gpu_scanout.bus_ticks=info.bus_ticks;
            gpu_scanout.refresh_attoseconds=info.refresh_attoseconds;
            if(callbacks.frame_owned)callbacks.frame_owned(gpu_scanout);   // may take the pixels (no copy)
            else callbacks.frame(gpu_scanout);
        }
    }
    static inline std::atomic<Impl*> live_owner{nullptr};
    static void drain_frames(){if(Impl* owner=live_owner.load())owner->deliver_gpu_frames(true);}
    static void forget_live(){pending_frame_drain.store(nullptr);live_owner.store(nullptr);}
#endif
    std::array<uint64_t,256> read_counts{};
    // Reads that would have observed pixels of triangles the software rasteriser skipped (gpu mode).
    uint64_t unserved_lfb_reads=0,unserved_statistics_reads=0;
    const uint32_t statistics_zero_mask=[]{const char* v=std::getenv("GDL_VOODOO_STATS_ZERO");return v?uint32_t(std::strtoul(v,nullptr,0)):0u;}();
    const uint64_t statistics_zero_after=[]{const char* v=std::getenv("GDL_VOODOO_STATS_ZERO_AFTER");return v?std::strtoull(v,nullptr,0):0ull;}();
    uint64_t stats_reads_seen=0;
    const char* const progress_file=std::getenv("GDL_VOODOO_PROGRESS_FILE");
    // Diagnostic (GDL_FRAME_TIME_LOG=path): host steady-clock nanoseconds at every scanout, one line each,
    // for frame-time percentiles and hitch hunting (read once at start; no cost when unset).
    std::FILE* const frame_time_log=[]{const char* v=std::getenv("GDL_FRAME_TIME_LOG");return v&&*v?std::fopen(v,"w"):nullptr;}();
    // GDL_VOODOO_STATS_VALUE: the value returned for the masked registers (default 0).
    const uint32_t statistics_forced_value=[]{const char* v=std::getenv("GDL_VOODOO_STATS_VALUE");return v?uint32_t(std::strtoul(v,nullptr,0)):0u;}();
    uint64_t lfb_read_count=0,lfb_read_hash=1469598103934665603ull,stats_read_hash=1469598103934665603ull;
    ~Impl() {
        if(frame_time_log)std::fclose(frame_time_log);
#ifdef _WIN32
        Impl* self=this;
        if(live_owner.compare_exchange_strong(self,nullptr))pending_frame_drain.store(nullptr);
#endif
        if(!render_config().read_statistics)return;
        std::fprintf(stderr,"VOODOO register reads:");
        for(unsigned i=0;i<256;++i)if(read_counts[i])
            std::fprintf(stderr," %s(0x%03x)=%llu",glide::register_info(uint16_t(i*4)).name,i*4,(unsigned long long)read_counts[i]);
        std::fprintf(stderr," lfb=%llu lfb_value_hash=%016llx stats_value_hash=%016llx skipped_triangles=%llu lfb_reads_after_skip=%llu statistics_reads_after_skip=%llu\n",
            (unsigned long long)lfb_read_count,(unsigned long long)lfb_read_hash,(unsigned long long)stats_read_hash,
            (unsigned long long)pixels.skipped_triangles(),(unsigned long long)unserved_lfb_reads,(unsigned long long)unserved_statistics_reads);
    }
    std::array<uint32_t,13> dumped_layout{};
    std::array<uint8_t,128> dumped_clut{};
    bool dumped_clut_valid=false;
    void dump_layout() {
        const auto l=pixels.device_layout();
        const std::array<uint32_t,13> now_layout={l.rowpixels,l.color_offsets[0],l.color_offsets[1],l.color_offsets[2],
            l.auxiliary,l.front_buffer,l.back_buffer,l.lfb_stride_log2,uint32_t(l.yorigin),width,height,xoffs,yoffs};
        if(now_layout!=dumped_layout){dumped_layout=now_layout;dump->record(VoodooDump::layout,now_layout.data(),now_layout.size());}
    }
    void texture_write(uint32_t byte_offset,uint32_t value) {
        if(dump)dump->run(VoodooDump::texture,byte_offset,value);
        pixels.write_texture(byte_offset,value);
    }
    void lfb_write(uint32_t byte_offset,uint32_t value,uint32_t mask=0xffffffffu) {
        if(dump)dump->triple(VoodooDump::lfb,byte_offset,value,mask);
        pixels.write_lfb(byte_offset,value,mask);
    }

    explicit Impl(Callbacks cb):callbacks(std::move(cb)) {
        pixels.set_device_layout({});
        // device_start stores defaults without recomputing unconfigured RAM.
        store(R::reg_fbiInit0,(1u<<4)|(0x10u<<6),false);
        store(R::reg_fbiInit1,(1u<<1)|(1u<<8)|(1u<<12)|(2u<<20),false);
        store(R::reg_fbiInit2,(1u<<6)|(0x100u<<23),false);
        store(R::reg_fbiInit3,(2u<<13)|(0xfu<<17),false);
        store(R::reg_fbiInit4,1,false);
        for(uint32_t i=0;i<32;++i){uint32_t c=(i<<3)|(i>>2);clut[i]=(i<<24)|(c<<16)|(c<<8)|c;}
        clut[32]=0x20ffffffu;
        if(render_config().mode==RenderMode::gpu)
            pixels.set_pixel_mode(render_config().exact_pixel_statistics?VoodooRaster::PixelMode::tests_only:VoodooRaster::PixelMode::none);
#ifdef _WIN32
        if(live){live_owner.store(this);pending_frame_drain.store(&Impl::drain_frames);}
#endif
        if(dump){dump->record(VoodooDump::reset,{});dump_layout();}
        soft_reset();
    }
    uint32_t reg(unsigned index)const{return pixels.register_value(0,uint8_t(index));}
    void store(unsigned index,uint32_t value,bool recompute=true){pixels.set_device_register(uint8_t(index),value,recompute);}
    bool busy()const{return operation_end.has_value();}
    uint64_t bus_time()const{return now.sec*bus_hz+now.atto/bus_tick;}
    void notify_irq(bool level){irq=level;if(callbacks.pci_irq)callbacks.pci_irq(level);}
    void soft_reset() {
        pixels.write_register(uint16_t(R::reg_nopCMD),3);
        pci.reset();memory.reset();command.set_enable(false);
        // Source software reset deliberately does not clear operation_end,
        // buffer indices, blanking, or command FIFO accounting registers.
    }
    void recompute_memory_fifo() {
        const uint32_t init0=reg(R::reg_fbiInit0),init4=reg(R::reg_fbiInit4);
        const uint32_t first=bits(init4,8,10),last=std::min(bits(init4,18,10),511u);
        if(first<=last&&bits(init0,13)) {
            const uint32_t count=std::min((last+1-first)*1024u,131072u);
            memory.configure(pixels.framebuffer_storage().subspan(first*4096u,count*4u));
        } else memory.configure({});
    }
    uint32_t status()const {
        uint32_t result=std::min(pci.free()/2,63u);
        result|=uint32_t(is_vblank)<<6;
        if(busy())result|=0x380;
        result|=uint32_t(pixels.displayed_buffer())<<10;
        result|=(bits(reg(R::reg_fbiInit0),13)?std::min(memory.free()/2,65535u):65535u)<<12;
        result|=std::min(swaps_pending,7u)<<28;
        return result;
    }
    uint32_t vpos()const {
        return uint32_t((visible_bottom+1+(phase+pixeltime/2)/scantime)%vtotal);
    }
    uint32_t hpos()const{return uint32_t(((phase+pixeltime/2)%scantime)/pixeltime);}
    uint64_t until_position(uint32_t v,uint32_t h=0)const {
        v=(v+vtotal-(visible_bottom+1))%vtotal;
        uint64_t target=uint64_t(v)*scantime+uint64_t(h)*pixeltime;
        if(target<=phase+pixeltime/2)target+=period;
        while(target<=phase)target+=period;
        return target-phase;
    }
    void recompute_timing() {
        const auto hs=::voodoo::reg_hsync<false>(reg(R::reg_hSync));
        const auto vs=::voodoo::reg_vsync<false>(reg(R::reg_vSync));
        const auto bp=::voodoo::reg_back_porch<false>(reg(R::reg_backPorch));
        const auto dim=::voodoo::reg_video_dimensions<false>(reg(R::reg_videoDimensions));
        if(!hs.raw()||!vs.raw()||!bp.raw()||!dim.raw())return;
        const uint32_t new_h=hs.hsync_off()+1+hs.hsync_on()+1,new_v=vs.vsync_off()+vs.vsync_on();
        const uint32_t left=bp.horizontal()+2,top=bp.vertical();
        if(!new_v||left>=new_h||top>=new_v)fail("invalid programmed screen dimensions");
        const uint64_t stdperiod=(second/15750)*new_v,medperiod=(second/25000)*new_v,vgaperiod=(second/31500)*new_v;
        const uint64_t sd=difference(stdperiod,period),md=difference(medperiod,period),vd=difference(vgaperiod,period);
        const uint64_t selected=sd<md&&sd<vd?stdperiod:(md<vd?medperiod:vgaperiod);
        htotal=new_h;vtotal=new_v;xoffs=left;yoffs=top;
        width=dim.xwidth();height=dim.yheight();
        visible_right=std::min(left+(width?width-1:0),htotal-1);
        visible_bottom=std::min(top+(height?height-1:0),vtotal-1);
        // screen_device::configure retains elapsed VBLANK phase unless a
        // shorter period has already expired, in which case it starts now.
        period=selected;if(phase>=period)phase=0;
        scantime=period/vtotal;pixeltime=period/(uint64_t(vtotal)*htotal);
        if(!scantime||!pixeltime)fail("programmed beam clock is not representable");
        vsyncstart=vs.vsync_off();timing_configured=true;
        screen_end=now.plus_atto(period-phase);
        scanline_zero=now.plus_atto(until_position(0));
        if(vpos()==0)last_partial_scanline=0;
        blank_start=now.plus_atto(until_position(vsyncstart));
        ++event_inputs_gen;
        const uint32_t fw=visible_right-xoffs+1,fh=visible_bottom-yoffs+1;
        if(scanout.width!=fw||scanout.height!=fh) {
            scanout.width=fw;scanout.height=fh;scanout.rgba.assign(size_t(fw)*fh,0xff000000u);
            last_partial_scanline=0;
        }
    }
    void update_clut() {
        if(!clut_dirty)return;
        if((clut[32]&0xffffffu)==0&&(clut[31]&0xffffffu)!=0)clut[32]=0x20ffffffu;
        auto interpolate=[&](uint32_t c,unsigned shift)->uint8_t {
            return uint8_t((bits(clut[c>>3],shift,8)*(8-(c&7))+bits(clut[(c>>3)+1],shift,8)*(c&7))>>3);
        };
        for(uint32_t c=0;c<32;++c){uint32_t expanded=(c<<3)|(c>>2);red[c]=interpolate(expanded,16);blue[c]=interpolate(expanded,0);}
        for(uint32_t c=0;c<64;++c)green[c]=interpolate((c<<2)|(c>>4),8);
        clut_dirty=false;scanout_lut_dirty=true;
    }
    void update_partial(int32_t line) {
        if(!timing_configured||!callbacks.frame||line<last_partial_scanline)return;
        const int32_t first=std::max<int32_t>(last_partial_scanline,yoffs);
        const int32_t last=std::min<int32_t>(line,visible_bottom);
        const bool blank=bits(reg(R::reg_fbiInit1),12);
        pixels.flush();update_clut();
        if(dump&&first<=last) {
            std::array<uint8_t,128> tables;
            std::copy(red.begin(),red.end(),tables.begin());std::copy(green.begin(),green.end(),tables.begin()+32);
            std::copy(blue.begin(),blue.end(),tables.begin()+96);
            if(!dumped_clut_valid||tables!=dumped_clut) {
                dumped_clut=tables;dumped_clut_valid=true;
                uint32_t words[32];
                for(unsigned i=0;i<32;++i)words[i]=uint32_t(tables[i*4])|(uint32_t(tables[i*4+1])<<8)|(uint32_t(tables[i*4+2])<<16)|(uint32_t(tables[i*4+3])<<24);
                dump->record(VoodooDump::clut,words,32);
            }
            dump_layout();
            dump->record(VoodooDump::partial,{uint32_t(first-int32_t(yoffs)),uint32_t(last-int32_t(yoffs)),uint32_t(blank)});
        }
        // The GPU renderer latches these rows from its own front buffer (the
        // partial record above); the software framebuffer is not displayed.
        if(live){last_partial_scanline=line+1;return;}
        const auto layout=pixels.device_layout();
        const auto framebuffer=pixels.framebuffer_storage();
#if GDL_SCANOUT_AVX2
        static const bool vector_scanout=__builtin_cpu_supports("avx2");
#else
        constexpr bool vector_scanout=false;
#endif
        if(!vector_scanout&&scanout_lut_dirty&&first<=last) {
            scanout_lut.resize(65536);
            for(uint32_t pixel=0;pixel<65536;++pixel)
                scanout_lut[pixel]=uint32_t(red[pixel>>11])|(uint32_t(green[(pixel>>5)&63])<<8)|(uint32_t(blue[pixel&31])<<16)|0xff000000u;
            scanout_lut_dirty=false;
        }
        const uint32_t* const lut=scanout_lut.data();
        for(int32_t y=first;y<=last;++y) {
            const size_t row=size_t(y-int32_t(yoffs))*scanout.width;
            if(blank) {std::fill_n(scanout.rgba.data()+row,scanout.width,0xff000000u);continue;}
            const uint64_t address=uint64_t(layout.color_offsets[layout.front_buffer])+uint64_t(y-int32_t(yoffs))*layout.rowpixels*2;
            if(address+uint64_t(scanout.width)*2>framebuffer.size())fail("scanout leaves framebuffer memory");
            const uint8_t* const source=&framebuffer[address];
            uint32_t* const target=scanout.rgba.data()+row;
#if GDL_SCANOUT_AVX2
            if(vector_scanout) {
                gdl::scanout::convert(target,source,scanout.width,red.data(),green.data(),blue.data());
                continue;
            }
#endif
            for(uint32_t x=0;x<scanout.width;++x)
                target[x]=lut[uint32_t(source[x*2])|(uint32_t(source[x*2+1])<<8)];
        }
        last_partial_scanline=line+1;
    }
    void screen_frame() {
        if(frame_time_log) {
            std::fprintf(frame_time_log,"%lld\n",(long long)std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
            if((frame_count&255)==0)std::fflush(frame_time_log);
        }
        if(busy()&&!bits(reg(R::reg_fbiInit1),12))flush_fifos();
        if(timing_configured) {
            update_partial(int32_t(visible_bottom));
            scanout.sequence=frame_count++;scanout.bus_ticks=bus_time();scanout.refresh_attoseconds=period;
            // Diagnostic (GDL_VOODOO_PROGRESS_FILE): lets an external profiler see which scanout the run has reached.
            if(progress_file&&scanout.sequence%30==0) {
                if(std::FILE* out=std::fopen(progress_file,"w")){std::fprintf(out,"%llu%c",(unsigned long long)scanout.sequence,10);std::fclose(out);}
            }
            if(dump) {
                dump->record(VoodooDump::frame,{uint32_t(scanout.sequence),uint32_t(scanout.sequence>>32),
                    uint32_t(scanout.bus_ticks),uint32_t(scanout.bus_ticks>>32),scanout.width,scanout.height,uint32_t(bool(callbacks.frame))});
                dump->sync();
            }
#ifdef _WIN32
            if(live&&callbacks.frame) {
                // Asynchronous hand-over: frames that the renderer has finished are
                // delivered now, in order (normally the previous scanout); this
                // scanout's image is requested and arrives at the next call. The
                // simulation thread does not wait for the GPU here.
                deliver_gpu_frames(false);
                gpu::LiveRenderer::FrameInfo info;
                info.width=scanout.width;info.height=scanout.height;info.sequence=scanout.sequence;
                info.bus_ticks=scanout.bus_ticks;info.refresh_attoseconds=scanout.refresh_attoseconds;
                // A gallery or soak capture must see every scanout. Otherwise
                // retain timing even for skipped frames so a final readback
                // labels the current GPU image with its own sequence and size.
                const bool capture=cpu_frames_requested();
                const bool skip=!capture&&scanout_run_ahead.load(std::memory_order_relaxed)&&(scanout.sequence&3u)!=0;
                info.cpu_copy=capture||(!skip&&!gpu::LiveRenderer::presenter_attached());
                last_request=info;last_request_valid=true;
                if(!skip)live->request_frame(info);
            } else
#endif
            if(callbacks.frame)callbacks.frame(scanout);
        }
        phase=0;screen_end=now.plus_atto(period);++event_inputs_gen;
    }
    void complete_swap() {
        update_partial(int32_t(vpos()));
        if(dump)dump->record(VoodooDump::swap,{swap_command,blank_count});
        pixels.complete_swap(swap_command,blank_count);
        if(dump)dump_layout();
        if(swaps_pending)--swaps_pending;
        blank_count=0;swap_pending=false;
        if(busy()){operation_end=now;++event_inputs_gen;flush_fifos();}
        check_stall();
    }
    void start_blank() {
        blank_start.reset();++event_inputs_gen;
        if(busy())flush_fifos();
        blank_count=std::min(blank_count+1,250u);
        if(swap_pending&&blank_count>=bits(swap_command,1,8))complete_swap();
        blank_stop=now.plus_atto(until_position(0));++event_inputs_gen;
        is_vblank=true;if(callbacks.vblank)callbacks.vblank(true);
        if(bits(reg(R::reg_intrCtrl),2)) {
            store(R::reg_intrCtrl,(reg(R::reg_intrCtrl)&~0x80000000u)|(1u<<8));notify_irq(true);
        }
    }
    void stop_blank() {
        blank_stop.reset();is_vblank=false;if(callbacks.vblank)callbacks.vblank(false);
        blank_start=now.plus_atto(until_position(vsyncstart));++event_inputs_gen;
        if(bits(reg(R::reg_intrCtrl),3)) {
            store(R::reg_intrCtrl,(reg(R::reg_intrCtrl)&~0x80000000u)|(1u<<9));notify_irq(true);
        }
    }
    void check_stall() {
        if(!is_stalled)return;
        const auto i0=reg(R::reg_fbiInit0);
        bool resume=bits(i0,13)?memory.items()<64*bits(i0,14,11):pci.free()>2*bits(i0,6,5);
        if(resume||!busy()){is_stalled=false;++event_inputs_gen;}
    }
    void enqueue(uint32_t address,uint32_t data,uint32_t mask) {
        if(!(mask&0xffff0000u))address|=WordFifo::NO_16_31;
        if(!(mask&0x0000ffffu))address|=WordFifo::NO_0_15;
        pci.push_pair(address,data);
        const uint32_t i0=reg(R::reg_fbiInit0),i4=reg(R::reg_fbiInit4);
        if(bits(i0,13)&&pci.free()<=2*bits(i4,2,6)) {
            const bool allowed[4]={true,bool(bits(i0,11)),bool(bits(i0,12)),bool(bits(i0,12))};
            // Preserve source's bit22 type test exactly, even though queue
            // type tags are stored in the high bits. Do not silently fix it.
            while(!pci.empty()&&allowed[(pci.peek()>>22)&3]) {
                if(memory.free()<2)fail("framebuffer FIFO overflow");
                const auto pair=pci.pop_pair();memory.push_pair(pair);
            }
            if(bits(i0,4)&&memory.items()>=64*bits(i0,14,11)){is_stalled=true;++event_inputs_gen;}
        }
        if(bits(i0,4)&&pci.free()<=2*bits(i0,6,5)){is_stalled=true;++event_inputs_gen;}
    }
    uint32_t execute_register(uint16_t target,uint32_t data,bool normalized_chipmask=false) {
        uint32_t index=target&255,chipmask=(target>>8)&15;
        if(!chipmask&&!normalized_chipmask)chipmask=7;
        const auto& info=glide::register_info(uint16_t(index*4));
        chipmask&=7u&info.chips;data&=info.mask;
        const glide::RegisterHandler handler=info.id;
        if(dump) {
            dump->pair(VoodooDump::reg,(chipmask<<8)|index,data);
            struct LayoutScope {
                Impl& owner;bool active;
                ~LayoutScope(){if(active)owner.dump_layout();}
            } layout_scope{*this,handler==glide::RegisterHandler::fbiinit||handler==glide::RegisterHandler::fbiinit5_7||handler==glide::RegisterHandler::video2};
            return execute_register_body(index,chipmask,data,info,handler);
        }
        return execute_register_body(index,chipmask,data,info,handler);
    }
    uint32_t execute_register_body(uint32_t index,uint32_t chipmask,uint32_t data,const glide::RegisterInfo& info,glide::RegisterHandler handler) {
        using H=glide::RegisterHandler;
        switch(handler) {
        case H::invalid:++invalid_writes;return 0;
        case H::unimplemented: {
            // These exact GDL initialization transactions are independently
            // captured in MAME's error.log. Its reg_unimplemented_w logs and
            // ignores them without even storing a register. This is not a
            // blitter implementation; other unsupported commands still stop.
            const bool known=(index==R::reg_bltCommand&&(data==0||data==0x80000003u))||
                (index==R::reg_maxRgbDelta&&(data==0||data==0x00080408u));
            if(known){++ignored_initialization_writes;return 0;}
            fail("unimplemented reference register write: "+std::string(info.name));
        }
        case H::fbiinit:
            if((chipmask&1)&&(init_en&1)) {
                store(index,data);
                if(index==R::reg_fbiInit0) {
                    if(bits(data,1))soft_reset();if(bits(data,2))pci.reset();
                }
                if(index==R::reg_fbiInit0||index==R::reg_fbiInit4)recompute_memory_fifo();
            }
            return 0;
        case H::fbiinit5_7:
            if((chipmask&1)&&(init_en&1)) {
                const uint32_t delta=reg(index)^data;
                const bool layout=(index==R::reg_fbiInit5&&bits(delta,9,2))||(index==R::reg_fbiInit6&&bits(delta,30));
                store(index,data,layout);
                command.set_enable(bits(reg(R::reg_fbiInit7),8));
                command.set_count_holes(!bits(reg(R::reg_fbiInit7),10));
            }
            return 0;
        case H::intrctrl:
            if(chipmask&1){store(index,data);if(data&0x80000000u)notify_irq(false);}return 0;
        case H::userintr:
            pixels.flush();
            if(bits(reg(R::reg_intrCtrl),5)) {
                store(R::reg_intrCtrl,(reg(R::reg_intrCtrl)&~0x800ff000u)|((data<<10)&0x000ff000u)|(1u<<11));notify_irq(true);
            }
            return 0;
        case H::video2:if(chipmask&1){store(index,data);recompute_timing();}return 0;
        case H::clut:
            if((chipmask&1)&&!bits(reg(R::reg_fbiInit1),8)) {
                const uint32_t entry=data>>24;
                if(entry<=32&&clut[entry]!=data){update_partial(int32_t(vpos()));clut[entry]=data;clut_dirty=true;}
            }
            return 0;
        case H::dac:
            if(chipmask&1) {
                const uint32_t address=bits(data,8,3)+8*bits(data,12,2);
                if(!bits(data,11))dac[address]=uint8_t(data);
                else {
                    dac_result=dac[address];
                    switch(dac[7]){case 1:dac_result=0x55;break;case 7:dac_result=0x71;break;case 11:dac_result=0x79;break;}
                }
            }
            return 0;
        case H::cmdfifo:
            if(chipmask&1) {
                store(index,data);
                command.set_base(bits(reg(R::reg_cmdFifoBaseAddr),0,10)<<12);
                command.set_end((bits(reg(R::reg_cmdFifoBaseAddr),16,10)+1)<<12);
                command.set_address_min(reg(R::reg_cmdFifoAMin));command.set_address_max(reg(R::reg_cmdFifoAMax));
            }
            return 0;
        case H::cmdfifoptr:case H::cmdfifodepth:case H::cmdfifoholes:
            if(chipmask&1) {
                store(index,data);
                if(handler==glide::RegisterHandler::cmdfifoptr)command.set_read_pointer(data);
                else if(handler==glide::RegisterHandler::cmdfifodepth)command.set_depth(data);
                else command.set_holes(data);
            }
            return 0;
        case H::swapbuffer:
            swap_pending=true;swap_command=data;
            if(!(data&1)){complete_swap();return 0;}
            return uint32_t((bits(data,1,8)+1)*gpu_hz/10);
        default:
            // Raster handlers (passive ... nop) and every other handler go to the
            // pixel service. The raster public API uses zero to select all chips:
            // encode an absent chip when the normalized hardware selection is zero.
            return pixels.write_register(uint16_t(((chipmask?chipmask:8)<<8)|index),data);
        }
    }
    uint32_t command_word(){uint32_t value=command.peek();command.consume(1);return value;}
    uint32_t execute_packet(const glide::Packet& decoded) {
        const uint32_t header=command_word(),type=header&7;
        uint32_t cycles=0;
        switch(type) {
        case 0:
            if(bits(header,3,3)==3)command.set_read_pointer(bits(header,6,23)<<2);
            break;
        case 1: {
            const uint32_t count=header>>16,inc=bits(header,15);uint32_t target=bits(header,3,12);
            bool raster_only=raster_only_register(uint16_t(target));
            if(inc)for(uint32_t i=1;i<count&&raster_only;++i)raster_only=raster_only_register(uint16_t(target+i));
            std::optional<setup_math::ScopedDeviceEnvironment> environment;
            if(raster_only)environment.emplace();
            for(uint32_t i=0;i<count;++i,target+=inc)cycles+=execute_register(uint16_t(target),command_word());
            break;
        }
        case 2:
            for(unsigned bit=3;bit<=31;++bit)if(bits(header,bit))cycles+=execute_register(uint16_t(0x100+R::reg_bltSrcBaseAddr+bit-3),command_word());
            break;
        case 3:
            // Vertex packets cannot mutate the FIFO pointer. Decoder preserves
            // every float bit pattern, winding, strip/fan and attribute rule.
            command.consume(uint32_t(decoded.raw_words.size()-1));
            if(dump)dump->record(VoodooDump::vertex,decoded.raw_words.data(),decoded.raw_words.size());
            cycles=uint32_t(pixels.replay(decoded));
            break;
        case 4: {
            uint32_t target=bits(header,3,12);bool raster_only=true;
            for(unsigned bit=15;bit<=28;++bit)
                if(bits(header,bit)&&!raster_only_register(uint16_t(target+bit-15))){raster_only=false;break;}
            std::optional<setup_math::ScopedDeviceEnvironment> environment;
            if(raster_only)environment.emplace();
            for(unsigned bit=15;bit<=28;++bit,++target)if(bits(header,bit))cycles+=execute_register(uint16_t(target),command_word());
            command.consume(bits(header,29,3));break;
        }
        case 5: {
            // Memory packets have no owner callbacks; all word-level raster
            // scopes can share one save/restore of the caller CPU environment.
            setup_math::ScopedDeviceEnvironment environment;
            const uint32_t count=bits(header,3,19),space=bits(header,30,2);uint32_t address=command_word()/4;
            auto ram=pixels.framebuffer_storage();
            if(space==0)pixels.flush();
            for(uint32_t i=0;i<count;++i,++address) {
                const uint32_t value=command_word();
                if(space==0) {
                    const uint32_t at=(address&command.word_mask())*4;
                    if(dump)dump->run(VoodooDump::fbraw,at,value);
                    for(unsigned b=0;b<4;++b)ram[at+b]=uint8_t(value>>(b*8));
                } else if(space==2)lfb_write(address*4,value);
                else if(space==3)texture_write(address*4,value);
                else fail("unsupported planar YUV FIFO operation");
            }
            break;
        }
        default:fail("unsupported command FIFO packet");
        }
        ++packet_count;return cycles;
    }
    uint32_t execute_command_fifo() {
        // Owner callbacks can reenter the device. Only the outer invocation
        // borrows persistent storage; a nested invocation keeps its own packet.
        std::optional<CommandDecodeScratch> nested;
        auto& scratch=command_scratch_active?nested.emplace():command_scratch;
        struct ScratchScope {
            bool& active;bool previous;
            ~ScratchScope(){active=previous;}
        } scope{command_scratch_active,std::exchange(command_scratch_active,true)};
        while(command.depth()) {
            if(command.depth()>command.word_mask()+1)fail("command FIFO depth exceeds physical RAM");
            const uint32_t header=command.peek(),type=header&7,read_pointer=command.read_pointer();
            size_t needed;
            if(pending_header.valid&&pending_header.header==header&&pending_header.read_pointer==read_pointer)needed=pending_header.needed;
            else {
                // Only a vertex packet needs a built Packet; every other type is
                // validated without operations (execute_packet reads the FIFO).
                auto probe=type==3?decoder.decode_into(scratch.packet,&header,1,read_pointer):decoder.validate_without_payload(&header,1,read_pointer);
                if(probe.status==glide::DecodeResult::Status::rejected)fail(probe.error);
                needed=probe.words_needed;
                if(probe.status==glide::DecodeResult::Status::need_more)pending_header={true,header,read_pointer,needed};
                else if(command.depth()>=needed){
                    // Complete single-word packet.
                    const uint32_t cycles=execute_packet(scratch.packet);if(cycles)return cycles;
                    continue;
                }
            }
            if(command.depth()<needed)return 0;
            glide::DecodeStatus decoded;
            if(type==3) {
                if(scratch.words.size()<needed)scratch.words.resize(needed);
                for(uint32_t i=0;i<needed;++i)scratch.words[i]=command.peek(i);
                decoded=decoder.decode_into(scratch.packet,scratch.words.data(),needed,read_pointer);
            } else {
                // Memory packets stream their payload straight from the FIFO in execute_packet and
                // register packets read their values there too; validation needs only the header
                // and, for a memory packet, the destination word.
                const uint32_t words[2]={header,type==5?command.peek(1):0u};
                decoded=decoder.validate_without_payload(words,needed,read_pointer);
            }
            if(decoded.status!=glide::DecodeResult::Status::complete)fail(decoded.error.empty()?"incomplete FIFO packet after depth check":decoded.error);
            const uint32_t cycles=execute_packet(scratch.packet);if(cycles)return cycles;
        }
        return 0;
    }
    uint32_t execute_fifos() {
        if(command.enabled())return execute_command_fifo();
        while(true) {
            WordFifo& queue=memory.empty()?pci:memory;
            if(queue.empty())return 0;
            const auto [address,value]=queue.pop_pair();
            switch(address&WordFifo::TYPE_MASK) {
            case WordFifo::TYPE_REGISTER: {
                const uint32_t cost=execute_register(uint16_t(address&0xfff),value,true);if(cost)return cost;break;
            }
            case WordFifo::TYPE_TEXTURE:texture_write((address&~WordFifo::FLAGS_MASK)*4,value);break;
            case WordFifo::TYPE_LFB: {
                uint32_t mask=~0u;if(address&WordFifo::NO_16_31)mask&=0x0000ffffu;if(address&WordFifo::NO_0_15)mask&=0xffff0000u;
                lfb_write((address&~WordFifo::FLAGS_MASK)*4,value,mask);break;
            }
            default:fail("invalid legacy FIFO type");
            }
        }
    }
    void flush_fifos() {
        if(in_flush||!busy())return;
        in_flush=true;
        try {
            while(operation_end&&*operation_end<=now) {
                const uint32_t cost=execute_fifos();
                if(!cost){operation_end.reset();++event_inputs_gen;break;}
                // Immediate swaps may have moved operation_end to now.
                operation_end=operation_end->plus_gpu(cost);++event_inputs_gen;
            }
        } catch(...) {in_flush=false;throw;}
        in_flush=false;check_stall();
    }
    void start_command_fifo_if_idle() {
        if(busy())return;
        const uint32_t cost=execute_command_fifo();if(cost){operation_end=now.plus_gpu(cost);++event_inputs_gen;}
    }
    void write(uint32_t address,uint32_t value,uint32_t mask) {
        if(address>=0x1000000||(address&3))fail("unaligned/out-of-range PCI write");
        if(busy())flush_fifos();
        const bool pending=busy();
        if(address<0x400000) {
            const uint32_t word=address/4;
            if((address&0x200000)&&bits(reg(R::reg_fbiInit7),8)) {
                if(address&0x40000)value=swapendian_int32(value);
                command.write_direct((word&0xffff)*4,value);start_command_fifo_if_idle();return;
            }
            uint32_t chips=bits(word,8,4);if(!chips)chips=7;chips&=7;
            uint32_t index=word&255;
            if((address&0x100000)&&bits(reg(R::reg_fbiInit0),3))value=swapendian_int32(value);
            if((address&0x200000)&&bits(reg(R::reg_fbiInit3),0))index=R::alias(index);
            const auto& info=glide::register_info(uint16_t(index*4));
            const uint16_t encoded=uint16_t((chips<<8)|index);
            if(!info.fifo){execute_register(encoded,value,true);return;}
            if(index==R::reg_swapbufferCMD)++swaps_pending;
            if(bits(reg(R::reg_fbiInit7),8)){++ignored_fifo_writes;return;}
            if(pending&&(init_en&2)){enqueue(encoded,value,mask);return;}
            const uint32_t cost=execute_register(encoded,value,true);if(cost){operation_end=now.plus_gpu(cost);++event_inputs_gen;}
        } else if(address<0x800000) {
            if(pending&&(init_en&2))enqueue(WordFifo::TYPE_LFB|((address-0x400000)/4),value,mask);
            else lfb_write(address-0x400000,value,mask);
        } else {
            if(pending&&(init_en&2))enqueue(WordFifo::TYPE_TEXTURE|((address-0x800000)/4),value,mask);
            else texture_write(address-0x800000,value);
        }
    }
    uint32_t read(uint32_t address) {
        if(address>=0x1000000||(address&3))fail("unaligned/out-of-range PCI read");
        if(busy())flush_fifos();
        if(address>=0x800000)return 0xffffffffu;
        if(address>=0x400000) {
            ++lfb_read_count;
            if(pixels.skipped_triangles())++unserved_lfb_reads;
            const uint32_t pixel=pixels.read_lfb(address-0x400000);
            lfb_read_hash=(lfb_read_hash^pixel^(uint64_t(address)<<32))*1099511628211ull;
            if(dump)dump->pair(VoodooDump::lfb_read,address-0x400000,pixel);
            return pixel;
        }
        const uint32_t index=(address/4)&255;
        ++read_counts[index];
        const Reader reader=reader_kinds[index];
        uint32_t value=0,wait=0;
        switch(reader) {
        case Reader::status:value=status();wait=1000;break;
        case Reader::fbiinit2:value=init_en&4?dac_result:reg(index);break;
        case Reader::vretrace:
            // The reference charges this read before sampling the beam;
            // status does the reverse. The owner may advance all devices.
            if(callbacks.cpu_wait)callbacks.cpu_wait(2);
            value=is_vblank?0:vpos();
            break;
        case Reader::hvretrace:value=(hpos()<<16)|(is_vblank?0:vpos());break;
        case Reader::cmdfifoptr:value=command.read_pointer();break;
        case Reader::cmdfifodepth:value=command.depth();break;
        case Reader::cmdfifoholes:value=command.holes();break;
        case Reader::passive:value=reg(index);break;
        case Reader::stats:
            if(pixels.skipped_triangles()&&pixels.pixel_mode()==VoodooRaster::PixelMode::none)++unserved_statistics_reads;
            value=pixels.read_register(uint16_t(index*4));stats_read_hash=(stats_read_hash^value^(uint64_t(index)<<32))*1099511628211ull;
            // Diagnostic only (GDL_VOODOO_STATS_ZERO=mask): return zero for selected pixel statistics
            // registers (bit0 fbiPixelsIn .. bit4 fbiPixelsOut) after the
            // first GDL_VOODOO_STATS_ZERO_AFTER statistics reads, to measure how the guest depends on them.
            ++stats_reads_seen;
            if(index>=R::reg_fbiPixelsIn&&index<=R::reg_fbiPixelsOut&&stats_reads_seen>statistics_zero_after&&((statistics_zero_mask>>(index-R::reg_fbiPixelsIn))&1))value=statistics_forced_value;
            break;
        case Reader::invalid:++invalid_reads;break;
        default:fail("unknown register read handler");
        }
        value&=glide::register_info(uint16_t(index*4)).mask;
        // Return the sampled value even if the wait callback advances devices.
        if(wait&&callbacks.cpu_wait)callbacks.cpu_wait(wait);
        return value;
    }
    void step_to(Time time) {
        // advance_to always stops at screen_end, so this interval is at most
        // one frame, including when it crosses an integral-second boundary.
        // Keep the exact attoseconds without a variable divide on every CPU
        // instruction's bus advance. Large advances still visit every event.
        if(time<now)fail("clock moved backwards");
        const uint64_t delta=short_delta(time,now);
        if(delta>period)fail("clock step crossed an unhandled screen deadline");
        phase+=delta;
        if(phase>=period)phase-=period;
        now=time;
    }
    Time next_event()const {
        Time next=screen_end;
        if(scanline_zero<next)next=scanline_zero;
        if(blank_start&&*blank_start<next)next=*blank_start;
        if(blank_stop&&*blank_stop<next)next=*blank_stop;
        // Like MAME, GPU FIFOs flush lazily on access/scanout/blanking.
        // A stalled CPU additionally schedules the operation-end timer.
        if(is_stalled&&operation_end&&*operation_end<next)next=*operation_end;
        return next;
    }
    void advance_bus(uint64_t ticks) {
        if(!deadline_cached){event_remaining=short_delta(next_event(),now);deadline_cached=true;}
        // The common instruction-sized advance cannot reach an event. Keep
        // the exact clock/phase, without selecting the same events again or
        // reconstructing an elapsed interval from two absolute timestamps.
        if(ticks<bus_hz) {
            const uint64_t delta=ticks*bus_tick;
            if(delta<event_remaining) {
                uint64_t fraction=now.atto+delta;
                if(fraction>=second){
                    if(now.sec==UINT64_MAX)fail("clock overflow");
                    fraction-=second;++now.sec;
                }
                now.atto=fraction;phase+=delta;event_remaining-=delta;++event_inputs_gen;
                if(phase>=period)fail("cached advance crossed an unhandled screen deadline");
                return;
            }
        }
        advance_to(now.plus_bus(ticks));
    }
    void advance_to(Time target) {
        deadline_cached=false;++event_inputs_gen;
        while(true) {
            Time next=next_event();
            if(target<next){step_to(target);return;}
            if(next<now)next=now;
            step_to(next);
            if(screen_end<=now)screen_frame();
            if(scanline_zero<=now){last_partial_scanline=0;scanline_zero=now.plus_atto(until_position(0));++event_inputs_gen;}
            if(blank_start&&*blank_start<=now)start_blank();
            if(blank_stop&&*blank_stop<=now)stop_blank();
            if(is_stalled&&operation_end&&*operation_end<=now)flush_fifos();
            if(now==target)return;
        }
    }
};

VoodooDevice::VoodooDevice(Callbacks callbacks):impl_(std::make_unique<Impl>(std::move(callbacks))){}
VoodooDevice::~VoodooDevice()=default;
void VoodooDevice::set_callbacks(Callbacks cb){impl_->callbacks=std::move(cb);}
void VoodooDevice::reset(){
    // Host choices (workers, texture filter, party pixel statistics) are not board state: they outlive a board reset.
    const auto options=impl_->pixels.render_diagnostics();const auto mode=impl_->pixels.pixel_mode();
    auto cb=impl_->callbacks;impl_=std::make_unique<Impl>(std::move(cb));
    impl_->pixels.set_render_options(options.threads,options.anisotropy);impl_->pixels.set_pixel_mode(mode);
}
void VoodooDevice::advance(uint64_t ticks){impl_->advance_bus(ticks);}
uint64_t VoodooDevice::quiet_bus_ticks()const noexcept{
    const auto& p=*impl_;
    if(!p.deadline_cached){p.event_remaining=short_delta(p.next_event(),p.now);p.deadline_cached=true;}
    const uint64_t next=p.event_remaining;
    return next?(next-1)/bus_tick:0;
}
uint32_t VoodooDevice::event_generation()const noexcept{return impl_->event_inputs_gen;}
void VoodooDevice::advance_attoseconds(uint64_t attoseconds){impl_->advance_to(impl_->now.plus_atto(attoseconds));}
uint32_t VoodooDevice::read(uint32_t offset,uint32_t){Impl::DeadlineScope guard(*impl_);return impl_->read(offset);}
void VoodooDevice::write(uint32_t offset,uint32_t value,uint32_t mask){Impl::DeadlineScope guard(*impl_);impl_->write(offset,value,mask);}
void VoodooDevice::set_init_enable(uint32_t value,uint32_t mask){
    impl_->deadline_cached=false;impl_->init_en=(impl_->init_en&~mask)|(value&mask);
    if(impl_->dump)impl_->dump->record(VoodooDump::init_enable,{impl_->init_en});
}
uint32_t VoodooDevice::init_enable()const{return impl_->init_en;}
bool VoodooDevice::stalled()const{return impl_->is_stalled;}
uint32_t VoodooDevice::cpu_cycles_until_progress()const {
    const auto& p=*impl_;if(!p.is_stalled)return 0;
    Time event=p.screen_end;
    if(p.operation_end&&*p.operation_end<event)event=*p.operation_end;
    if(p.blank_start&&*p.blank_start<event)event=*p.blank_start;
    if(p.blank_stop&&*p.blank_stop<event)event=*p.blank_stop;
    const uint64_t delta=short_delta(event,p.now),cpu_tick=second/cpu_hz;
    return uint32_t(std::clamp<uint64_t>(delta/cpu_tick+(delta%cpu_tick!=0),1,std::numeric_limits<uint32_t>::max()));
}
VoodooDevice::Diagnostics VoodooDevice::diagnostic_state()const {
    const auto& p=*impl_;Diagnostics d;
    d.bus_ticks=p.bus_time();d.frames=p.frame_count;d.draws=p.pixels.draws();d.swaps=p.pixels.swaps();d.packets=p.packet_count;
    d.invalid_reads=p.invalid_reads;d.invalid_writes=p.invalid_writes;d.ignored_fifo_writes=p.ignored_fifo_writes;
    d.ignored_initialization_writes=p.ignored_initialization_writes;
    d.refresh_attoseconds=p.period;d.status=p.status();d.init_enable=p.init_en;d.width=p.width;d.height=p.height;
    d.fifo_pointer=p.command.read_pointer();d.fifo_depth=p.command.depth();d.fifo_holes=p.command.holes();
    d.pci_words=p.pci.items();d.memory_words=p.memory.items();d.swaps_pending=p.swaps_pending;
    d.busy=p.busy();d.vblank=p.is_vblank;d.pci_irq=p.irq;d.stalled=p.is_stalled;d.timing_configured=p.timing_configured;return d;
}
void VoodooDevice::state(gdl::StateArchive& ar) {
    auto& p=*impl_;
    p.pixels.state(ar);
    ar(p.now,p.screen_end,p.scanline_zero,p.period,p.phase,p.htotal,p.vtotal,p.width,p.height,
       p.xoffs,p.yoffs,p.visible_bottom,p.visible_right,p.vsyncstart,p.scantime,p.pixeltime,
       p.init_en,p.swaps_pending,p.blank_count,p.swap_command,p.is_stalled,p.is_vblank,p.irq,
       p.swap_pending,p.timing_configured,p.frame_count,p.packet_count,p.clut,p.dac,p.red,p.blue,p.green,p.dac_result,p.clut_dirty,p.last_partial_scanline);
    auto optional=[&](auto& time){bool present=bool(time);ar(present);Time next{};if(present){if(time)next=*time;ar(next);time=next;}else time.reset();};
    optional(p.operation_end);optional(p.blank_start);optional(p.blank_stop);
    // Restore memory FIFO binding from the restored init registers before indices.
    if(ar.reading())p.recompute_memory_fifo();
    ar(p.command,p.pci,p.memory);
    ar(p.scanout.width,p.scanout.height,p.scanout.sequence,p.scanout.bus_ticks,p.scanout.refresh_attoseconds,p.scanout.rgba);
    if(!p.period||p.width>4096||p.height>4096||!p.htotal||!p.vtotal)throw std::runtime_error("invalid video checkpoint");
    // update_partial indexes scanout.rgba by (y-yoffs)*width for y<=visible_bottom
    // and divides by scantime/pixeltime: reject a restored image or beam layout
    // that recompute_timing could never have produced.
    if(p.scanout.rgba.size()!=size_t(p.scanout.width)*p.scanout.height||!p.scantime||!p.pixeltime||
       (p.timing_configured&&(p.xoffs>p.visible_right||p.yoffs>p.visible_bottom||
        p.scanout.width!=p.visible_right-p.xoffs+1||p.scanout.height!=p.visible_bottom-p.yoffs+1)))
        throw std::runtime_error("invalid video checkpoint");
    if(ar.reading()) {
        p.deadline_cached=false;++p.event_inputs_gen;p.command_scratch_active=false;
        // The 16-bit scanout table is a host cache of the restored red/green/blue: rebuild it, and keep clut_dirty as
        // saved so a capture of the restored machine is byte for byte the one it came from.
        p.scanout_lut_dirty=true;
        if(p.dump) {
            p.dump->record(VoodooDump::reset,{});p.dumped_layout.fill(~0u);p.dumped_clut_valid=false;
            p.dump_layout();p.dump->record(VoodooDump::init_enable,{p.init_en});
            const auto words=p.pixels.gpu_checkpoint();p.dump->record(14,words.data(),words.size());p.dump->sync();
        }
    }
}
VoodooRaster& VoodooDevice::raster(){return impl_->pixels;}
const VoodooRaster& VoodooDevice::raster()const{return impl_->pixels;}
void VoodooDevice::set_party_statistics(bool on) {
    if(render_config().mode!=RenderMode::gpu)return;
    impl_->pixels.set_pixel_mode(on||render_config().exact_pixel_statistics?VoodooRaster::PixelMode::tests_only:VoodooRaster::PixelMode::none);
}
void VoodooDevice::stop_live_renderer() {
#ifdef _WIN32
    Impl::forget_live();
    if(VoodooDump* d=g_dump_made.load())d->stop_live();
#endif
}
} // namespace gdl::graphics
