// SPDX-License-Identifier: BSD-3-Clause
// Vegas DCS2 board adaptation of MAME dcs.cpp, copyright Aaron Giles.
// Source hashes, scheduler changes and remaining equivalence gates:
// docs/dcs_backend.md. The actual ROM/DSP produces its mailbox and PCM output.
#include "dcs2.h"
#include "state_archive.h"
#include "perf_hub.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstdio>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#ifdef _WIN32
extern "C" {
__declspec(dllimport) void* __stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall SetThreadPriority(void* thread,int priority);
}
#endif

namespace gdl {
namespace {
constexpr unsigned S1_AUTOBUF=15,S1_SCLKDIV=17,S1_CONTROL=18;
constexpr unsigned TIMER_SCALE=27,TIMER_COUNT=28,TIMER_PERIOD=29,SYSCONTROL=31;
constexpr uint16_t OUTPUT_EMPTY=0x400,INPUT_EMPTY=0x800;
// Run-ahead tuning only; none of these affects results. The cap doubles after
// every run that bus time fully consumed and restarts small after a rollback.
constexpr unsigned run_ahead_min_cap=64,run_ahead_max_cap=16384;
constexpr uint64_t run_ahead_low_water=256,run_ahead_max_depth=1u<<17,run_ahead_holdoff=256;
constexpr uint64_t boot_clone_limit=4000000;   // DSP cycles (0.25 s)
// Journal hand-over to the stem shadow workers (flush_shadow_journal); scheduling only, results do not depend on it.
// 32768 DSP cycles = 2 ms of board time: at most that much work is left for a shadow when the primary finishes a
// PCM block (7.68 ms), and the worker threads are woken a few hundred times a second instead of several thousand.
constexpr size_t shadow_batch_entries=256;
constexpr uint64_t shadow_batch_cycles=32768,shadow_block_poll=2048;
// Read once: the stem verify check sits on the per-sync path, and getenv scans
// the whole environment (it was 68% of sim-thread time).
const bool stem_verify_clone=std::getenv("GDL_STEM_VERIFY_CLONE")!=nullptr;
uint64_t checked_add(uint64_t a,uint64_t b){
    if(b>UINT64_MAX-a)throw std::overflow_error("DCS2 cycle counter overflow");
    return a+b;
}
}
// ---- stem journal and shadows (dcs2.h, dcs_stems.h, docs/audio/STEMS.md) ----
template<class F> bool Dcs2::mirrored(uint8_t kind,uint32_t a,uint64_t b,F&& body){
    if(is_shadow_)return body();
    if(roles_pending_&&depth_==0)apply_roles();
    ++depth_;
    if(journaling_&&kind!=0xFF)journal_.push_back({kind,a,cycles_});
    (void)b;
    bool ok;
    try{ok=body();}catch(...){--depth_;throw;}
    if(--depth_==0&&journaling_)ok=outer_exit()&&ok;
    return ok;
}
void Dcs2::fifo_event(unsigned kind,uint16_t data){
    if(!journaling_||is_shadow_)return;
    journal_.push_back({uint8_t(kind==0?JFifoPush:kind==1?JFifoFull:JFifoReset),data,cycles_});
}
// A shadow writes its next command word whenever the board has taken the previous one (the real host waits for that too).
void Dcs2::shadow_pump(){
    if(pumping_)return;
    pumping_=true;
    try{
        while(!pending_words_.empty()&&input_empty_&&error_.empty()){
            const uint16_t word=pending_words_.front();pending_words_.pop_front();
            data_write(word);
        }
    }catch(...){pumping_=false;throw;}
    pumping_=false;
}
// A shadow reads and acknowledges every reply as soon as it is there (the replies feed its voice ownership).
void Dcs2::shadow_drain_outputs(){
    uint16_t status=0,value=0;
    if(read_credits_&&error_.empty()&&peek_output(value)){
        if(!control_read(status)||!data_read(value)||!acknowledge())return;
        --read_credits_;
    }
}
void Dcs2::shadow_run_to(uint64_t cycle){
    if(cycle>cycles_&&error_.empty()){
        // Nothing reaches a shadow before its next journal stamp, so its run-ahead stops there (speculate) and no
        // journal entry ever finds it ahead of bus time.
        spec_limit_=cycle;
        if(run_ahead_)quiet_bus_ticks();   // lets the shadow run its private instructions ahead as the primary does
        advance_dsp_cycles(cycle-cycles_);
    }
}
void Dcs2::shadow_event(const JEntry& e){
    shadow_run_to(e.stamp);
    switch(e.kind){
    case JDataWrite:pending_words_.push_back(uint16_t(e.a));shadow_pump();break;
    case JReset:if(e.a)pending_words_.clear();reset_line(e.a!=0);break;
    case JSync:break;
    case JDataRead:if(read_credits_<64)++read_credits_;shadow_drain_outputs();break;
    case JRunAhead:set_run_ahead(e.a!=0);break;
    case JFifoPush:fifo_.write(uint16_t(e.a));fifo_notify(fifo_.notified(),SoundFifo::capacity);break;
    case JFifoFull:fifo_.full=true;fifo_notify(fifo_.notified(),SoundFifo::capacity);break;
    case JFifoReset:if(e.a)fifo_.reset();break;
    default:break;
    }
}
void Dcs2::set_stem_roles(std::vector<StemRole> roles){
    if(is_shadow_)return;
    pending_roles_=std::move(roles);roles_pending_=true;
}
struct Dcs2::ShadowWorker {
    std::unique_ptr<Dcs2> shadow;
    std::mutex mu;
    std::condition_variable work_cv;
    std::condition_variable ready_cv;
    std::deque<std::shared_ptr<const std::vector<JEntry>>> batches;
    std::deque<PcmBlock> ready_blocks;
    bool stop=false;
    bool busy=false;   // a batch is being replayed (guarded by mu); idle = !busy && batches.empty()
    bool failed=false;
    std::string fail_msg;
    uint64_t fifo_overflow=0;
    double replay_seconds=0.0;
    unsigned sample_counter=0;
    std::thread thread;

