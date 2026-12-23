// Where the program's parts hand their costs to the F8 diagnostic overlay (runtime/ui/perf_overlay.h,
// docs/perf_overlay.md). Header only and free of <windows.h>, so every target that compiles a producer (the scene
// renderer is built into several tools) needs no new source file. While the overlay is off every producer does one
// relaxed atomic load and nothing else; no timestamp is recorded on the GPU.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>
#if defined(_WIN32)
extern "C" __declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);
#elif defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace gdl::perf {

inline std::atomic<bool> g_enabled{false};
inline bool on() { return g_enabled.load(std::memory_order_relaxed); }
inline double now_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- threads: a name per operating system thread id; the overlay's sampler reads the processor time of every thread of
// the process and groups equal names. Called once at the start of each thread, overlay on or off.
struct ThreadName { unsigned long id; const char* name; bool missed = false; };
inline std::mutex g_thread_mutex;
inline std::vector<ThreadName> g_thread_names;
inline unsigned long thread_id() {
#if defined(_WIN32)
    return GetCurrentThreadId();
#elif defined(__linux__)
    return static_cast<unsigned long>(syscall(SYS_gettid));
#else
    return 0;
#endif
}
inline void name_thread(const char* name) noexcept {     // name: a literal
    try {
        const unsigned long id = thread_id();
        std::lock_guard lock(g_thread_mutex);
        for (ThreadName& t : g_thread_names) if (t.id == id) { t.name = name; t.missed = false; return; }    // the system reuses ids
        g_thread_names.push_back({id, name});
    } catch (...) {}
}

// ---- costs. A key is a literal; "parent/part" is a part of the row "parent" and is not added to the totals again.
struct Item { const char* key; double ms; };
struct Row {
    const char* key = nullptr;
    double gpu_sum = 0, gpu_peak = 0, cpu_sum = 0, cpu_peak = 0;   // of the window; peak: most expensive single frame
    double gpu_mean = 0, gpu_last = 0;                             // running mean and last frame (hitch attribution)
    double cpu_frame = 0;                                          // of the frame being made
};
struct Hitch {
    double at = 0, ms = 0, part_ms = 0;
    const char* key = nullptr;      // the part that stood out, or null: nothing measured here explains it
    bool gpu = false;
};
struct Counters {       // of the newest scene frame
    std::atomic<uint32_t> objects{0}, draws{0}, triangles{0}, particles{0}, lights{0}, textures{0}, rt_instances{0}, width{0}, height{0}, out_width{0}, out_height{0};
};
inline Counters g_counters;

struct Window {
    std::vector<Row> rows;
    double seconds = 0;
    uint32_t presents = 0;
    double longest_ms = 0;
    Hitch hitch;                    // the newest one, at == 0: none since the overlay was switched on
    uint32_t hitches = 0;           // since the overlay was switched on
};

