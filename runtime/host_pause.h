#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace gdl {
// A UI request stops the entire guest at its next host-poll boundary. The
// returned wall duration is excluded from pacing, so resume never catches up
// elapsed menu time by running extra guest work.
class HostPause {
public:
    using Clock = std::chrono::steady_clock;
    void set_paused(bool value) {
        { std::lock_guard<std::mutex> lock(mutex_); paused_=value; }
        changed_.notify_all();
    }
    void request_stop() {
        { std::lock_guard<std::mutex> lock(mutex_); stopped_=true; }
        changed_.notify_all();
    }
    bool stopped() const { return stopped_.load(std::memory_order_acquire); }
    Clock::duration wait(const std::function<void(bool)> &audio_pause) {
        // The pacing loop polls repeatedly. Take the condition-variable lock
        // only on a pause request, then recheck under it to cover a rapid resume.
        if(!paused_.load(std::memory_order_acquire))return Clock::duration::zero();
        std::unique_lock<std::mutex> lock(mutex_);
        if(!paused_||stopped_)return Clock::duration::zero();
        const auto begin=Clock::now();
        lock.unlock();
        audio_pause(true);
        lock.lock();
        changed_.wait(lock,[this]{return !paused_||stopped_;});
        lock.unlock();
        audio_pause(false);
        return Clock::now()-begin;
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<bool> paused_{false},stopped_{false};
};
}
