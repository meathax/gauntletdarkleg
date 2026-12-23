// SPDX-License-Identifier: BSD-3-Clause
#include "live_renderer.h"
#include "gpu_context.h"
#include "d3d12_backend.h"
#include "dump_format.h"
#include "voodoo_state.h"
#include "presenter_picture.h"
#include "../perf_hub.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <span>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace gdl::gpu {
namespace {
constexpr uint32_t tag_read_frame=0x80,tag_stop=0x81;
constexpr uint64_t ring_words=uint64_t(1)<<24;   // 64 MiB of records
constexpr uint64_t ring_mask=ring_words-1;
constexpr uint32_t run_limit=65536;              // words per coalesced record

class Live final : public LiveRenderer {
public:
    Live(unsigned scale,bool exact):scale_(scale),exact_(exact),ring_(ring_words) {
        // Device creation errors (no adapter, shader) surface on a later producer call.
        thread_=std::thread([this]{run();});
        // Wait until the thread has created its device and state. A run that
        // ends at once would otherwise destroy this object from the process's
        // exit handlers while the thread is still initialising: the thread then
        // blocks registering a static object's destructor (the exit lock is
        // held by the exiting thread) and the join below never returns.
        for(int state=started_.load();state==0;state=started_.load())started_.wait(state);
    }
    ~Live() override {
        // Nobody can take a frame after this, so the backlog (up to 64 MiB of records) is skipped instead
        // of rendered: under load, rendering it took over 20 s and tripped the hang guard below.
        abandon_.store(true,std::memory_order_release);
        try{record(tag_stop,nullptr,0);commit(true);}catch(...){stop_.store(true);head_.notify_all();}
        if(thread_.joinable()) {
            // Never hang at exit: if the thread cannot finish (see the constructor),
            // say so and end the process; every output has been written by now.
            if(WaitForSingleObject(static_cast<HANDLE>(thread_.native_handle()),20000)==WAIT_TIMEOUT) {
                std::fprintf(stderr,"GPU renderer thread did not stop within 20 s; ending the process%c",10);std::fflush(nullptr);
                TerminateProcess(GetCurrentProcess(),3);
            }
            thread_.join();
        }
    }

