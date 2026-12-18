// SPDX-License-Identifier: BSD-3-Clause
#include "work_queue.h"
#include "../voodoo_setup_math.h"
#include "../perf_hub.h"
#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdlib>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <sched.h>
#endif

namespace gdl::graphics::raster_work {
namespace {
struct Job { void *(*callback)(void *, int); void *parameter; };
thread_local Queue **allocation_destination = nullptr;

unsigned environment_number(const char *name, unsigned fallback, unsigned maximum) {
    const char *text = std::getenv(name);
    if (!text || !*text) return fallback;
    unsigned value = 0;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9' || value > (maximum - unsigned(*p - '0')) / 10)
            throw std::runtime_error(std::string("Invalid ") + name);
        value = value * 10 + unsigned(*p - '0');
        if (value > maximum) throw std::runtime_error(std::string("Invalid ") + name);
    }
    return value;
}

unsigned available_cpus() {
#if defined(__linux__)
    // hardware_concurrency can report the host count inside a restricted
    // launcher or cpuset. Spinning there can starve the simulation itself.
    cpu_set_t allowed;
    if (sched_getaffinity(0, sizeof allowed, &allowed) == 0) {
        const int n = CPU_COUNT(&allowed);
        if (n > 0) return unsigned(n);
    }
#endif
    return std::thread::hardware_concurrency();
}
unsigned default_threads() {
    const unsigned available = available_cpus();
    const unsigned automatic = std::max(1u, std::min(available ? available : 1u, 4u));
    const unsigned selected = environment_number("GDL_RASTER_THREADS", 0, max_threads);
    return selected ? selected : automatic;
}

class RenderContext {
public:
    RenderContext(unsigned anisotropy, bool parallel) noexcept
        : saved_anisotropy_(active_anisotropy), saved_parallel_(active_parallel) {
        active_anisotropy = anisotropy;
        active_parallel = parallel;
    }
    ~RenderContext() {
        active_anisotropy = saved_anisotropy_;
        active_parallel = saved_parallel_;
    }
private:
    unsigned saved_anisotropy_;
    bool saved_parallel_;
};

// One bounded pool per process. Work starts only inside wait(), never while the
// device is reading/writing shared texture, framebuffer, FIFO or register state.
// The original polygon manager orders overlapping scanline buckets itself.
class Executor {
public:
    Executor() {
        // Spinning is only useful when the spinning threads have cores of their own.
        spin_ = available_cpus() >= 6;
        // GDL_RASTER_WORKER_SPIN: pause iterations a worker waits for the next flush before sleeping.
        worker_spin_ = environment_number("GDL_RASTER_WORKER_SPIN", worker_spin, 10000000);
        try {
            for (unsigned id = 1; id < max_threads; ++id)
                workers_.emplace_back([this, id] { worker(id); });
        } catch (...) {
            { std::lock_guard lock(state_); stopping_.store(true, std::memory_order_relaxed); }
            for (auto &ready : ready_) ready.notify_all();
            for (auto &thread : workers_) if (thread.joinable()) thread.join();
            throw;
        }
    }
    ~Executor() {
        { std::lock_guard lock(state_); stopping_.store(true, std::memory_order_relaxed); }
        for (auto &ready : ready_) ready.notify_all();
        for (auto &thread : workers_) thread.join();
    }