class Hub {
public:
    static constexpr size_t kHistory = 240;
    // One finished frame of a GPU command list: parts may repeat a key (they are added up before the peak is taken).
    void gpu(const Item* items, size_t count) {
        std::lock_guard lock(mutex_);
        for (Row& r : rows_) r.gpu_last = touched(r.key, items, count) ? 0 : r.gpu_last;
        for (size_t i = 0; i < count; ++i) { Row& r = row(items[i].key); r.gpu_sum += items[i].ms; r.gpu_last += items[i].ms; }
        for (Row& r : rows_) if (touched(r.key, items, count)) {
            r.gpu_peak = std::max(r.gpu_peak, r.gpu_last);
            r.gpu_mean = r.gpu_mean <= 0 ? r.gpu_last : r.gpu_mean + 0.05 * (r.gpu_last - r.gpu_mean);
        }
    }
    // Host time of a part, added up per presented frame for the peak.
    void cpu(const char* key, double ms) {
        std::lock_guard lock(mutex_);
        Row& r = row(key);
        r.cpu_sum += ms;
        r.cpu_frame += ms;
    }
    // A frame was handed to the display (presenter thread).
    void present(double now) {
        std::lock_guard lock(mutex_);
        Item top{};
        for (Row& r : rows_) {
            r.cpu_peak = std::max(r.cpu_peak, r.cpu_frame);
            if (r.cpu_frame > top.ms && !std::strchr(r.key, '/')) top = {r.key, r.cpu_frame};
            r.cpu_frame = 0;
        }
        ++presents_;
        if (last_present_ > 0) {
            const double ms = (now - last_present_) * 1000.0;
            history_[history_next_++ % kHistory] = static_cast<float>(ms);
            longest_ = std::max(longest_, ms);
            if (typical_ > 0 && ms > 25.0 && ms > 2.2 * typical_) {
                ++hitches_;
                hitch_ = {now, ms, 0, nullptr, false};
                if (top.key && top.ms > 0.4 * ms && std::strcmp(top.key, "wait_gpu") != 0) { hitch_.key = top.key; hitch_.part_ms = top.ms; }
                else {
                    const Row* worst = nullptr; double excess = 0.25 * ms;
                    for (const Row& r : rows_) if (!std::strchr(r.key, '/') && r.gpu_last - r.gpu_mean > excess) { excess = r.gpu_last - r.gpu_mean; worst = &r; }
                    if (worst) { hitch_.key = worst->key; hitch_.part_ms = worst->gpu_last; hitch_.gpu = true; }
                }
            }
            if (typical_ <= 0) typical_ = ms;
            else if (ms < 3.0 * typical_) typical_ += 0.05 * (ms - typical_);
            else typical_ *= 1.02;          // a lasting slow-down becomes the normal pace after a while
        }
        last_present_ = now;
    }
    // The costs since the last call; starts the next window.
    Window take() {
        std::lock_guard lock(mutex_);
        const double now = now_seconds();
        Window w;
        w.rows = rows_; w.seconds = now - window_start_; w.presents = presents_; w.longest_ms = longest_;
        w.hitch = hitch_; w.hitches = hitches_;
        for (Row& r : rows_) r.gpu_sum = r.gpu_peak = r.cpu_sum = r.cpu_peak = 0;
        presents_ = 0; longest_ = 0; window_start_ = now;
        return w;
    }
    size_t history(float (&out)[kHistory]) const {      // oldest first
        std::lock_guard lock(mutex_);
        const size_t n = std::min<size_t>(history_next_, kHistory);
        for (size_t i = 0; i < n; ++i) out[i] = history_[(history_next_ - n + i) % kHistory];
        return n;
    }
    void enable(bool value) {
        {
            std::lock_guard lock(mutex_);
            rows_.clear(); presents_ = 0; longest_ = 0; last_present_ = 0; typical_ = 0; history_next_ = 0; hitches_ = 0;
            hitch_ = {}; window_start_ = now_seconds();
        }
        g_enabled.store(value, std::memory_order_relaxed);
    }
private:
    static bool touched(const char* key, const Item* items, size_t count) {
        for (size_t i = 0; i < count; ++i) if (items[i].key == key || !std::strcmp(items[i].key, key)) return true;
        return false;
    }
    Row& row(const char* key) {
        for (Row& r : rows_) if (r.key == key || !std::strcmp(r.key, key)) return r;
        rows_.emplace_back().key = key;
        return rows_.back();
    }
    mutable std::mutex mutex_;
    std::vector<Row> rows_;
    float history_[kHistory] = {};
    size_t history_next_ = 0;
    uint32_t presents_ = 0, hitches_ = 0;
    double window_start_ = 0, last_present_ = 0, typical_ = 0, longest_ = 0;
    Hitch hitch_;
};
inline Hub& hub() { static Hub h; return h; }

// Host time of a scope, under `key`.
struct CpuZone {
    explicit CpuZone(const char* key) : key_(on() ? key : nullptr), start_(key_ ? now_seconds() : 0) {}
    ~CpuZone() { if (key_) hub().cpu(key_, (now_seconds() - start_) * 1000.0); }
    CpuZone(const CpuZone&) = delete;
    CpuZone& operator=(const CpuZone&) = delete;
private:
    const char* key_;
    double start_;
};

}  // namespace gdl::perf