    // ------------------------------------------------------------ producer
    void record(uint32_t tag,const uint32_t* words,size_t count) override {
        close();
        if(count+1>ring_words/2)throw std::runtime_error("GPU renderer record too large");
        reserve(count+1);
        ring_[write_&ring_mask]=tag|(uint32_t(count)<<8);
        const uint64_t at=(write_+1)&ring_mask,first=std::min<uint64_t>(count,ring_words-at);
        if(count) {
            std::memcpy(ring_.data()+at,words,first*4);
            if(count>first)std::memcpy(ring_.data(),words+first,(count-first)*4);
        }
        write_+=count+1;
        commit();
    }
    void append2(uint32_t tag,uint32_t a,uint32_t b) override {
        open(tag,2);
        ring_[write_&ring_mask]=a;ring_[(write_+1)&ring_mask]=b;
        write_+=2;open_count_+=2;
    }
    void append3(uint32_t tag,uint32_t a,uint32_t b,uint32_t c) override {
        open(tag,3);
        ring_[write_&ring_mask]=a;ring_[(write_+1)&ring_mask]=b;ring_[(write_+2)&ring_mask]=c;
        write_+=3;open_count_+=3;
    }
    void append_run(uint32_t tag,uint32_t byte_offset,uint32_t value) override {
        if(open_tag_!=tag||byte_offset!=next_address_||open_count_>=run_limit) {
            close();
            reserve(3);
            open_head_=write_++;open_tag_=tag;open_count_=1;
            ring_[write_++&ring_mask]=byte_offset;
        } else if(write_-tail_cache_>=ring_words)reserve(1);
        ring_[write_++&ring_mask]=value;
        ++open_count_;next_address_=byte_offset+4;
    }
    void publish() override {close();commit(true);}
    void request_frame(const FrameInfo& info) override {
        // Bounded queue of finished images: wait only when the renderer is that far behind.
        for(;;) {
            const uint64_t done=frames_taken_.load()+max_queued_frames;
            if(frames_requested_<done)break;
            const uint64_t finished=frames_done_.load();
            if(finished>frames_taken_.load()||failed_.load())break;    // caller must take frames first
            ++frame_waits_;
            frames_done_.wait(finished);
        }
        const uint32_t words[9]={info.width,info.height,uint32_t(info.sequence),uint32_t(info.sequence>>32),
            uint32_t(info.bus_ticks),uint32_t(info.bus_ticks>>32),uint32_t(info.refresh_attoseconds),uint32_t(info.refresh_attoseconds>>32),
            uint32_t(info.cpu_copy)};
        ++frames_requested_;
        record(tag_read_frame,words,9);
        commit(true);
    }
    bool take_frame(FrameInfo& info,std::vector<uint32_t>& rgba,bool wait) override {
        for(;;) {
            {
                std::lock_guard lock(frame_mutex_);
                if(!completed_.empty()) {
                    info=completed_.front().info;
                    rgba.swap(completed_.front().rgba);
                    if(completed_.front().rgba.capacity())spare_.push_back(std::move(completed_.front().rgba));
                    completed_.pop_front();
                    frames_taken_.fetch_add(1);
                    return true;
                }
            }
            if(failed_.load())fail();
            const uint64_t finished=frames_done_.load();
            if(finished>frames_taken_.load())continue;
            if(!wait||frames_taken_.load()>=frames_requested_)return false;
            frames_done_.wait(finished);
        }
    }
    unsigned scale() const override {return scale_;}
    std::string statistics() override {
        std::lock_guard lock(frame_mutex_);
        std::ostringstream o;
        o<<"live renderer: records="<<records_.load()<<" ring_full_waits="<<ring_full_waits_<<" frame_queue_waits="<<frame_waits_
         <<" frames="<<frames_done_.load()<<" | "<<backend_statistics_;
        return o.str();
    }

private:
    struct Completed { FrameInfo info; std::vector<uint32_t> rgba; };
    [[noreturn]] void fail() {
        std::lock_guard lock(frame_mutex_);
        throw std::runtime_error("GPU renderer thread failed: "+error_);
    }
    // Make room for n more words (producer side).
    void reserve(uint64_t n) {
        if(write_+n-tail_cache_<=ring_words)return;
        for(;;) {
            const uint64_t tail=tail_.load(std::memory_order_acquire);
            // A terminal tail is published after failed_. Check in that
            // order so we can never wait for a second change after failure.
            if(failed_.load())fail();
            tail_cache_=tail;
            if(write_+n-tail<=ring_words)return;
            // The renderer must see what is already complete before it can free space.
            {
                // Everything before the record still being written is complete.
                const uint64_t visible=open_tag_?open_head_:write_;
                if(visible>head_.load(std::memory_order_relaxed)){published_=visible;head_.store(visible,std::memory_order_release);}
            }
            wake();
            ++ring_full_waits_;
            tail_.wait(tail);
        }
    }
    void open(uint32_t tag,uint32_t words) {
        if(open_tag_==tag&&open_count_<run_limit) {
            if(write_+words-tail_cache_>ring_words)reserve(words);
            return;
        }
        close();
        reserve(1+words);
        open_head_=write_++;open_tag_=tag;open_count_=0;
    }
    void close() {
        if(!open_tag_)return;
        ring_[open_head_&ring_mask]=open_tag_|(open_count_<<8);
        open_tag_=0;
        commit();
    }
    // Completed records become visible to the renderer in batches: publishing
    // (an atomic store and, if the renderer sleeps, a wake-up system call) per
    // record cost the device thread measurable time with 16 million packets.
    void commit(bool force=false) {
        if(!force&&write_-published_<publish_words)return;
        if(failed_.load())fail();
        published_=write_;
        head_.store(write_,std::memory_order_release);
        wake();
    }
    // Dekker pair with pop(): head_ store, SC fence, sleeping_ load here; sleeping_ store, SC fence,
    // head_ load there. Without the fences both loads may see the old values (x86 store buffer): the
    // renderer sleeps on a head it never sees change and no notify comes (hang in take_frame/request_frame).
    void wake(){std::atomic_thread_fence(std::memory_order_seq_cst);if(sleeping_.load(std::memory_order_acquire))head_.notify_one();}

