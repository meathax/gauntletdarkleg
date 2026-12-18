// SPDX-License-Identifier: BSD-3-Clause
// Host-only execution of the pinned polygon manager's dependency-ordered jobs.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace gdl::graphics::raster_work {
inline constexpr unsigned max_threads = 8;
struct Queue;
struct Diagnostics {
    uint64_t queued_units = 0;
    uint64_t serial_flushes = 0;
    uint64_t parallel_flushes = 0;
    uint64_t unsafe_serial_flushes = 0;
    unsigned threads = 1;
    unsigned anisotropy = 1;
};

// Queue ownership is bound only while poly_manager constructs its work queue.
class BindQueue {
public:
    explicit BindQueue(Queue **destination) noexcept;
    ~BindQueue();
    BindQueue(const BindQueue&) = delete;
    BindQueue& operator=(const BindQueue&) = delete;
private:
    Queue **previous_;
};

// A queue owns a share of the process worker pool for its entire lifetime,
// including final pending-work flushes from namespace-global device teardown.
// The eight-thread limit bounds concurrency, not retained polygon/job memory:
// producer pools and the job list grow until an existing device-state barrier.
// No automatic early flush or architectural GPU limit is introduced here.
Queue *create();
void destroy(Queue *);
void enqueue(Queue *, void *(*callback)(void *, int), unsigned count,
             void *base, size_t stride);
void wait(Queue *);
void set_draw_safety(Queue *, bool parallel_safe) noexcept;
void set_options(Queue *, unsigned threads, unsigned anisotropy);
Diagnostics diagnostics(const Queue *) noexcept;

// Installed once per flush on each participating thread. The default renderer
// keeps the original one-sample texture path without atomics in its pixel loop.
inline thread_local unsigned active_anisotropy = 1;
inline thread_local bool active_parallel = false;
inline void record_scanline(uint32_t &counter) noexcept {
    if (active_parallel)
#if defined(__cpp_lib_atomic_ref)
        std::atomic_ref<uint32_t>(counter).fetch_add(1, std::memory_order_relaxed);
#else
        // Standard libraries without std::atomic_ref (older Apple libc++): the same relaxed atomic add.
        __atomic_fetch_add(&counter, uint32_t(1), __ATOMIC_RELAXED);
#endif
    else
        ++counter;
}
} // namespace gdl::graphics::raster_work
