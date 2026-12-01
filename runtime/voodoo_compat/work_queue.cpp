// SPDX-License-Identifier: BSD-3-Clause
#include "work_queue.h"
#include "../voodoo_setup_math.h"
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

unsigned default_threads() {
    const unsigned available = std::thread::hardware_concurrency();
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
        spin_ = std::thread::hardware_concurrency() >= 6;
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
        {
            std::lock_guard lock(state_);
            jobs_ = &jobs;
            next_.store(0, std::memory_order_relaxed);
            threads_ = threads;
            anisotropy_ = anisotropy;
            remaining_.store(threads - 1, std::memory_order_relaxed);
            error_ = nullptr;
            generation_.fetch_add(1, std::memory_order_release);
        }
        // Sleeping workers outside this selection need not contend for the
        // state mutex on every flush. Shutdown still wakes the entire pool.
        // A worker that is still in its short post-flush spin sees the new
        // generation without a kernel wake; notify on its condvar is then cheap.
        for (unsigned id = 1; id < threads; ++id)
            ready_[id - 1].notify_one();
        execute(0, jobs, anisotropy);
        // The jobs are usually all claimed by now; the last worker is typically
        // still finishing its final unit. A brief spin avoids a sleep/wake cycle.
        if (spin_)
            for (unsigned i = 0; i < main_spin && remaining_.load(std::memory_order_acquire) != 0; ++i)
                cpu_relax();
        std::exception_ptr error;
        {
            std::unique_lock lock(state_);
            complete_.wait(lock, [this] { return remaining_.load(std::memory_order_acquire) == 0; });
            jobs_ = nullptr;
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
    void execute(unsigned id, const std::vector<Job> &jobs, unsigned anisotropy) noexcept {
        try {
            setup_math::ScopedDeviceEnvironment environment;
            RenderContext context(anisotropy, true);
            for (;;) {
                const size_t index = next_.fetch_add(1, std::memory_order_relaxed);
                if (index >= jobs.size()) break;
                try { jobs[index].callback(jobs[index].parameter, int(id)); }
                catch (...) { remember_error(); }
            }
        } catch (...) { remember_error(); }
    }
    void worker(unsigned id) noexcept {
        uint64_t seen = 0;
        for (;;) {
            // Flushes arrive in bursts (one per draw/state change): spin briefly for the next one
            // before paying for a condition-variable sleep and wake.
            if (spin_)
                for (unsigned i = 0; i < worker_spin && generation_.load(std::memory_order_acquire) == seen &&
                                     !stopping_.load(std::memory_order_relaxed); ++i)
                    cpu_relax();
            std::unique_lock lock(state_);
            ready_[id - 1].wait(lock, [this, &seen] {
                return stopping_.load(std::memory_order_relaxed) || generation_.load(std::memory_order_relaxed) != seen;
            });
            if (stopping_.load(std::memory_order_relaxed)) return;
            seen = generation_.load(std::memory_order_relaxed);
            if (id >= threads_) continue;
            const auto *jobs = jobs_;
            const unsigned anisotropy = anisotropy_;
            lock.unlock();
            execute(id, *jobs, anisotropy);
            // Only the last finisher touches the mutex (to avoid a lost wakeup of the dispatcher).
            if (remaining_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard notify(state_);
                complete_.notify_one();
            }
        }
    }
    std::mutex dispatch_, state_;
    std::array<std::condition_variable, max_threads - 1> ready_;
    std::condition_variable complete_;
    std::vector<std::thread> workers_;
    const std::vector<Job> *jobs_ = nullptr;
    // The job cursor is hammered by every participating thread: keep it, and the
    // completion counter, off the cache lines of the mutexes and condition variables.
    alignas(64) std::atomic<size_t> next_{0};
    alignas(64) std::atomic<unsigned> remaining_{0};
    alignas(64) std::atomic<uint64_t> generation_{0};
    unsigned threads_ = 1, anisotropy_ = 1;
    std::exception_ptr error_;
    std::atomic<bool> stopping_{false};
    bool spin_ = false;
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
