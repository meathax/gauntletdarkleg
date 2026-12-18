#pragma once
#include "../perf_hub.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <system_error>
#include <thread>

#ifdef _WIN32
extern "C" {
__declspec(dllimport) void* __stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall GetThreadPriority(void* thread);
__declspec(dllimport) int __stdcall SetThreadPriority(void* thread,int priority);
}
#endif

namespace gdl::hero {
// A renderer owns one team. Only independent, nonthrowing operations run
// here: per-vertex loops, or whole heroes that each own their state. Pose
// gathering, triangle reductions and GPU commands all stay serial. Items
// are claimed dynamically and the caller participates, including if no
// helper starts, so a helper that wakes late finds the work already done.
//
// An item may itself split a per-vertex loop. That inner job is posted
// beside the outer one and drained by threads that have run out of outer
// items, so four heroes share the team without ever waiting on each other.
class VertexWorkers {
    static constexpr size_t block = 4096;
    static constexpr int unknown_priority = 0x7fffffff; // THREAD_PRIORITY_ERROR_RETURN
    struct Job {
        size_t count;
        const void* data;
        void (*range)(const void*,size_t,size_t);
        size_t grain = block;
        int priority = unknown_priority;
        std::atomic<size_t> next{0};
        unsigned readers = 0; // guarded by the mutex

        bool open() const { return next.load(std::memory_order_relaxed)<count; }
        void drain() {
            for (;;) {
                const size_t i = next.fetch_add(grain,std::memory_order_relaxed);
                if (i >= count) break;
                range(data,i,std::min(count,i+grain));
            }
        }
    };
    std::array<std::thread,3> helpers;
    std::mutex mutex;
    std::condition_variable changed;
    std::array<Job*,4> active{};
    bool stopping = false, started = false;

    Job* open_job() const {
        for (auto* job:active) if (job && job->open()) return job;
        return nullptr;
    }
    // Drain another open job with the mutex released. Called with it held.
    // A helper (priority non-null) adopts the submitting thread's priority,
    // so the scheduler treats the shared work alike on hybrid CPUs.
    void help(std::unique_lock<std::mutex>& lock,Job* job,int* priority) {
        ++job->readers;
        lock.unlock();
#ifdef _WIN32
        if (priority && job->priority != unknown_priority && job->priority != *priority &&
            SetThreadPriority(GetCurrentThread(),job->priority))
            *priority = job->priority;
#else
        (void)priority;
#endif
        job->drain();
        lock.lock();
        if (!--job->readers) changed.notify_all();
    }
    void worker() {
        gdl::perf::name_thread("hero_animation");
        nested() = true; // A helper's own inner loops never take further items.
        int priority = unknown_priority;
        std::unique_lock lock(mutex);
        for (;;) {
            Job* job = nullptr;
            changed.wait(lock,[&]{return stopping || (job = open_job());});
            if (stopping) return;
            help(lock,job,&priority);
        }
    }
    void start() {
        started = true;
        const unsigned cores = std::thread::hardware_concurrency();
        // Leave CPU headroom for simulation, audio and scene preparation.
        const unsigned n = cores > 4 ? std::min(3u,(cores-4)/2) : 0;
        for (unsigned i=0; i<n; ++i) {
            try { helpers[i] = std::thread([this]{worker();}); }
            catch (const std::system_error&) { break; }
        }
    }
    static bool& nested() { static thread_local bool flag = false; return flag; }
public:
    ~VertexWorkers() {
        { std::lock_guard lock(mutex); stopping = true; }
        changed.notify_all();
        for (auto& t:helpers) if (t.joinable()) t.join();
    }
    // The render thread calls this synchronously. An item of a running job
    // may call it again for an inner per-vertex loop.
    template<class Op>
    void run(size_t count,const Op& op,size_t grain=block) {
        if (!started && !nested()) start();
        if (!helpers[0].joinable() || count<=grain) { op(0,count); return; }
        Job job{count,&op,[](const void* data,size_t first,size_t end){
            (*static_cast<const Op*>(data))(first,end);
        },grain};
#ifdef _WIN32
        job.priority = GetThreadPriority(GetCurrentThread());
#endif
        size_t slot = active.size();
        {
            std::lock_guard lock(mutex);
            for (size_t i=0; i<active.size(); ++i) if (!active[i]) { slot = i; break; }
            if (slot<active.size()) active[slot] = &job;
        }
        if (slot==active.size()) { op(0,count); return; }
        changed.notify_all();
        const bool outer = !nested();
        nested() = true;
        job.drain();
        // A late wake cannot acquire the stack job past this point. Wait
        // only for threads already using it, never for an unscheduled one.
        std::unique_lock lock(mutex);
        active[slot] = nullptr;
        while (job.readers) {
            // The first caller helps with inner loops of the remaining items.
            Job* other = outer ? open_job() : nullptr;
            if (other) help(lock,other,nullptr);
            else changed.wait(lock);
        }
        lock.unlock();
        nested() = !outer;
    }
    // Independent items claimed one at a time, in index order: put the
    // most expensive first. Each item runs on one thread and may split its
    // own per-vertex loops through this team.
    template<class Op>
    void for_each(size_t count,const Op& op) {
        run(count,[&](size_t first,size_t end){for (size_t i=first; i<end; ++i) op(i);},1);
    }
};

template<class Op>
inline void for_vertices(VertexWorkers* workers,size_t count,const Op& op) {
    auto range = [&](size_t first,size_t end){
        for (size_t i=first; i<end; ++i) op(i);
    };
    if (workers && count>=32768) workers->run(count,range);
    else range(0,count);
}
// The same for a loop whose items cost far more than skinning one vertex.
template<class Op>
inline void for_stitches(VertexWorkers* workers,size_t count,const Op& op) {
    auto range = [&](size_t first,size_t end){
        for (size_t i=first; i<end; ++i) op(i);
    };
    if (workers && count>=2048) workers->run(count,range,512);
    else range(0,count);
}
// Independent groups of vertices (strands, panels, contact batches), `grain` at a time.
template<class Op>
inline void for_groups(VertexWorkers* workers,size_t count,size_t grain,const Op& op) {
    auto range = [&](size_t first,size_t end){
        for (size_t i=first; i<end; ++i) op(i);
    };
    if (workers && count>grain) workers->run(count,range,grain);
    else range(0,count);
}
// Independent vertices in blocks: op(first,end). `first` is a multiple of four.
template<class Op>
inline void for_vertex_blocks(VertexWorkers* workers,size_t count,const Op& op) {
    if (workers && count>=32768) workers->run(count,op);
    else op(0,count);
}
} // namespace gdl::hero