    // ------------------------------------------------------------ renderer thread
    bool pop(uint32_t& tag,std::vector<uint32_t>& words,std::span<const uint32_t>& record) {
        // The caller has finished processing the previous span. Only now can
        // the producer reuse its storage. Return space in batches, always
        // before waiting for more work (reserve() may be waiting for us).
        const uint64_t tail=read_;
        if(tail==visible_||tail-tail_.load(std::memory_order_relaxed)>=publish_words) {
            tail_.store(tail,std::memory_order_release);
            tail_.notify_one();
        }
        for(unsigned spin=0;tail==visible_;++spin) {
            uint64_t head=head_.load(std::memory_order_acquire);
            if(head!=tail){visible_=head;break;}
            if(stop_.load())return false;
            if(spin<200){std::this_thread::yield();continue;}
            sleeping_.store(true,std::memory_order_release);
            std::atomic_thread_fence(std::memory_order_seq_cst);   // see wake()
            head=head_.load(std::memory_order_acquire);
            if(head==tail)head_.wait(head);
            sleeping_.store(false,std::memory_order_release);
        }
        const uint32_t word=ring_[tail&ring_mask];
        const uint64_t count=word>>8;
        const uint64_t at=(tail+1)&ring_mask,first=std::min(count,ring_words-at);
        // Complete records are immutable until the next pop. Only a payload
        // straddling the ring boundary needs contiguous scratch storage.
        if(first==count)record={ring_.data()+at,size_t(count)};
        else {
            if(words.size()<count)words.resize(count);
            std::memcpy(words.data(),ring_.data()+at,first*4);
            std::memcpy(words.data()+first,ring_.data(),(count-first)*4);
            record={words.data(),size_t(count)};
        }
        tag=word&255;
        read_=tail+count+1;
        return true;
    }
    void run() {
        try {
            std::unique_ptr<GpuBackend> gpu;
            gdl::perf::name_thread("arcade_renderer");
            VoodooState state(nullptr);
            uint32_t dim_w=0,dim_h=0;
            bool cpu_copy_needed=false;
            uint64_t swaps=0,swaps_published=0;   // presenter_picture.h: scanouts that carry a newly swapped frame
            // After a rest (source A suppressed) the colour buffers still hold the frames from before it, and the one being
            // drawn misses what came earlier: nothing is published until the second swap, when a whole new frame is on
            // display, and then from the next scanout on (the one that sees the swap can have been latched before it).
            // A screen that does not swap is published after 15 scanouts (a quarter of a second) as it is.
            bool rested=false,catching_up=false,whole_next=false;
            uint64_t swaps_at_resume=0;unsigned scanouts_since_resume=0;
            auto sync_gpu=[&](bool force)->GpuBackend* {
                const bool suppress=!force&&!cpu_copy_needed&&picture::b_suppresses_a.load(std::memory_order_relaxed);
                if(suppress) {
                    state.set_backend(nullptr);
                    rested=true;
                    return nullptr;
                }
                if(rested){rested=false;catching_up=true;whole_next=false;swaps_at_resume=swaps;scanouts_since_resume=0;}
                if(!gpu) {
                    gpu=create_d3d12_backend(scale_,false,exact_);
                    if(dim_w&&dim_h)gpu->set_dimensions(dim_w,dim_h);
                }
                state.set_backend(gpu.get());
                return gpu.get();
            };
            // When scene_source does not suppress Source A, keep eager startup semantics identical to before.
            sync_gpu(false);
            started_.store(1);started_.notify_all();
            std::vector<uint32_t> scratch;
            std::span<const uint32_t> w;
            uint32_t tag=0,width=0,height=0;
            uint8_t clut[128]={};
            bool clut_valid=false;
            while(pop(tag,scratch,w)) {
                records_.store(++consumed_,std::memory_order_relaxed); // only this thread counts records
                if(tag!=tag_stop&&abandon_.load(std::memory_order_acquire))continue;
                GpuBackend* active=(tag==tag_stop)?gpu.get():sync_gpu(false);
                switch(tag) {
                case uint32_t(DumpTag::reset):state.reset();if(gpu)gpu->reset();break;
                case uint32_t(DumpTag::checkpoint):state.restore_checkpoint(w.data(),w.size());break;
                case uint32_t(DumpTag::init_enable):if(!w.empty())state.set_init_enable(w[0]);break;
                case uint32_t(DumpTag::reg):
                    for(size_t i=0;i+1<w.size();i+=2)state.write_register(w[i]>>8,w[i]&255,w[i+1]);
                    break;
                case uint32_t(DumpTag::vertex):state.vertex_packet(w.data(),w.size());break;
                case uint32_t(DumpTag::texture):
                    for(size_t i=1;i<w.size();++i)state.write_texture(w[0]+uint32_t(i-1)*4,w[i]);
                    break;
                case uint32_t(DumpTag::lfb):
                    for(size_t i=0;i+2<w.size();i+=3)state.write_lfb(w[i],w[i+1],w[i+2]);
                    break;
                case uint32_t(DumpTag::swap):if(!w.empty()){state.swap(w[0]);++swaps;}break;
                case uint32_t(DumpTag::layout):
                    if(w.size()<13)break;
                    state.set_layout(w.data(),w.size());
                    width=w[9];height=w[10];
                    if(w[0]) {
                        dim_w=std::max(w[0],width);dim_h=std::max(height,w[8]+1);
                        if(gpu)gpu->set_dimensions(dim_w,dim_h);   // also while source A is suppressed: an existing backend is not resized again when it resumes
                    }
                    break;
                case uint32_t(DumpTag::clut):
                    if(w.size()>=32){std::memcpy(clut,w.data(),128);clut_valid=true;publish_dac_tables(clut);}   // source B (scene_source.cpp)
                    break;
                case uint32_t(DumpTag::partial):
                    if(w.size()<3)break;
                    state.flush_lfb();
                    if(active)active->latch_scanout(state.front_buffer(),w[0],w[1],w[2]!=0,clut_valid?clut:nullptr,state.yorigin());
                    break;
                case tag_read_frame: {
                    if(w.size()<9)break;
                    state.flush_lfb();
                    Completed frame;
                    frame.info.cpu_copy=w[8]!=0;
                    frame.info.width=w[0];frame.info.height=w[1];
                    frame.info.sequence=uint64_t(w[2])|(uint64_t(w[3])<<32);
                    frame.info.bus_ticks=uint64_t(w[4])|(uint64_t(w[5])<<32);
                    frame.info.refresh_attoseconds=uint64_t(w[6])|(uint64_t(w[7])<<32);
                    if(frame.info.cpu_copy&&source_exchange().consumer_attached.load(std::memory_order_relaxed)) {
                        // A live consumer explicitly requested CPU readback (--video-out / capture): wake Source A GPU.
                        cpu_copy_needed=true;
                        active=sync_gpu(true);
                    } else if(frame.info.cpu_copy&&!picture::b_suppresses_a.load(std::memory_order_relaxed)) {
                        active=sync_gpu(true);
                    }
                    {
                        std::lock_guard lock(frame_mutex_);
                        if(!spare_.empty()){frame.rgba=std::move(spare_.back());spare_.pop_back();}
                    }
                    if(active&&catching_up) {
                        if(whole_next||++scanouts_since_resume>=15)catching_up=false;
                        else whole_next=swaps-swaps_at_resume>=2;
                    }
                    // Window path: hand the image to the presenter on the GPU (no wait).
                    if(active&&!catching_up&&source_exchange().consumer_attached.load(std::memory_order_relaxed))
                        active->publish_scanout(w[0],w[1],frame.info.sequence,frame.info.bus_ticks,frame.info.refresh_attoseconds);
                    if(swaps!=swaps_published){swaps_published=swaps;picture::note_a_content();}
                    if(frame.info.cpu_copy) {
                        if(active)active->read_scanout(w[0],w[1],frame.rgba);   // waits for the GPU on this thread only
                        else frame.rgba.assign(size_t(w[0])*scale_*w[1]*scale_,0xff000000u);   // width*scale by height*scale, as read_scanout returns and take_frame promises
                    } else frame.rgba.clear();
                    {
                        std::lock_guard lock(frame_mutex_);
                        completed_.push_back(std::move(frame));
                        backend_statistics_=active?active->statistics():"suppressed (scene_source active)";
                    }
                    frames_done_.fetch_add(1);
                    frames_done_.notify_all();
                    break;
                }
                case tag_stop:
                    if(gpu)gpu->finish();
                    {std::lock_guard lock(frame_mutex_);backend_statistics_=gpu?gpu->statistics():"suppressed (scene_source active)";}
                    return;
                default:break;   // frame markers, LFB reads, raw framebuffer words
                }
            }
        } catch(const std::exception& e) {
            {std::lock_guard lock(frame_mutex_);error_=e.what();}
            failed_.store(true);
            started_.store(2);started_.notify_all();
            // Wake a producer blocked on the ring or on a frame.
            frames_done_.fetch_add(uint64_t(1)<<40);frames_done_.notify_all();
            tail_.store(head_.load()+ring_words);tail_.notify_all();
        }
    }