    void run(const std::vector<Job> &jobs, unsigned threads, unsigned anisotropy) {
        // Different raster instances may flush concurrently. A process has one
        // bounded worker pool; serialize dispatches without changing job order.
        std::lock_guard dispatch(dispatch_);
        if (jobs.size() > std::numeric_limits<uint32_t>::max())
            throw std::overflow_error("Raster work list overflow");
        const uint32_t count = uint32_t(jobs.size());
        uint32_t generation;
        unsigned sleepers = 0;
        {
            std::lock_guard lock(state_);
            jobs_ = &jobs;
            count_ = count;
            threads_ = threads;
            anisotropy_ = anisotropy;
            // Completion counts jobs not yet reported, not threads: a worker that wakes after
            // the others have drained the list has nothing to report, so the dispatcher never waits
            // for a sleeping worker's kernel wake-up (measured on Linux/WSL 2: ~20 % of the main
            // thread's time sat in this wait). The cursor carries the generation in its high half,
            // so a late worker can only claim jobs of the flush it was woken for, while it is live.
            pending_.store(count, std::memory_order_relaxed);
            error_ = nullptr;
            generation = uint32_t(generation_.fetch_add(1, std::memory_order_release) + 1);
            cursor_.store(uint64_t(generation) << 32, std::memory_order_release);
            // Only a worker blocked in its condition variable needs a wake (a futex syscall on the
            // dispatcher); one still spinning or running sees the new generation under this mutex.
            for (unsigned id = 1; id < threads; ++id)
                if (sleeping_[id - 1]) sleepers |= 1u << id;
        }
        // Sleeping workers outside this selection need not contend for the
        // state mutex on every flush. Shutdown still wakes the entire pool.
        for (unsigned id = 1; id < threads; ++id)
            if (sleepers & (1u << id)) ready_[id - 1].notify_one();
        execute(0, jobs, count, generation, anisotropy);
        // The jobs are usually all claimed by now; a worker is typically
        // still finishing its final unit. A brief spin avoids a sleep/wake cycle.
        if (spin_)
            for (unsigned i = 0; i < main_spin && pending_.load(std::memory_order_acquire) != 0; ++i)
                cpu_relax();
        std::exception_ptr error;
        {
            std::unique_lock lock(state_);
            complete_.wait(lock, [this] { return pending_.load(std::memory_order_acquire) == 0; });
            jobs_ = nullptr;
            count_ = 0;
            error = error_;
        }
        if (error) std::rethrow_exception(error);
    }

private:
    static constexpr unsigned main_spin = 1000, worker_spin = 400;
    static void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
        __builtin_ia32_pause();
#else
        std::this_thread::yield();
#endif
    }
    void remember_error() noexcept {
        std::lock_guard lock(state_);
        if (!error_) error_ = std::current_exception();
    }
    // Claim the next job of `generation`; false once that flush has no unclaimed job left.
    bool claim(uint32_t generation, uint32_t count, uint32_t &index) noexcept {
        uint64_t cursor = cursor_.load(std::memory_order_relaxed);
        do {
            if (uint32_t(cursor >> 32) != generation || uint32_t(cursor) >= count) return false;
        } while (!cursor_.compare_exchange_weak(cursor, cursor + 1, std::memory_order_relaxed));
        index = uint32_t(cursor);
        return true;
    }
    void execute(unsigned id, const std::vector<Job> &jobs, uint32_t count, uint32_t generation,
                 unsigned anisotropy) noexcept {
        uint32_t index;
        try {
            // Set up before claiming: a claimed job must always be finished and counted.
            setup_math::ScopedDeviceEnvironment environment;
            RenderContext context(anisotropy, true);
            if (!claim(generation, count, index)) return;
            uint32_t finished = 0;
            do {
                try { jobs[index].callback(jobs[index].parameter, int(id)); }
                catch (...) { remember_error(); }
                ++finished;
            } while (claim(generation, count, index));
            // Publish once per participant. No thread consumes partial progress, and
            // our first claim keeps this generation alive through the final callback.
            if (pending_.fetch_sub(finished, std::memory_order_acq_rel) == finished && id != 0) {
                std::lock_guard notify(state_);
                complete_.notify_one();
            }
        } catch (...) {
            remember_error();
            // Per-thread setup failed before this thread's first claim. Retire the jobs nobody has claimed, unrun,
            // so run() cannot wait for ever when every participant fails the same way; run() rethrows the error.
            uint32_t dropped = 0;
            while (claim(generation, count, index)) ++dropped;
            if (dropped && pending_.fetch_sub(dropped, std::memory_order_acq_rel) == dropped && id != 0) {
                std::lock_guard notify(state_);
                complete_.notify_one();
            }
        }
    }
    void worker(unsigned id) noexcept {
        gdl::perf::name_thread("raster_workers");
        uint64_t seen = 0;
        for (;;) {
            // Flushes arrive in bursts (one per draw/state change): spin briefly for the next one
            // before paying for a condition-variable sleep and wake.
            if (spin_)
                for (unsigned i = 0; i < worker_spin_ && generation_.load(std::memory_order_acquire) == seen &&
                                     !stopping_.load(std::memory_order_relaxed); ++i)
                    cpu_relax();
            std::unique_lock lock(state_);
            while (!stopping_.load(std::memory_order_relaxed) && generation_.load(std::memory_order_relaxed) == seen) {
                sleeping_[id - 1] = true;
                ready_[id - 1].wait(lock);
                sleeping_[id - 1] = false;
            }
            if (stopping_.load(std::memory_order_relaxed)) return;
            seen = generation_.load(std::memory_order_relaxed);
            // A late wake can find the flush already finished (jobs_ cleared) or a newer one live;
            // claim() only ever hands out jobs of the generation read here, while it is current.
            if (id >= threads_ || !jobs_) continue;
            const auto *jobs = jobs_;
            const uint32_t count = count_, generation = uint32_t(seen);
            const unsigned anisotropy = anisotropy_;
            lock.unlock();
            execute(id, *jobs, count, generation, anisotropy);
        }
    }
    std::mutex dispatch_, state_;
    std::array<std::condition_variable, max_threads - 1> ready_;
    std::array<bool, max_threads - 1> sleeping_{}; // guarded by state_
    std::condition_variable complete_;
    std::vector<std::thread> workers_;
    const std::vector<Job> *jobs_ = nullptr;
    // The job cursor is hammered by every participating thread: keep it, and the
    // completion counter, off the cache lines of the mutexes and condition variables.
    alignas(64) std::atomic<uint64_t> cursor_{0}; // generation << 32 | next job index
    alignas(64) std::atomic<uint32_t> pending_{0}; // jobs not yet finished in the live flush
    alignas(64) std::atomic<uint64_t> generation_{0};
    uint32_t count_ = 0;
    unsigned threads_ = 1, anisotropy_ = 1;
    std::exception_ptr error_;
    std::atomic<bool> stopping_{false};
    bool spin_ = false;
    unsigned worker_spin_ = worker_spin;
};