    explicit ShadowWorker(std::unique_ptr<Dcs2> s):shadow(std::move(s)){
        thread=std::thread([this]{run();});
    }
    ~ShadowWorker(){
        {
            std::lock_guard<std::mutex> lk(mu);
            stop=true;
        }
        work_cv.notify_one();
        if(thread.joinable())thread.join();
    }
    void enqueue(const std::shared_ptr<const std::vector<JEntry>>& batch){
        {
            std::lock_guard<std::mutex> lk(mu);
            batches.push_back(batch);
        }
        work_cv.notify_one();
    }
    void run(){
        gdl::perf::name_thread("sound_board");
#ifdef _WIN32
        // Match simulation priority so stem shadow boards never fall behind during level/menu loads.
        SetThreadPriority(GetCurrentThread(),1/*THREAD_PRIORITY_ABOVE_NORMAL*/);
#endif
        while(true){
            std::shared_ptr<const std::vector<JEntry>> batch;
            {
                std::unique_lock<std::mutex> lk(mu);
                work_cv.wait(lk,[this]{return stop||!batches.empty();});
                if(batches.empty()&&stop)break;
                batch=std::move(batches.front());
                batches.pop_front();
                busy=true;
            }
            const bool sample=(++sample_counter&63u)==0;
            const auto started=sample?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
            try{
                for(const JEntry& e:*batch){
                    if(!shadow->error_.empty())break;
                    shadow->shadow_event(e);
                }
                shadow->shadow_drain_outputs();
            }catch(const std::exception& ex){
                // An escaping exception would terminate the process from this worker thread; fail the stem instead.
                if(shadow->error_.empty())shadow->error_=ex.what();
            }catch(...){
                if(shadow->error_.empty())shadow->error_="unknown exception";
            }
            const double dt=sample?64.0*std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count():0.0;
            bool err=false;
            std::string msg;
            if(!shadow->error_.empty()){err=true;msg="DCS stems: shadow error: "+shadow->error_;}
            else if(shadow->pending_words_.size()>4096){err=true;msg="DCS stems: a shadow stopped taking command words";}
            const uint64_t ov=shadow->fifo_.overflow;
            const bool produced=!shadow->shadow_blocks_.empty();
            {
                std::lock_guard<std::mutex> lk(mu);
                replay_seconds+=dt;
                if(ov>fifo_overflow)fifo_overflow=ov;
                if(err&&!failed){failed=true;fail_msg=std::move(msg);}
                while(!shadow->shadow_blocks_.empty()){
                    ready_blocks.push_back(std::move(shadow->shadow_blocks_.front()));
                    shadow->shadow_blocks_.pop_front();
                }
                busy=false;
            }
            (void)produced;
            ready_cv.notify_all();   // also when nothing was produced: a waiter must see the worker go idle
        }
    }
};

Dcs2::~Dcs2(){
    stop_shadow_workers(false);
}

void Dcs2::stop_shadow_workers(bool drain){
    if(shadow_workers_.empty())return;
    if(drain&&!journal_.empty())flush_shadow_journal(true);
    for(auto& w:shadow_workers_){
        {
            std::lock_guard<std::mutex> lk(w->mu);
            w->stop=true;
        }
        w->work_cv.notify_one();
    }
    for(auto& w:shadow_workers_){
        if(w->thread.joinable())w->thread.join();
        stem_stats_.fifo_overflow=std::max(stem_stats_.fifo_overflow,w->fifo_overflow);
        stem_stats_.replay_seconds+=w->replay_seconds;
    }
    if(drain)drain_shadow_blocks(true);
    shadow_workers_.clear();
}

void Dcs2::drop_shadows(const char* reason){
    const bool had=!shadows_.empty()||!shadow_workers_.empty();
    stop_shadow_workers(false);
    shadows_.clear();journaling_=false;journal_.clear();shadow_blocks_.clear();
    if(had&&reason){++stem_stats_.desyncs;std::fprintf(stderr,"DCS stems off: %s\n",reason);}
    // Blocks the shadows will never match go out as ordinary PCM (the mix is complete in them).
    while(!primary_blocks_.empty()){
        auto block=std::move(primary_blocks_.front());primary_blocks_.pop_front();
        if(pcm_)pcm_(block.samples.data(),block.samples.size()/2,block.numerator,block.denominator);
    }
}
// A shadow can start here: the host is between commands and no board transfer is under way.
bool Dcs2::stem_clone_point()const noexcept{
    return !reset_asserted_&&input_empty_&&!transfer_.state&&!stem_tracker_.mid_command();
}
void Dcs2::apply_roles(){
    const bool late=cycles_>boot_clone_limit;
    if(late&&!pending_roles_.empty()&&error_.empty()&&!stem_clone_point())return;   // still pending: the next call asks again
    roles_pending_=false;
    if(!shadows_.empty()||!shadow_workers_.empty()||journaling_)drop_shadows(nullptr);
    if(pending_roles_.empty()||!error_.empty())return;
    // A shadow is cloned from the board's state, at power-on or at any later time (after a fast boot or a checkpoint).
    try{
        settle();
        std::vector<uint8_t> saved;
        {StateArchive out(saved);state(out);}
        // const: an archive made from a mutable vector is a writer. It once overwrote the image with the new shadow's
        // power-on state here, which only a clone taken at power-on survived.
        const std::vector<uint8_t>& image=saved;
        std::vector<uint16_t> fifo_words;bool fifo_full=false;uint32_t force_empty=0;
        if(fifo_snapshot_)fifo_snapshot_(fifo_words,fifo_full,force_empty);
        for(const StemRole role:pending_roles_){
            auto shadow=std::make_unique<Dcs2>(boot_rom_.data(),boot_rom_bytes);
            {StateArchive in(image);shadow->state(in);in.finish();}
            if(stem_verify_clone){
                std::vector<uint8_t> again;{StateArchive out2(again);shadow->state(out2);}
                size_t at=0;while(at<again.size()&&at<image.size()&&again[at]==image[at])++at;
                std::fprintf(stderr,"DCS stems: clone check: %zu / %zu bytes, first difference at %zu\n",again.size(),image.size(),at);
            }
            shadow->is_shadow_=true;
            shadow->stem_filter_=std::make_unique<DcsStemFilter>(role);
            if(late){
                shadow->stem_filter_->adopt(stem_tracker_);
                // Sounds that already play at full volume and belong to another part: down to the mute level.
                if(transfer_.dcs_state){
                    if(const unsigned mask=shadow->stem_filter_->unwanted_voices()){   // voice volume
                        shadow->pending_words_.push_back(0x55AB);
                        shadow->pending_words_.push_back(uint16_t((mask<<8)|(kMuteVolume>>8)));
                    }
                    if(role==StemRole::Voice||role==StemRole::Rest){                    // music stream volume
                        shadow->pending_words_.push_back(0x55B3);
                        shadow->pending_words_.push_back(kMuteVolume>>8);
                    }
                }
            }
            shadow->run_ahead_=run_ahead_;
            Dcs2* raw=shadow.get();
            const bool silent_in_monitor=role==StemRole::Music||role==StemRole::Voice;
            shadow->pcm_=[raw,silent_in_monitor](const int16_t* samples,size_t frames,uint32_t n,uint32_t d){
                raw->shadow_blocks_.push_back({std::vector<int16_t>(samples,samples+frames*2),n,d});
                // the boot ROM's chime belongs to the mix, not to a stem
                if(silent_in_monitor&&raw->transfer_.dcs_state==0)std::fill(raw->shadow_blocks_.back().samples.begin(),raw->shadow_blocks_.back().samples.end(),int16_t(0));
            };
            // The shadow's own host: FIFO copy, command-word queue, eager replies.
            for(const uint16_t word:fifo_words)shadow->fifo_.write(word);
            shadow->fifo_.full=fifo_full;shadow->fifo_.force_empty_pc=force_empty;
            shadow->fifo_read_=[raw](uint32_t pc){return raw->fifo_.read(pc);};
            shadow->fifo_status_=[raw](uint32_t pc){return raw->fifo_.status_for_dsp(pc);};
            shadow->host_wait_=[](uint32_t){};
            shadow->input_empty_callback_=[raw](bool state){if(state)raw->shadow_pump();};
            shadow->output_event_=[raw](){raw->shadow_drain_outputs();};
            if(stem_verify_clone)shadows_.push_back(std::move(shadow));
            else shadow_workers_.push_back(std::make_unique<ShadowWorker>(std::move(shadow)));
        }
        journal_.clear();journal_.reserve(shadow_batch_entries+8);journaling_=true;last_shadow_sync_=cycles_;block_unsynced_=false;++stem_stats_.created;
    }catch(const std::exception& e){
        stop_shadow_workers(false);shadows_.clear();journaling_=false;
        std::fprintf(stderr,"DCS stems unavailable: %s\n",e.what());
    }
}
bool Dcs2::flush_shadow_journal(bool force){
    if(shadow_workers_.empty())return true;
    // Hand the journal over when it is long, when the shadows would otherwise fall behind bus time, and once right
    // after each finished block of the primary: the entries up to here (bus time is at or past the block) are all a
    // shadow needs to produce its block of the same position. While a block still waits for the shadows after that,
    // a hand-over every shadow_block_poll cycles covers a shadow whose audio timer runs a few cycles later than the
    // primary's. Hand-over points only decide when the shadows run, never what they compute: each entry is applied
    // at its own cycle stamp.
    const uint64_t since=cycles_-last_shadow_sync_;
    const bool block_due=block_unsynced_||(!primary_blocks_.empty()&&since>=shadow_block_poll);
    if(!force&&journal_.size()<shadow_batch_entries&&since<shadow_batch_cycles&&!block_due)return true;
    block_unsynced_=false;
    journal_.push_back({JSync,0,cycles_});
    stem_stats_.journal_entries+=journal_.size();
    stem_stats_.journal_peak=std::max<uint64_t>(stem_stats_.journal_peak,journal_.size());
    auto batch=std::make_shared<std::vector<JEntry>>();
    batch->swap(journal_);
    journal_.reserve(shadow_batch_entries+8);
    last_shadow_sync_=cycles_;
    for(auto& w:shadow_workers_)w->enqueue(batch);
    return true;
}
bool Dcs2::drain_shadow_blocks(bool wait_for_all){
    if(shadow_workers_.empty()||primary_blocks_.empty())return true;
    bool lost=false;
    while(!primary_blocks_.empty()){
        const size_t expected_samples=primary_blocks_.front().samples.size();
        const bool must_wait=wait_for_all||primary_blocks_.size()>12;
        bool all_ready=true;
        for(auto& w:shadow_workers_){
            std::unique_lock<std::mutex> lk(w->mu);
            if(must_wait&&!w->failed&&w->ready_blocks.empty()){
                // Also ends when the worker has replayed everything it was given and still has no block: no further
                // batch can arrive while this thread waits, so waiting on would never return.
                w->ready_cv.wait(lk,[&]{return w->failed||!w->ready_blocks.empty()||(w->batches.empty()&&(w->stop||!w->busy));});
            }
            if(w->failed){
                std::fprintf(stderr,"%s\n",w->fail_msg.c_str());
                lost=true;break;
            }
            if(w->ready_blocks.empty()){
                if(w->stop&&w->batches.empty()){lost=true;break;}
                if(must_wait&&!w->busy&&w->batches.empty()){
                    std::fprintf(stderr,"DCS stems: a shadow produced no block for %zu queued primary blocks\n",primary_blocks_.size());
                    lost=true;break;
                }
                all_ready=false;break;
            }
            if(w->ready_blocks.front().samples.size()!=expected_samples){
                std::fprintf(stderr,"DCS stems: shadow block of another size (primary %zu, shadow %zu)\n",
                    expected_samples,w->ready_blocks.front().samples.size());
                lost=true;break;
            }
        }
        if(lost||!all_ready)break;
        PcmBlock block=std::move(primary_blocks_.front());primary_blocks_.pop_front();
        std::array<const int16_t*,4> stems{};
        std::array<std::vector<int16_t>,4> keep;
        for(size_t i=0;i<shadow_workers_.size()&&i<stems.size();++i){
            auto& w=shadow_workers_[i];
            std::lock_guard<std::mutex> lk(w->mu);
            stem_stats_.fifo_overflow=std::max(stem_stats_.fifo_overflow,w->fifo_overflow);
            keep[i]=std::move(w->ready_blocks.front().samples);
            w->ready_blocks.pop_front();
            stems[i]=keep[i].data();
        }
        ++stem_stats_.blocks;
        try{
            if(stem_pcm_)stem_pcm_(block.samples.data(),stems.data(),unsigned(std::min<size_t>(shadow_workers_.size(),stems.size())),block.samples.size()/2,block.numerator,block.denominator);
            else if(pcm_)pcm_(block.samples.data(),block.samples.size()/2,block.numerator,block.denominator);
        }catch(const std::exception& e){return fail(e.what());}
    }
    if(lost)drop_shadows("a shadow board failed; music/voice stems disabled");
    return true;
}
bool Dcs2::outer_exit(){
    if(!shadow_workers_.empty()){
        flush_shadow_journal(false);
        if(!primary_blocks_.empty())return drain_shadow_blocks(false);
        return true;
    }
    journal_.push_back({JSync,0,cycles_});
    stem_stats_.journal_entries+=journal_.size();
    stem_stats_.journal_peak=std::max<uint64_t>(stem_stats_.journal_peak,journal_.size());
    // (the final JSync entry above makes every shadow finish at the primary's cycle)
    bool lost=false;
    const bool sample=(++sample_counter_&63u)==0;
    const auto started=sample?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    for(auto& shadow:shadows_){
        for(const JEntry& e:journal_){
            if(!shadow->error_.empty())break;
            shadow->shadow_event(e);
        }
        shadow->shadow_drain_outputs();
        if(!shadow->error_.empty()){std::fprintf(stderr,"DCS stems: shadow error: %s\n",shadow->error_.c_str());lost=true;}
        else if(shadow->pending_words_.size()>4096){std::fprintf(stderr,"DCS stems: a shadow stopped taking command words\n");lost=true;}
    }
    if(verify_calls_<12&&stem_verify_clone){
        ++verify_calls_;
        for(auto& shadow:shadows_)std::fprintf(stderr,"  verify call %u: primary pc %u cycles %llu debt %u ahead %llu | shadow pc %u cycles %llu debt %u ahead %llu, journal %zu, pcm blocks primary %zu shadow %zu\n",
            verify_calls_,unsigned(cpu_.pc()),(unsigned long long)cycles_,cycle_debt_,(unsigned long long)ahead_,unsigned(shadow->cpu_.pc()),(unsigned long long)shadow->cycles_,shadow->cycle_debt_,(unsigned long long)shadow->ahead_,journal_.size(),primary_blocks_.size(),shadow->shadow_blocks_.size());
    }
    if(sample)stem_stats_.replay_seconds+=64.0*std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    if(!lost){
        // Pair the finished primary blocks with the shadows' blocks of the same position.
        while(!primary_blocks_.empty()){
            bool ready=true;
            for(auto& shadow:shadows_)if(shadow->shadow_blocks_.empty()||shadow->shadow_blocks_.front().samples.size()!=primary_blocks_.front().samples.size())ready=false;
            if(!ready){
                std::fprintf(stderr,"DCS stems: shadow block missing or of another size (primary block %zu samples, %zu queued, cycles %llu)\n",
                    primary_blocks_.front().samples.size(),primary_blocks_.size(),(unsigned long long)cycles_);
                for(size_t i=0;i<shadows_.size();++i)std::fprintf(stderr,"  shadow %zu: %zu blocks queued, first %zu samples, cycles %llu, pending words %zu, input_empty %d, dcs_state %u, fifo %u\n",
                    i,shadows_[i]->shadow_blocks_.size(),shadows_[i]->shadow_blocks_.empty()?size_t(0):shadows_[i]->shadow_blocks_.front().samples.size(),
                    (unsigned long long)shadows_[i]->cycles_,shadows_[i]->pending_words_.size(),int(shadows_[i]->input_empty_),shadows_[i]->transfer_.dcs_state,shadows_[i]->fifo_.count);
                {
                    auto dump=[](const char* who,const Dcs2& d){
                        std::fprintf(stderr,"  %s: pc %u cycles %llu debt %u phase %u audio_due %llu check_deadline %llu audio size/inc/period %u/%u/%u irq-state: sync %zu timers_fired %u timer_enabled %d reset %d ahead %llu\n",
                            who,unsigned(d.cpu_.pc()),(unsigned long long)d.cycles_,d.cycle_debt_,d.bus_phase_,(unsigned long long)d.timers_[Audio].due,
                            (unsigned long long)d.timer_check_deadline_,d.audio_size_,d.audio_increment_,d.sample_period_,d.sync_.size(),d.timers_fired_,int(d.timer_enabled_),int(d.reset_asserted_),(unsigned long long)d.ahead_);
                    };
                    dump("primary",*this);
                    for(auto& shadow:shadows_)dump("shadow",*shadow);
                }
                for(size_t i=0;i<journal_.size()&&i<40;++i)std::fprintf(stderr,"  journal[%zu] kind %u a 0x%x stamp %llu\n",i,unsigned(journal_[i].kind),journal_[i].a,(unsigned long long)journal_[i].stamp);
                lost=true;break;}
            PcmBlock block=std::move(primary_blocks_.front());primary_blocks_.pop_front();
            std::array<const int16_t*,4> stems{};
            std::array<std::vector<int16_t>,4> keep;
            for(size_t i=0;i<shadows_.size()&&i<stems.size();++i){stem_stats_.fifo_overflow=std::max(stem_stats_.fifo_overflow,shadows_[i]->fifo_.overflow);keep[i]=std::move(shadows_[i]->shadow_blocks_.front().samples);shadows_[i]->shadow_blocks_.pop_front();stems[i]=keep[i].data();}
            ++stem_stats_.blocks;
            try{
                if(stem_pcm_)stem_pcm_(block.samples.data(),stems.data(),unsigned(std::min<size_t>(shadows_.size(),stems.size())),block.samples.size()/2,block.numerator,block.denominator);
                else if(pcm_)pcm_(block.samples.data(),block.samples.size()/2,block.numerator,block.denominator);
            }catch(const std::exception& e){return fail(e.what());}
        }
    }
    journal_.clear();
    if(lost)drop_shadows("a shadow board failed; music/voice stems disabled");
    return true;
}
Dcs2::Dcs2(const uint8_t* rom,size_t length):dram_(dram_words),cpu_(*this){
    fetch_view_={program_.data(),uint32_t(program_.size()),sram_.data(),uint32_t(sram_.size()),&sram_enabled_};
    cpu_.set_fetch_view(&fetch_view_);
    data_view_={fast_read_.data(),fast_write_.data(),&spec_log_,&spec_undo_};
    cpu_.set_data_view(&data_view_);
    if(!rom||length!=boot_rom_bytes)
        throw std::invalid_argument("DCS2 requires exactly 32768 bytes of original vegassio.bin boot ROM");
    // Pages not marked as boot streams may contain data, so validate only the
    // reset-selected page now and every other page when explicitly booted.
    std::copy_n(rom,length,boot_rom_.begin());
    board_reset();
}
bool Dcs2::fail(const std::string& message){error_="DCS2: "+message;return false;}
void Dcs2::set_input_empty_callback(std::function<void(bool)> callback){
    input_empty_callback_=std::move(callback);
    if(input_empty_callback_)input_empty_callback_(input_empty_);
}
void Dcs2::set_output_full_callback(std::function<void(bool)> callback){
    output_full_callback_=std::move(callback);
    if(output_full_callback_)output_full_callback_(output_full_);
}
void Dcs2::set_fifo_callbacks(std::function<uint16_t(uint32_t)> read,
    std::function<uint16_t(uint32_t)> status){fifo_read_=std::move(read);fifo_status_=std::move(status);}
void Dcs2::set_input_empty(bool state){
    if(state!=input_empty_){input_empty_=state;++stats_.flag_callbacks;
        if(input_empty_callback_)input_empty_callback_(state);}
}
void Dcs2::set_output_full(bool state){
    if(state!=output_full_){output_full_=state;++stats_.flag_callbacks;
        if(output_full_callback_)output_full_callback_(state);}
}
void Dcs2::boot(){
    invalidate_quiet_prefixes();
    const size_t page=((sdrc_[0]>>7)&7)*0x1000;
    Adsp2104::load_boot_data(boot_rom_.data()+page,0x1000,program_.data(),program_.size());
}
void Dcs2::board_reset(){
    sdrc_.fill(0);remap();
    audio_size_=audio_increment_=audio_ireg_=0;
    control_.fill(0);
    for(unsigned irq=0;irq<3;++irq)cpu_.set_irq(irq,false);
    latch_|=INPUT_EMPTY|OUTPUT_EMPTY;
    set_input_empty(true);set_output_full(false);
    boot();
    timer_ignore_=false;timer_enabled_=false;timer_scale_=1;cancel(Internal);
    transfer_.dcs_state=transfer_.state=0;
}
bool Dcs2::reset_line(bool asserted){
    return mirrored(JReset,asserted,0,[&]{return reset_line_impl(asserted);});
}
bool Dcs2::reset_line_impl(bool asserted){
    // The game repeats the release all the time, even between the words of a command. It does nothing to the board, so the
    // host and stem followers must keep their framing and voice owners too.
    if(asserted||reset_asserted_){host_filter_.reset();stem_tracker_.reset();if(stem_filter_)stem_filter_->reset();}
    if(!error_.empty())return false;
    try{
        // dcs.cpp reset_w resets the board on every low drive, including a
        // repeated assertion. diexec.cpp device_input::empty_event_queue only
        // suspends the CPU on ASSERT; its core reset occurs on the transition
        // back to CLEAR. Periodic board timers can still fire while held, and
        // the release reset must clear IRQ state/latches they raised there.
        // A repeated release is a no-op and cannot be observed by the DSP.
        if(asserted||reset_asserted_)settle();
        if(asserted){++stats_.host_reset_asserts;board_reset();}
        else if(reset_asserted_){++stats_.host_reset_releases;cpu_.reset();cycle_debt_=0;}
        reset_asserted_=asserted;return true;
    }catch(const std::exception& e){return fail(e.what());}
}
bool Dcs2::control_read(uint16_t& value){if(!error_.empty())return false;++stats_.host_status_reads;value=latch_;return true;}
bool Dcs2::data2_read(uint16_t& value){if(!error_.empty())return false;value=output_control_;return true;}
bool Dcs2::data_read(uint16_t& value){
    return mirrored(0xFF,0,0,[&]{return data_read_impl(value);});
}
bool Dcs2::data_read_impl(uint16_t& value){
    if(!error_.empty())return false;
    try{
        // Run-ahead never crosses a DSP mailbox access, so latch_/output_
        // already hold their bus-time values and no rollback is required.
        const bool empty=(latch_&OUTPUT_EMPTY)!=0;
        const uint16_t observed=output_;
        ++stats_.host_data_reads;if(empty)++stats_.host_empty_reads;
        set_output_full(false);
        if(!empty){if(stem_filter_)stem_filter_->reply(observed);else stem_tracker_.reply(observed);}
        if(!empty&&journaling_&&!is_shadow_)journal_.push_back({JDataRead,0,cycles_});
        if(empty){
            if(!host_wait_)throw std::runtime_error("empty mailbox read requires the reference's 4444 main-CPU wait cycles");
            host_wait_(4444);
        }
        // MAME eat_cycles defers the scheduler until after this bus transfer.
        // The host callback may advance DSP time immediately, so return the
        // value sampled before that advance and retain any newly raised IRQ.
        value=observed;return true;
    }catch(const std::exception& e){return fail(e.what());}
}
bool Dcs2::peek_output(uint16_t& value)const noexcept{
    if(!error_.empty()||(latch_&OUTPUT_EMPTY))return false;
    value=output_;return true;
}
bool Dcs2::acknowledge(){
    return mirrored(0xFF,0,0,[&]{return acknowledge_impl();});
}
bool Dcs2::acknowledge_impl(){
    if(!error_.empty())return false;
    ++stats_.host_acks;sync_.push_back({Deferred::Acknowledge,0});return true;
}
bool Dcs2::data_write(uint16_t value){
    return mirrored(0xFF,0,0,[&]{return data_write_impl(value);});
}
bool Dcs2::data_write_impl(uint16_t value){
    if(!error_.empty())return false;
    try{
        // The word raises IRQ2 or is consumed by the transfer state machine
        // (program/RAM writes, remaps, timers): the DSP must be at bus time.
        settle();
        ++stats_.host_data_writes;
        // Host sound overhaul: may clear the volume of a play the host engine replaces (dcs_command_filter.h).
        if(stem_filter_){dcs_stem_clock.store(cycles_,std::memory_order_relaxed);value=stem_filter_->feed(value,!transfer_.state&&transfer_.dcs_state!=0);}
        else {
            value=host_filter_.feed(value,!transfer_.state&&dcs_suppression.armed.load(std::memory_order_relaxed),dcs_suppression);
            stem_tracker_.feed(value,!transfer_.state&&transfer_.dcs_state!=0);
            if(journaling_)journal_.push_back({JDataWrite,value,cycles_});   // what the board is actually given
        }
        if(preprocess(value)){++stats_.host_data_writes_hle;return true;}
        cpu_.set_irq(ADSP2104_IRQ2,true);set_input_empty(false);
        latch_&=uint16_t(~INPUT_EMPTY);input_=value;return true;
    }catch(const std::exception& e){return fail(e.what());}
}
bool Dcs2::fifo_notify(unsigned count,unsigned capacity){
    return mirrored(0xFF,0,0,[&]{return fifo_notify_impl(count,capacity);});
}
bool Dcs2::fifo_notify_impl(unsigned count,unsigned capacity){
    if(!error_.empty())return false;
    try{
        if(capacity!=Ioasic::fifo_capacity||count>capacity)
            throw std::invalid_argument("IOASIC FIFO notification is outside its 512-word capacity");
        ++stats_.host_fifo_notifies;
        if(!transfer_.state||!fifo_read_){transfer_.fifo_entries=0;return true;}
        // consume_fifo passes the bus-time PC and writes DSP-visible memory.
        settle();
        transfer_.fifo_entries=count;
        if(transfer_.state!=5||count==transfer_.writes_left||count>=256)consume_fifo();
        return true;
    }catch(const std::exception& e){return fail(e.what());}
}
void Dcs2::consume_fifo(){
    if(!fifo_read_)throw std::runtime_error("active DCS transfer requires IOASIC FIFO reader");
    require_bus_time("FIFO transfer");
    while(transfer_.fifo_entries){++stats_.host_fifo_words;preprocess(fifo_read_(cpu_.pc()));--transfer_.fifo_entries;}
}
void Dcs2::update_bank_pointers(){
    if(!(sdrc_[0]&0x800))return;
    if((sdrc_[0]&0x20)&&(sdrc_[0]&3)!=3)rom_page_=((sdrc_[0]>>7)&7)*4096;
    if(sdrc_[1]&3){
        const uint32_t page=(sdrc_[2]&0x7ff)*1024;
        if(page!=dram_page_){dram_page_=page;refresh_dram_view();}
    }
}
uint16_t* Dcs2::fast_pointer(const Map& map,unsigned address)noexcept{
    // Mirrors read_data/write_data after the polling-word check: a mapped
    // SRAM/DRAM word (bounds as .at() would check), else unmapped IRAM.
    // ROM maps and everything else keep the virtual path.
    switch(map.kind){
    case Mapping::Sram:return map.offset<sram_.size()?&sram_[map.offset]:nullptr;
    case Mapping::Dram:{const size_t index=size_t(dram_page_)+map.offset;return index<dram_.size()?&dram_[index]:nullptr;}
    case Mapping::Rom:return nullptr;
    case Mapping::Unmapped:break;
    }
    return address>=0x3800&&address<0x3a00?&iram_[address-0x3800]:nullptr;
}
void Dcs2::rebuild_data_view()noexcept{
    dram_runs_.clear();
    for(unsigned address=0;address<0x4000;++address){
        fast_read_[address]=fast_pointer(read_map_[address],address);
        fast_write_[address]=fast_pointer(write_map_[address],address);
        // Record DRAM maps as runs of consecutive addresses and offsets so a
        // page switch rewrites them with one tight loop per run.
        for(unsigned table=0;table<2;++table){
            const Map& map=(table?write_map_:read_map_)[address];
            if(map.kind!=Mapping::Dram)continue;
            DramRun* last=nullptr;
            for(auto& run:dram_runs_)if(run.table==table&&run.start+run.count==address&&run.offset+run.count==map.offset)last=&run;
            if(last)++last->count;else dram_runs_.push_back({uint16_t(address),map.offset,1,uint8_t(table)});
        }
    }
    // The installed polling handler wins over every map and charges cycles.
    fast_read_[0xb5d]=fast_write_[0xb5d]=nullptr;
}
void Dcs2::refresh_dram_view()noexcept{
    for(const auto& run:dram_runs_){
        uint16_t** table=(run.table?fast_write_:fast_read_).data()+run.start;
        const size_t first=size_t(dram_page_)+run.offset;
        if(first+run.count<=dram_.size()){
            uint16_t* word=dram_.data()+first;
            for(unsigned i=0;i<run.count;++i)table[i]=word+i;
        }else for(unsigned i=0;i<run.count;++i)
            table[i]=first+i<dram_.size()?dram_.data()+first+i:nullptr;
    }
    fast_read_[0xb5d]=fast_write_[0xb5d]=nullptr;
}
void Dcs2::remap(){
    invalidate_quiet_prefixes();
    sram_enabled_=(sdrc_[0]&0x800)!=0;
    for(unsigned address=0x800;address<=0x37ff;++address){
        Map map;
        if(sram_enabled_){
            if(!(sdrc_[0]&0x1000))map={Mapping::Sram,uint16_t(address-0x800)};
            else if(address>=0x1800&&address<0x2800)map={Mapping::Sram,uint16_t(address+0x1800)};
            else if(address>=0x2800)map={Mapping::Sram,uint16_t(address-0x800)};
        }
        read_map_[address]=write_map_[address]=map;
    }
    if((sdrc_[0]&0x20)&&(sdrc_[0]&3)!=3){
        unsigned start=sdrc_[0]&3;
        const unsigned size=!(sdrc_[0]&0x10)&&start!=0?4096:1024;
        start=start==0?0:start==1?0x3000:0x3400;
        if(start+size>read_map_.size())throw std::runtime_error("SDRC ROM bank exceeds the 14-bit DSP data space");
        for(unsigned i=0;i<size;++i)read_map_[start+i]={Mapping::Rom,uint16_t(i)};
    }
    if(sdrc_[1]&3){
        unsigned start=sdrc_[1]&3;start=start==1?0:start==2?0x3000:0x3400;
        for(unsigned i=0;i<1024;++i)read_map_[start+i]=write_map_[start+i]={Mapping::Dram,uint16_t(i)};
    }
    update_bank_pointers();
    rebuild_data_view();
}
uint16_t Dcs2::mapped_read(const Map& map)const{
    switch(map.kind){
    case Mapping::Sram:return sram_.at(map.offset);
    case Mapping::Rom:return boot_rom_.at(rom_page_+map.offset);
    case Mapping::Dram:return dram_.at(dram_page_+map.offset);
    case Mapping::Unmapped:return 0xffff;
    }
    throw std::logic_error("DCS invalid data-map descriptor");
}
void Dcs2::mapped_write(const Map& map,uint16_t value){
    switch(map.kind){
    case Mapping::Sram:{uint16_t& word=sram_.at(map.offset);if(spec_log_)spec_undo_.push_back({&word,word});word=value;break;}
    case Mapping::Dram:{uint16_t& word=dram_.at(dram_page_+map.offset);if(spec_log_)spec_undo_.push_back({&word,word});word=value;break;}
    case Mapping::Unmapped:case Mapping::Rom:break; // original unmapped/ROM write behavior
    }
}
uint32_t Dcs2::read_program(uint16_t address){
    return peek_program(address);
}
uint32_t Dcs2::peek_program(uint16_t address)const noexcept{
    address&=0x3fff;
    if(address<program_.size())return program_[address];
    if(address>=0x800&&sram_enabled_){
        const unsigned offset=0x4800+2*(address-0x800);
        return uint32_t(sram_[offset])|(uint32_t(sram_[offset+1])<<16);
    }
    return 0xffffffff; // map.unmap_value_high(), 32-bit container for 24-bit PM
}
void Dcs2::write_program(uint16_t address,uint32_t value){
    address&=0x3fff;
    // Run-ahead may store to external program SRAM (undone on rollback) but
    // never to the internal program RAM the boot loader and timers inspect.
    if(spec_guard_){
        if(address<program_.size())throw std::logic_error("DCS run-ahead reached an internal program write");
    }else require_bus_time("program write");
    ++stats_.dsp_program_writes;
    invalidate_quiet_prefixes();
    if(address<program_.size()){program_[address]=value;return;}
    if(address>=0x800&&sram_enabled_){
        const unsigned offset=0x4800+2*(address-0x800);
        if(spec_log_){spec_undo_.push_back({&sram_[offset],sram_[offset]});spec_undo_.push_back({&sram_[offset+1],sram_[offset+1]});}
        sram_[offset]=uint16_t(value);sram_[offset+1]=uint16_t(value>>16);
    }
}
void Dcs2::invalidate_quiet_prefixes()noexcept{
    // Epochs make host uploads/remaps constant-time. Wrapping can only make
    // old entries match after 2^32 mutations, so explicitly clear on wrap.
    if(++quiet_program_generation_==0){
        quiet_prefix_generation_.fill(0);quiet_program_generation_=1;
    }
}
bool Dcs2::is_quiet_prefix_opcode(uint32_t opcode)const noexcept{
    if(Adsp2104::is_quiet_register_opcode(opcode))return true;
    if(opcode&0xff000000u)return false;
    const unsigned high=opcode>>16;
    // DCS program reads are side-effect-free for every PM address, including
    // unmapped words. Keep this board-specific: an arbitrary ADSP bus may
    // observe reads. The original executor still applies ALU/shift, PX and
    // DAG effects; PM writes remain barriers because they can replace code.
    if((high>=0x50&&high<=0x57)||(high==0x11&&!(opcode&0x8000)))return true;
    // Immediate-address memory transfers to/from groups 0..2. Group3 can
    // acknowledge IRQs, pop stacks, or write SPORT/timer state, so exclude it.
    const bool read=high>=0x80&&high<=0x8b;
    const bool write=high>=0x90&&high<=0x9b;
    if(!read&&!write)return false;
    if((high&0x0c)!=0&&(opcode&15)>=12)return false;
    const unsigned address=(opcode>>4)&0x3fff;
    // The installed polling handler changes cycle debt even over banked RAM.
    if(address==0x0b5d)return false;
    const auto kind=(read?read_map_[address]:write_map_[address]).kind;
    if(kind!=Mapping::Unmapped)return true;
    // Only private IRAM is eligible without a mapping. All mailbox/FIFO,
    // SDRC, timer/control, and unmapped accesses keep the scalar path.
    return address>=0x3800&&address<0x3a00;
}
unsigned Dcs2::quiet_prefix_count(uint16_t pc)const noexcept{
    if(pc>=0x4000)return 0;
    if(quiet_prefix_generation_[pc]!=quiet_program_generation_){
        const unsigned maximum=std::min(32u,0x4000u-pc);
        unsigned count=0;
        while(count<maximum&&is_quiet_prefix_opcode(
                  peek_program(uint16_t(pc+count))))++count;
        quiet_prefix_count_[pc]=uint8_t(count);
        quiet_prefix_generation_[pc]=quiet_program_generation_;
    }
    return quiet_prefix_count_[pc];
}
uint64_t Dcs2::polling_loop_limit(unsigned& threshold,unsigned& condition,unsigned& period,
    bool ignore_debt)const noexcept{
    // This installed handler always wins over RAM maps. A nonzero pending
    // word takes the real conditional call, which must remain interpreted.
    // Run-ahead asks about a loop head that follows the retained debt.
    if(reset_asserted_||(cycle_debt_&&!ignore_debt)||polling_value_||cpu_.pc()>0x3ff9)return 0;
    const unsigned pc=cpu_.pc();
    if(peek_program(uint16_t(pc))!=0x80b5da||
       peek_program(uint16_t(pc+1))!=0x227a0f||
       peek_program(uint16_t(pc+4))!=0x0d02a3||
       peek_program(uint16_t(pc+5))!=0x26e20f)return 0;
    const uint32_t call=peek_program(uint16_t(pc+2));
    const uint32_t immediate=peek_program(uint16_t(pc+3));
    const uint32_t branch=peek_program(uint16_t(pc+6));
    if((call&0xfffc000fu)!=0x001c0001u||
       (immediate&0xfff0000fu)!=0x00400004u||
       (branch&0xfffc0000u)!=0x00180000u||
       ((branch>>4)&0x3fff)!=pc)return 0;
    threshold=(immediate>>4)&0xffff;condition=branch&15;
    if(!cpu_.can_repeat_polling_loop(threshold,condition))return 0;
    // read_data tests the preincrement value. Its first six reads cost one
    // cycle; later reads add the scalar executor's one-cycle yield debt.
    // Bound before the uint32 counter wraps and re-enters that warm-up regime.
    period=7+(polling_count_>5);
    return polling_count_>5?uint64_t(UINT32_MAX)-polling_count_+1:6-polling_count_;
}
uint16_t Dcs2::read_data(uint16_t address){
    address&=0x3fff;
    // The polling word is board-private; only the rollback replay reads it.
    if(spec_guard_&&address!=0xb5d&&!private_data(address,false))throw std::logic_error("DCS run-ahead reached a host-coupled data read");
    // The speedup read/write handlers are reinstalled after every SDRC map.
    if(address==0xb5d){++stats_.dsp_poll_reads;if(polling_count_++>5)cpu_.eat_cycles(2000);return polling_value_;}
    // Banks can cover the control/IRAM ranges when explicitly installed there.
    if(read_map_[address].kind!=Mapping::Unmapped)return mapped_read(read_map_[address]);
    if(address>=0x3800&&address<0x3a00)return iram_[address-0x3800];
    if(address>=0x3fe0){++stats_.dsp_register_reads;return control_read_register(address-0x3fe0);}
    if(address>=0x480&&address<0x484){++stats_.dsp_sdrc_reads;return sdrc_read(address-0x480);}
    switch(address){
    case 0x400:++stats_.dsp_input_reads;return input_; // DCS2 m_auto_ack is false
    case 0x402:++stats_.dsp_control_reads;output_control_cycles_=cycles_;return output_control_;
    case 0x403:{
        ++stats_.dsp_status_reads;
        if(spec_guard_)spec_fifo_reads_=true;
        uint16_t value=(latch_&INPUT_EMPTY?0:0x80)|(latch_&OUTPUT_EMPTY?0x40:0);
        if(transfer_.state)value|=8;
        else if(fifo_status_)value|=fifo_status_(cpu_.pc())&0x38;
        return value;
    }
    case 0x404:case 0x405:case 0x406:case 0x407:
        ++stats_.dsp_fifo_reads;
        if(spec_guard_)spec_fifo_reads_=true;
        return fifo_read_?fifo_read_(cpu_.pc()):0xffff;
    default:return 0xffff;
    }
}
void Dcs2::write_data(uint16_t address,uint16_t value){
    address&=0x3fff;
    if(spec_guard_&&!private_data(address,true))throw std::logic_error("DCS run-ahead reached a host-coupled data write");
    if(address==0xb5d){++stats_.dsp_poll_writes;polling_count_=0;polling_value_=value;return;}
    if(write_map_[address].kind!=Mapping::Unmapped){mapped_write(write_map_[address],value);return;}
    if(address>=0x3800&&address<0x3a00){
        uint16_t& word=iram_[address-0x3800];
        if(spec_log_)spec_undo_.push_back({&word,word});
        word=value;return;
    }
    if(address>=0x3fe0){++stats_.dsp_register_writes;control_write(address-0x3fe0,value);return;}
    if(address>=0x480&&address<0x484){++stats_.dsp_sdrc_writes;sdrc_write(address-0x480,value);return;}
    switch(address){
    case 0x400:
        ++stats_.dsp_input_acks;
        // The input-empty callback may publish the next mailbox word.
        latch_|=INPUT_EMPTY;cpu_.set_irq(ADSP2104_IRQ2,false);
        set_input_empty(true);break;
    case 0x401:++stats_.dsp_output_writes;queue_output(value);break;
    case 0x402:++stats_.dsp_control_writes;sync_.push_back({Deferred::OutputControl,value});break;
    default:break;
    }
}
uint16_t Dcs2::dram_word(size_t address)const{return dram_.at(address);}
uint16_t Dcs2::sdrc_read(unsigned offset)const{
    if(offset!=3)return sdrc_[offset];
    constexpr uint16_t replies[]{0x5a81,0x5aa4,0,0x5ab9,0x5a03,0x5a69,0x5a20,0x5aff};
    const unsigned mode=sdrc_[0]>>13;
    return mode==2?uint16_t(0x5a00|((sdrc_seed_&0x3f)<<1)):replies[mode];
}
void Dcs2::sdrc_write(unsigned offset,uint16_t value){
    const uint16_t diff=sdrc_[offset]^value;
    switch(offset){
    case 0:sdrc_[0]=value;if(diff&0x1833)remap();if(diff&0x380)update_bank_pointers();break;
    case 1:sdrc_[1]=value;if(diff&3)remap();break;
    case 2:sdrc_[2]=value;if(diff&0x1fff)update_bank_pointers();break;
    case 3:
        switch(sdrc_[0]>>13){
        case 0:case 2:break;
        case 1:sdrc_seed_=uint8_t(value);break;
        case 3:sdrc_seed_=uint8_t((sdrc_seed_<<1)|1);break;
        case 4:sdrc_seed_=uint8_t(sdrc_seed_+(sdrc_seed_>>1));break;
        case 5:sdrc_seed_=uint8_t(sdrc_seed_^((sdrc_seed_<<1)|1));break;
        case 6:sdrc_seed_=uint8_t((((sdrc_seed_<<7)^(sdrc_seed_<<5)^(sdrc_seed_<<4)^(sdrc_seed_<<3))&0x80)|(sdrc_seed_>>1));break;
        case 7:sdrc_seed_=uint8_t(~sdrc_seed_);break;
        }
    }
}
uint16_t Dcs2::control_read_register(unsigned offset){
    if(offset==0)return 0xffff; // ADSP-2181 IDMA is absent on 2104
    if(offset==5){
        const uint16_t value=(control_[6]&control_[5])|(progflags_&uint16_t(~control_[6]));
        progflags_^=6;return value;
    }
    if(offset==TIMER_COUNT)update_timer_count();
    return control_[offset];
}
void Dcs2::control_write(unsigned offset,uint16_t value){
    control_[offset]=value;
    switch(offset){
    case SYSCONTROL:
        if(value&0x200){boot();sync_.push_back({Deferred::CoreReset,0});control_[SYSCONTROL]=0;}
        if(!(value&0x800))cancel(Audio);
        if(value&0x1000)schedule(Sport0,160);else cancel(Sport0);
        break;
    case S1_AUTOBUF:if(!(value&2))cancel(Audio);break;
    case S1_CONTROL:
        // The selected MAME backend only logs companding. Failing explicitly
        // prevents presenting undecoded samples as correct PC audio.
        if(((value>>4)&3)>=2)throw std::runtime_error("SPORT1 companded audio requires a validated decoder");
        break;
    case TIMER_SCALE:{const unsigned scale=(value&0xff)+1;
        if(scale!=timer_scale_){update_timer_count();timer_scale_=scale;reset_timer();}break;}
    case TIMER_COUNT:timer_start_count_=value;reset_timer();break;
    case TIMER_PERIOD:
        if(value!=timer_period_){update_timer_count();timer_period_=value;reset_timer();}break;
    default:break;
    }
}
uint16_t Dcs2::sport_receive(unsigned port){
    if(port>1)throw std::out_of_range("ADSP SPORT receive port");
    require_bus_time("SPORT receive");
    return 0; // unbound MAME m_sport_rx_cb default is exactly zero
}
void Dcs2::sport_transmit(unsigned port,uint16_t){
    if(port>1)throw std::out_of_range("ADSP SPORT transmit port");
    require_bus_time("SPORT transmit");++stats_.dsp_sport_transmits;
    if(port!=1)return; // no SPORT0 DAC in the pinned board
    if(!(control_[SYSCONTROL]&0x800)||!(control_[S1_AUTOBUF]&2)){cancel(Audio);return;}
    audio_ireg_=(control_[S1_AUTOBUF]>>9)&7;
    const unsigned mreg=((control_[S1_AUTOBUF]>>7)&3)|(audio_ireg_&4);
    const int32_t increment=cpu_.mreg(mreg);
    audio_size_=cpu_.lreg(audio_ireg_);
    if(increment<=0||audio_size_==0||audio_size_%(4*unsigned(increment)))
        throw std::runtime_error("SPORT1 autobuffer requires positive increment and whole stereo half-buffers");
    audio_increment_=unsigned(increment);
    cpu_.set_ireg(audio_ireg_,cpu_.ireg(audio_ireg_)&~0xfu);
    sample_period_=(control_[S1_CONTROL]&0x4000)?64u*(uint32_t(control_[S1_SCLKDIV])+1):512;
    const uint64_t numerator=uint64_t(sample_period_)*audio_size_;
    audio_denominator_=4*audio_increment_;
    audio_whole_=numerator/audio_denominator_;audio_remainder_=uint32_t(numerator%audio_denominator_);
    if(!audio_whole_)throw std::runtime_error("SPORT1 audio timer period is shorter than one DSP cycle");
    audio_floor_=cycles_;audio_fraction_=0;schedule_audio();
}
void Dcs2::schedule_audio(){
    audio_floor_=checked_add(audio_floor_,audio_whole_);
    const uint64_t fraction=uint64_t(audio_fraction_)+audio_remainder_;
    audio_floor_=checked_add(audio_floor_,fraction/audio_denominator_);
    audio_fraction_=uint32_t(fraction%audio_denominator_);
    schedule_at(Audio,checked_add(audio_floor_,audio_fraction_?1:0));
}
void Dcs2::transfer_audio(){
    // MAME dcs_reset clears size/increment without cancelling an already
    // armed periodic register timer. dcs_irq deliberately substitutes1 for a
    // zero increment: that reset callback transfers zero frames but still
    // performs the original index-wrap/IRQ logic and keeps its timer period.
    const unsigned count=audio_size_/(2*(audio_increment_?audio_increment_:1));
    if(count>0x800)throw std::runtime_error("SPORT1 half-buffer exceeds pinned MAME's 0x800-word buffer");
    uint32_t address=cpu_.ireg(audio_ireg_);
    if(count){
        if(!pcm_)throw std::runtime_error("real DCS stereo PCM is ready but no host audio sink is bound");
        // Bounded above (0x800 words): no heap allocation per audio block.
        std::array<int16_t,0x800> samples;
        for(unsigned i=0;i<count;++i){samples[i]=int16_t(read_data(uint16_t(address)));address+=audio_increment_;}
        if(journaling_&&!is_shadow_){primary_blocks_.push_back({std::vector<int16_t>(samples.begin(),samples.begin()+count),dsp_clock_hz,sample_period_});block_unsynced_=true;}
        else pcm_(samples.data(),count/2,dsp_clock_hz,sample_period_);
        pcm_frames_+=count/2;
        ++stats_.pcm_blocks;stats_.pcm_frames+=count/2;
    }
    const uint32_t base=cpu_.ibase(audio_ireg_);
    if(address>=base+audio_size_){address=base;cpu_.set_irq(ADSP2104_IRQ1,true);schedule(Irq1Clear,1);}
    cpu_.set_ireg(audio_ireg_,address);
    schedule_audio();
}
void Dcs2::timer_enable(bool enabled){
    require_bus_time("timer enable");++stats_.dsp_timer_enables;
    if(enabled){timer_enabled_=true;reset_timer();}
    else{update_timer_count();timer_enabled_=false;cancel(Internal);}
}
void Dcs2::update_timer_count(){
    if(!timer_enabled_)return;
    uint64_t elapsed=(cycles_-timer_start_cycles_)/timer_scale_;
    if(elapsed<uint64_t(timer_start_count_)+1)timer_start_count_-=uint32_t(elapsed);
    else{elapsed-=uint64_t(timer_start_count_)+1;elapsed%=uint64_t(timer_period_)+1;timer_start_count_=timer_period_-uint32_t(elapsed);}
    control_[TIMER_COUNT]=uint16_t(timer_start_count_);
}
void Dcs2::reset_timer(){
    if(!timer_enabled_)return;
    timer_start_cycles_=cycles_;timers_fired_=0;
    if(!timer_ignore_&&read_program(0x18)==0x0c0030&&read_program(0x19)==0x804828&&
        read_program(0x1a)==0x904828&&read_program(0x1b)==0x0c0020&&read_program(0x1c)==0x0a001f)
        timer_ignore_=true; // same recognized DRAM-refresh optimization
    if(!timer_ignore_)schedule(Internal,uint64_t(timer_scale_)*(uint64_t(timer_start_count_)+1));
}
void Dcs2::schedule(TimerId timer,uint64_t delay,uint32_t parameter){schedule_at(timer,checked_add(cycles_,delay),parameter);}
void Dcs2::schedule_at(TimerId timer,uint64_t deadline,uint32_t parameter){
    if(deadline<cycles_)throw std::runtime_error("DCS timer would run backwards");
    // Run-ahead is bounded by the deadline that existed when it started.
    require_bus_time("timer scheduling");
    timers_[timer]={deadline,++sequence_,parameter};
    timer_check_deadline_=std::min(timer_check_deadline_,deadline);
}
void Dcs2::pulse(unsigned line){cpu_.set_irq(line,true);cpu_.set_irq(line,false);}
void Dcs2::queue_output(uint16_t value){pre_output_=value;sync_.push_back({Deferred::Output,0});}
void Dcs2::flush_sync(){
    while(!sync_.empty()){
        const Sync event=sync_.front();sync_.pop_front();
        switch(event.kind){
        case Deferred::Output:
            set_output_full(true);latch_&=uint16_t(~OUTPUT_EMPTY);output_=pre_output_;
            if(output_event_)output_event_();
            break;
        case Deferred::OutputControl:output_control_=event.data;output_control_cycles_=0;break;
        case Deferred::Acknowledge:latch_|=OUTPUT_EMPTY;break;
        case Deferred::CoreReset:cpu_.reset();break;
        }
    }
}
void Dcs2::fire(TimerId timer,uint32_t parameter){
    require_bus_time("timer callback");++stats_.timers[timer];
    switch(timer){
    case Sport0:if(cycles_-output_control_cycles_>5)pulse(ADSP2104_SPORT0_RX);schedule(Sport0,16000);break;
    case Internal:
        ++timers_fired_;
        if(!timer_ignore_&&(timer_period_>10||timer_scale_>1))
            schedule_at(Internal,checked_add(timer_start_cycles_,uint64_t(timer_scale_)*
                (uint64_t(timer_start_count_)+1+uint64_t(timers_fired_)*(uint64_t(timer_period_)+1))));
        pulse(ADSP2104_TIMER);break;
    case Audio:transfer_audio();break;
    case Ack1:
        if(!(latch_&OUTPUT_EMPTY)){schedule(Ack1,16,parameter);break;}
        queue_output(uint16_t(parameter));schedule(Ack2,16);break;
    case Ack2:
        if(!(latch_&OUTPUT_EMPTY)){schedule(Ack2,16,parameter);break;}
        queue_output(0x000a);break;
    case AckStage2:
        if(!(latch_&OUTPUT_EMPTY)){schedule(AckStage2,16,parameter);break;}
        queue_output(uint16_t(parameter));sync_.push_back({Deferred::OutputControl,uint16_t((output_control_&~0xff00)|0x300)});break;
    case HleWatchdog:
        if(transfer_.fifo_entries&&parameter==transfer_.writes_left)consume_fifo();
        schedule(HleWatchdog,16000,transfer_.writes_left);break;
    case Irq1Clear:cpu_.set_irq(ADSP2104_IRQ1,false);break;
    case TimerCount:throw std::logic_error("invalid DCS timer");
    }
}
void Dcs2::dispatch_due(){
    for(unsigned limit=0;limit<100000;++limit){
        unsigned first=TimerCount;
        timer_check_deadline_=UINT64_MAX;
        for(unsigned i=0;i<TimerCount;++i){
            timer_check_deadline_=std::min(timer_check_deadline_,timers_[i].due);
            if(timers_[i].due<=cycles_&&
                (first==TimerCount||timers_[i].due<timers_[first].due||
                 (timers_[i].due==timers_[first].due&&timers_[i].sequence<timers_[first].sequence)))first=i;
        }
        if(first==TimerCount)return;
        const uint32_t parameter=timers_[first].parameter;cancel(TimerId(first));
        fire(TimerId(first),parameter);if(!sync_.empty())flush_sync();
    }
    throw std::runtime_error("DCS timer callbacks did not advance time");
}
bool Dcs2::step_instruction(){
    if(!error_.empty())return false;
    try{
        if(reset_asserted_)throw std::runtime_error("cannot single-step a DSP held in reset");
        settle();
        process_events();
        const unsigned used=cpu_.execute(1);
        cycles_=checked_add(cycles_,used);process_events();return true;
    }catch(const std::exception& e){return fail(e.what());}
}
bool Dcs2::advance_dsp_cycles(uint64_t count){
    if(!error_.empty())return false;
    if(!count&&no_events_due())return true;
    try{
        const uint64_t target=checked_add(cycles_,count);
        process_events();
        while(cycles_<target){
            // A clamped MAME eat_cycles/IDLE/busy-loop can consume one cycle
            // past its slice. Preserve that debt across host advance calls.
            if(reset_asserted_||cycle_debt_){
                uint64_t amount=reset_asserted_?target-cycles_:std::min<uint64_t>(cycle_debt_,target-cycles_);
                // process_events established a future conservative deadline.
                // A cancelled timer may leave it early; dispatch_due merely
                // refreshes that bound before continuing through inert debt.
                amount=std::min(amount,timer_check_deadline_-cycles_);
                cycles_+=amount;if(cycle_debt_)cycle_debt_-=unsigned(std::min<uint64_t>(cycle_debt_,amount));
                if(cycles_>=timer_check_deadline_)dispatch_due();continue;
            }
            if(ahead_){
                // These instructions already ran, one per cycle, and were
                // proved free of board effects; only bus time catches up.
                const uint64_t amount=std::min(target-cycles_,ahead_);
                cycles_+=amount;ahead_-=amount;spec_consumed_+=amount;
                if(!ahead_)commit_speculation();
                continue;
            }
            if(target-cycles_>1){
                // Each scalar execute(1) of a stable self-jump retires one
                // instruction and incurs one cycle of debt. Stop before the
                // timer edge so its exact instruction/debt ordering remains
                // on the ordinary path. Trace hooks and eligible IRQs force
                // scalar execution through the core's proof predicate.
                const uint64_t amount=std::min(target-cycles_,timer_check_deadline_-cycles_-1);
                if(amount>1){
                    if(amount>=7){
                        unsigned threshold=0,condition=0,period=0;
                        const uint64_t limit=polling_loop_limit(threshold,condition,period);
                        const uint64_t iterations=limit?std::min(limit,amount/period):0;
                        if(iterations&&cpu_.repeat_polling_loop(threshold,condition,iterations)){
                            polling_count_+=uint32_t(iterations);
                            stats_.polling_folds+=iterations*7;
                            cycles_+=iterations*period;continue;
                        }
                    }
                    const uint32_t opcode=peek_program(cpu_.pc());
                    if(cpu_.repeat_self_jump(opcode,amount/2+(amount&1))){
                        stats_.self_jump_folds+=amount/2+(amount&1);
                        cycles_+=amount;cycle_debt_=unsigned(amount&1);continue;
                    }
                    if(is_shadow_&&run_ahead_&&cycles_>=spec_holdoff_){
                        // A shadow advances in long strides between journal
                        // stamps and never receives the quiet-window queries
                        // that start run-ahead for the primary, so it asks
                        // here: the same exact batch executor instead of one
                        // scalar step (with event processing) per instruction.
                        speculate();
                        if(ahead_)continue;
                    }
                    {
                        const unsigned limit=cpu_.quiet_prefix_limit(
                            unsigned(std::min<uint64_t>(32,amount)));
                        const unsigned prefix=limit?std::min(limit,quiet_prefix_count(cpu_.pc())):0;
                        if(prefix>1){
                            // The live proof excludes IRQs, observers, loop
                            // endpoints, observable memory/control operations
                            // and slice yields. Private RAM transfers retain
                            // their original access order and take one cycle.
                            // Use the original executor for every instruction;
                            // no callback can observe the deferred board clock.
                            // The first timer-bearing cycle remains scalar.
                            const unsigned used=cpu_.execute(prefix);
                            if(used!=prefix)throw std::logic_error("proved DSP quiet prefix changed its cycle charge");
                            stats_.prefix_instructions+=prefix;
                            cycles_+=prefix;continue;
                        }
                    }
                }
            }
            const unsigned used=cpu_.execute(1);cycle_debt_=used-1;
            ++stats_.scalar_steps;
            ++cycles_;process_events();
        }
        return true;
    }catch(const std::exception& e){return fail(e.what());}
}
uint64_t Dcs2::quiet_bus_ticks()noexcept{
    if(!error_.empty()||!sync_.empty()||cycles_>=timer_check_deadline_)return 0;
    // Only a source-proved prefix may move past the next DSP instruction.
    // No execution is skipped: advance_dsp_cycles uses the original executor
    // for every instruction and keeps observable/event-bearing steps scalar.
    // IDLE is a slice yield here; m_idle is never treated as a sleep deadline.
    uint64_t cycles=timer_check_deadline_-cycles_-1;
    try{
        if(ahead_){
            // Already executed and proved private up to cycle_debt_+ahead_.
            if(run_ahead_&&!spec_blocked_&&ahead_<run_ahead_low_water)speculate();
            cycles=std::min(cycles,uint64_t(cycle_debt_)+ahead_);
        }else{
            unsigned threshold=0,condition=0,period=0;
            const uint64_t polling_limit=polling_loop_limit(threshold,condition,period);
            if(polling_limit)cycles=std::min(cycles,polling_limit*period);
            else if(!reset_asserted_&&!cpu_.can_repeat_self_jump(peek_program(cpu_.pc()))){
                uint64_t quiet=cycle_debt_;
                if(run_ahead_&&cycles_>=spec_holdoff_)speculate();
                if(ahead_)quiet+=ahead_;
                else if(cycles>quiet){
                    const unsigned maximum=unsigned(std::min<uint64_t>(32,cycles-quiet));
                    const unsigned limit=cpu_.quiet_prefix_limit(maximum);
                    // Static classification is versioned by every program mutation
                    // and SDRC remap; dynamic IRQ/trace/loop state is checked above.
                    if(limit)quiet+=std::min(limit,quiet_prefix_count(cpu_.pc()));
                }
                cycles=std::min(cycles,quiet);
            }
        }
    }catch(const std::exception& e){fail(e.what());return 0;}
    // floor((phase + 4*ticks)/25) <= cycles, with no intermediate overflow.
    const uint64_t whole=cycles/4;
    const uint64_t tail=((cycles%4)*25+24-bus_phase_)/4;
    if(whole>(UINT64_MAX-tail)/25)return UINT64_MAX;
    return whole*25+tail;
}
bool Dcs2::private_data(uint16_t address,bool write)const noexcept{
    // Same decode order as read_data/write_data. The polling word changes the
    // cycle charge; everything unmapped outside IRAM is a mailbox, FIFO, SDRC
    // or control register, or reads as open bus.
    if(address==0xb5d)return false;
    if((write?write_map_:read_map_)[address].kind!=Mapping::Unmapped)return true;
    if(address>=0x3800&&address<0x3a00)return true;
    // A shadow reads its own copy of the sound FIFO (status 0x403, data 0x404-0x407), which only journal entries
    // fill, and its latches change only at journal entries, timers and the DSP's own mailbox accesses: all outside
    // a shadow's run (speculate). The primary's FIFO belongs to the host and stays coupled.
    return is_shadow_&&!write&&address>=0x403&&address<=0x407;
}
void Dcs2::require_bus_time(const char* operation)const{
    if(spec_guard_||ahead_)throw std::logic_error(std::string("DCS run-ahead reached a board effect: ")+operation);
}
void Dcs2::set_run_ahead(bool enabled){
    if(journaling_&&!is_shadow_)journal_.push_back({JRunAhead,enabled,cycles_});
    if(!error_.empty())return;
    try{settle();run_ahead_=enabled;}catch(const std::exception& e){fail(e.what());}
}
void Dcs2::commit_speculation()noexcept{
    // Bus time has reached the run-ahead point: nothing can roll back now.
    spec_undo_.clear();spec_consumed_=0;spec_blocked_=false;spec_fifo_reads_=false;++stats_.ahead_commits;
    spec_cap_=std::min(spec_cap_*2,run_ahead_max_cap);
}
void Dcs2::settle(){
    if(!ahead_)return;
    // FIFO words a shadow's run consumed are not in the undo log; such a run ends before the next journal entry
    // (speculate), so nothing can ask for this. Fail the shadow rather than continue from a wrong state.
    if(spec_fifo_reads_)throw std::logic_error("DCS shadow run-ahead that read the FIFO was asked to roll back");
    // Undo every speculative memory write, restore the registers and polling
    // counter saved when this run started, then replay exactly the cycles bus
    // time has already covered. The replay is deterministic: it starts from
    // the same state and touches only registers, private RAM and the polling
    // word, none of which anything else can have changed in between.
    ++stats_.rollbacks;stats_.rollback_discarded+=ahead_;stats_.rollback_reexecuted+=spec_consumed_;
    for(auto entry=spec_undo_.rbegin();entry!=spec_undo_.rend();++entry)*entry->word=entry->old;
    spec_undo_.clear();
    // Restored program SRAM may differ from what cached prefix proofs saw.
    invalidate_quiet_prefixes();
    cpu_.restore(spec_snapshot_);polling_count_=spec_polling_count_;
    ahead_=0;
    // Bus time pays retained debt before it consumes run-ahead cycles.
    if(spec_consumed_&&cycle_debt_)throw std::logic_error("DCS run-ahead consumed cycles before retained debt");
    struct Guard {bool& flag;explicit Guard(bool& f):flag(f){flag=true;}~Guard(){flag=false;}} guard(spec_guard_);
    // Scalar replay, exactly as the lock-step path executes: one instruction
    // per cycle, a polling read past its warm-up leaving one cycle of debt.
    for(uint64_t remaining=spec_consumed_;remaining;){
        const unsigned used=cpu_.execute(1);
        if(used>remaining){cycle_debt_=unsigned(used-remaining);break;}
        remaining-=used;
    }
    spec_consumed_=0;spec_blocked_=false;
    // Host traffic usually arrives in bursts; restart cautiously.
    spec_cap_=run_ahead_min_cap;spec_holdoff_=cycles_+run_ahead_holdoff;
}
void Dcs2::speculate(){
    if(reset_asserted_)return;
    // Same exclusive bound as the folded paths: the cycle that reaches a timer
    // deadline stays on the scalar path with its exact event ordering.
    const uint64_t room=timer_check_deadline_-cycles_-1;
    const uint64_t taken=uint64_t(cycle_debt_)+ahead_;
    if(room<=taken){++stats_.stop_deadline;return;}
    const uint64_t depth=spec_consumed_+ahead_;
    if(depth>=run_ahead_max_depth){++stats_.stop_cap;return;}
    uint64_t budget=std::min({room-taken,uint64_t(spec_cap_),run_ahead_max_depth-depth});
    if(is_shadow_){
        // A shadow's host is the journal: every host action is an entry with a cycle stamp, applied when bus time
        // is exactly there (shadow_run_to). A run that ends at the next stamp can therefore never be rolled back,
        // which is what lets it include reads of the shadow's own FIFO copy (private_data).
        if(spec_limit_<=cycles_||spec_limit_-cycles_<=taken){++stats_.stop_cap;return;}
        budget=std::min(budget,spec_limit_-cycles_-taken);
    }
    spec_blocked_=false;
    // The interpreter runs the plan/admit/execute loop itself (one call per
    // batch); the polling-loop fold and every stop's statistics stay here.
    Adsp2104::SpecGate gate;
    gate.fast_read=fast_read_.data();gate.fast_write=fast_write_.data();
    gate.slow_private=[](void* board,uint16_t address,bool write){return static_cast<Dcs2*>(board)->private_data(address,write);};
    gate.context=this;gate.poll_address=0xb5d;gate.program_guard=uint32_t(program_.size());
    if(!ahead_){
        // A new run whose first instruction is not admitted executes nothing, so
        // there is nothing to undo or replay: report that stop exactly as the
        // batch would (same flags and statistics) without the register snapshot.
        uint32_t opcode=0;uint16_t address=0;
        const Adsp2104::SpecStop first=cpu_.peek_planned(gate,opcode,address);
        if(first==Adsp2104::SpecStop::Unsafe||first==Adsp2104::SpecStop::Data){
            ++stats_.ahead_sessions;spec_blocked_=true;
            if(first==Adsp2104::SpecStop::Unsafe){++stats_.stop_unsafe;++stats_.unsafe_opcode[(opcode>>16)&0xff];}
            else ++stats_.stop_address[address>=0x400&&address<0x408?0:address>=0x480&&address<0x484?1:
                address==0xb5d?2:address>=0x3fe0?3:4];
            return;
        }
        cpu_.save(spec_snapshot_);spec_polling_count_=polling_count_;
        spec_undo_.clear();spec_consumed_=0;spec_fifo_reads_=false;++stats_.ahead_sessions;
    }
    struct Guard {
        Dcs2& board;
        explicit Guard(Dcs2& b):board(b){board.spec_guard_=board.spec_log_=true;}
        ~Guard(){board.spec_guard_=board.spec_log_=false;}
    } guard(*this);
    uint64_t done=0;
    while(done<budget){
        uint32_t opcode=0;uint16_t address=0;
        const uint64_t before=done;
        Adsp2104::SpecStop stop;
        try{stop=cpu_.run_planned(budget,gate,done,opcode,address);}
        catch(...){stats_.ahead_instructions+=done-before;throw;}
        stats_.ahead_instructions+=done-before;
        if(stop==Adsp2104::SpecStop::Budget)break;
        if(stop==Adsp2104::SpecStop::Unsafe){
            spec_blocked_=true;++stats_.stop_unsafe;++stats_.unsafe_opcode[(opcode>>16)&0xff];break;
        }
        if(stop==Adsp2104::SpecStop::Cycles){
            ahead_+=done;
            throw std::logic_error("DCS run-ahead instruction did not take exactly one cycle");
        }
        if(stop==Adsp2104::SpecStop::Poll){
            // The recognised polling loop touches only registers and the
            // board-private polling counter. Fold whole iterations with the
            // same proof and register effect as the lock-step path.
            unsigned threshold=0,condition=0,period=0;
            const uint64_t limit=polling_loop_limit(threshold,condition,period,true);
            const uint64_t iterations=limit?std::min(limit,(budget-done)/period):0;
            if(iterations&&cpu_.repeat_polling_loop(threshold,condition,iterations)){
                polling_count_+=uint32_t(iterations);stats_.polling_folds+=iterations*7;
                done+=iterations*period;continue;
            }
            if(limit){++stats_.stop_cap;break;} // out of budget, not blocked
            // Not a foldable loop: the polling word is never private.
        }
        spec_blocked_=true;
        ++stats_.stop_address[address>=0x400&&address<0x408?0:address>=0x480&&address<0x484?1:
            address==0xb5d?2:address>=0x3fe0?3:4];
        break;
    }
    if(done>=budget)++stats_.stop_cap;
    ahead_+=done;stats_.ahead_cycles+=done;
}
bool Dcs2::advance_bus_ticks(uint64_t ticks){
    return mirrored(0xFF,0,0,[&]{return advance_bus_ticks_impl(ticks);});
}
bool Dcs2::advance_bus_ticks_impl(uint64_t ticks){
    if(!error_.empty())return false;
    try{
        if(ticks==1){
            // The 100 MHz bus most often advances one tick at a time. Its exact
            // 16 MHz DSP ratio is 4/25; the retained phase is always in [0,24].
            // This avoids the general quotient/remainder conversion without
            // bypassing zero-time mailbox/timer synchronization on fractional ticks.
            bus_phase_+=4;
            if(bus_phase_>=25){bus_phase_-=25;return advance_dsp_cycles(1);}
            return no_events_due()||advance_dsp_cycles(0);
        }
        const uint64_t whole=ticks/25;
        if(whole>UINT64_MAX/4)throw std::overflow_error("DCS bus tick conversion overflow");
        const unsigned fraction=bus_phase_+unsigned(ticks%25)*4;
        const uint64_t amount=checked_add(whole*4,fraction/25);
        bus_phase_=fraction%25;
        // A fractional bus advance still retains its phase and must service
        // queued zero-time synchronization. Only a proven empty interval can
        // avoid entering the DSP execution/event machinery altogether.
        return (!amount&&no_events_due())||advance_dsp_cycles(amount);
    }catch(const std::exception& e){return fail(e.what());}
}
bool Dcs2::preprocess(uint16_t value){
    const bool consumed=transfer_.dcs_state?preprocess_stage2(value):preprocess_stage1(value);
    if(consumed){set_input_empty(false);set_input_empty(true);}
    return consumed;
}
bool Dcs2::preprocess_stage1(uint16_t value){
    switch(transfer_.state){
    case 0:
        if(value==0x1a){transfer_.state=1;return true;}
        if(value==0x2a)transfer_.dcs_state=1;
        return false;
    case 1:transfer_.start=value;transfer_.state=2;return true;
    case 2:transfer_.stop=value;transfer_.state=3;return true;
    case 3:
        if(value>2||transfer_.stop<transfer_.start||transfer_.stop>=0x4000)
            throw std::runtime_error("invalid stage-1 DCS program/SRAM transfer bounds or type");
        transfer_.type=value;transfer_.state=4;
        transfer_.writes_left=(transfer_.stop-transfer_.start+1)*(value==0?2:1);
        transfer_.sum=0;
        if(value==1&&(sdrc_[0]&0x1000)){sdrc_[0]&=0xefff;remap();}
        if(value==2&&!(sdrc_[0]&0x1000)){sdrc_[0]|=0x1000;remap();}
        return true;
    case 4:
        transfer_.sum=uint16_t(transfer_.sum+value);
        if(!--transfer_.writes_left)transfer_.state=0;
        if(transfer_.type==0){
            if(transfer_.writes_left&1)transfer_.temp=value;
            else write_program(uint16_t(transfer_.start++),(uint32_t(transfer_.temp)<<8)|(value&0xff));
        }else write_data(uint16_t(transfer_.start++),value);
        if(!transfer_.state)schedule(Ack1,16,transfer_.sum);
        return true;
    default:throw std::logic_error("invalid stage-1 DCS transfer state");
    }
}
bool Dcs2::preprocess_stage2(uint16_t value){
    switch(transfer_.state){
    case 0:if(value==0x55d0||value==0x55d1){transfer_.state=1;return true;}return false;
    case 1:transfer_.start=uint32_t(value)<<16;transfer_.state=2;return true;
    case 2:transfer_.start|=value;transfer_.state=3;return true;
    case 3:transfer_.stop=uint32_t(value)<<16;transfer_.state=4;return true;
    case 4:
        transfer_.stop|=value;
        if(transfer_.stop<transfer_.start||transfer_.stop>=dram_.size())
            throw std::runtime_error("invalid stage-2 DCS DRAM transfer bounds");
        transfer_.state=5;transfer_.writes_left=transfer_.stop-transfer_.start+1;transfer_.sum=0;
        schedule(HleWatchdog,16000,transfer_.writes_left);return true;
    case 5:
        transfer_.sum=uint16_t(transfer_.sum+value);
        if(!--transfer_.writes_left)transfer_.state=0;
        dram_.at(transfer_.start++)=value;
        if(!transfer_.state){schedule(AckStage2,16,transfer_.sum);cancel(HleWatchdog);}
        return true;
    default:throw std::logic_error("invalid stage-2 DCS transfer state");
    }
}
} // namespace gdl