    unsigned scale_;
    bool exact_;
    std::vector<uint32_t> ring_;
    // producer-only state
    uint64_t published_=0;
    static constexpr uint64_t publish_words=16384;
    uint64_t write_=0,tail_cache_=0,open_head_=0,frames_requested_=0,ring_full_waits_=0,frame_waits_=0;
    uint32_t open_tag_=0,open_count_=0,next_address_=0;
    // shared
    // Keep per-record consumer writes off the producer's publication line.
    alignas(64) std::atomic<uint64_t> head_{0};
    alignas(64) std::atomic<uint64_t> tail_{0},records_{0};
    uint64_t read_=0,visible_=0,consumed_=0; // renderer only
    alignas(64) std::atomic<uint64_t> frames_done_{0},frames_taken_{0};
    std::atomic<bool> failed_{false},stop_{false},sleeping_{false};
    std::atomic<bool> abandon_{false};   // shutting down: queued records are popped, not rendered
    std::atomic<int> started_{0};
    std::mutex frame_mutex_;
    std::deque<Completed> completed_;
    std::vector<std::vector<uint32_t>> spare_;
    std::string error_,backend_statistics_;
    std::thread thread_;
};
}
int primary_display_height(){return GetSystemMetrics(SM_CYSCREEN);}
bool LiveRenderer::presenter_attached(){return source_exchange().consumer_attached.load(std::memory_order_relaxed);}
std::unique_ptr<LiveRenderer> LiveRenderer::create(unsigned scale,bool exact) {
    return std::make_unique<Live>(scale,exact);
}
}
// Presenter: part of this translation unit until the root CMakeLists lists
// runtime/gpu/presenter.cpp (then define GDL_GPU_SEPARATE_UNITS).
#ifndef GDL_GPU_SEPARATE_UNITS
#include "presenter.cpp"
#endif