std::shared_ptr<Executor> acquire_executor() {
    // Capture the pool while the queue is constructed, never during wait().
    // A namespace-global device can outlive this function-static registry at
    // process exit. Its queue retains the pool until its final flush/destruction.
    static const auto pool = std::make_shared<Executor>();
    return pool;
}
} // namespace

struct Queue {
    std::shared_ptr<Executor> executor;
    std::vector<Job> jobs;
    Diagnostics stats;
    unsigned minimum_units = 8;
    bool parallel_allowed = true;
    bool current_draw_allowed = true;
    Queue() {
        stats.threads = default_threads();
        minimum_units = std::max(1u, environment_number("GDL_RASTER_MIN_UNITS", 8, 65536));
        jobs.reserve(1024);
        executor = acquire_executor();
    }
};

BindQueue::BindQueue(Queue **destination) noexcept : previous_(allocation_destination) {
    allocation_destination = destination;
}
BindQueue::~BindQueue() { allocation_destination = previous_; }

Queue *create() {
    auto *queue = new Queue;
    if (allocation_destination) *allocation_destination = queue;
    return queue;
}
void destroy(Queue *queue) { if (queue) { wait(queue); delete queue; } }

void enqueue(Queue *queue, void *(*callback)(void *, int), unsigned count,
             void *base, size_t stride) {
    if (!queue || !callback || (!base && count))
        throw std::invalid_argument("Invalid raster work item");
    if (count > (std::numeric_limits<size_t>::max() - queue->jobs.size()))
        throw std::overflow_error("Raster work list overflow");
    const size_t required = queue->jobs.size() + count;
    if (required > queue->jobs.capacity())
        queue->jobs.reserve(std::max(required, queue->jobs.capacity() * 2));
    auto *address = static_cast<unsigned char *>(base);
    for (unsigned i = 0; i < count; ++i)
        queue->jobs.push_back({callback, address + size_t(i) * stride});
    queue->stats.queued_units += count;
}

void wait(Queue *queue) {
    if (!queue || queue->jobs.empty()) return;
    const bool parallel = queue->parallel_allowed && queue->stats.threads > 1 &&
                          queue->jobs.size() >= queue->minimum_units;
    try {
        if (parallel) {
            ++queue->stats.parallel_flushes;
            queue->executor->run(queue->jobs, queue->stats.threads, queue->stats.anisotropy);
        } else {
            ++queue->stats.serial_flushes;
            if (!queue->parallel_allowed) ++queue->stats.unsafe_serial_flushes;
            setup_math::ScopedDeviceEnvironment environment;
            RenderContext context(queue->stats.anisotropy, false);
            for (const auto &job : queue->jobs) job.callback(job.parameter, 0);
        }
    } catch (...) {
        // All parallel callbacks are joined before propagation. A later owner
        // teardown must not enqueue the same completed host jobs a second time.
        queue->jobs.clear();
        queue->parallel_allowed = queue->current_draw_allowed;
        throw;
    }
    queue->jobs.clear();
    queue->parallel_allowed = queue->current_draw_allowed;
}
void set_draw_safety(Queue *queue, bool safe) noexcept {
    if (!queue) return;
    queue->current_draw_allowed = safe;
    queue->parallel_allowed = queue->jobs.empty() ? safe : queue->parallel_allowed && safe;
}
void set_options(Queue *queue, unsigned threads, unsigned anisotropy) {
    if (!queue || threads > max_threads ||
        (anisotropy != 1 && anisotropy != 2 && anisotropy != 4 && anisotropy != 8 && anisotropy != 16))
        throw std::invalid_argument("Invalid raster execution/filtering options");
    if (!queue->jobs.empty()) throw std::logic_error("Raster options changed before draining work");
    queue->stats.threads = threads ? threads : default_threads();
    queue->stats.anisotropy = anisotropy;
}
Diagnostics diagnostics(const Queue *queue) noexcept { return queue ? queue->stats : Diagnostics{}; }
} // namespace gdl::graphics::raster_work
