#pragma once
#include <chrono>

namespace gdl {
// Host presentation only. This clock never advances the original simulation.
// Call begin_frame BEFORE rendering, so work and a blocking VSync present count
// toward the requested interval rather than being followed by another interval.
class PresentationClock {
public:
    using Clock=std::chrono::steady_clock;
    using TimePoint=Clock::time_point;

    Clock::duration delay(TimePoint now,unsigned cap) const noexcept {
        if(!cap||!scheduled_||cap!=cap_||now>=next_)return Clock::duration::zero();
        return next_-now;
    }
    bool due(TimePoint now,unsigned cap) const noexcept {
        return delay(now,cap)==Clock::duration::zero();
    }
    void begin_frame(TimePoint now,unsigned cap) noexcept {
        if(!cap){reset();return;}
        const auto period=std::chrono::nanoseconds(1000000000LL/cap);
        if(!scheduled_||cap!=cap_||now<next_||now-next_>=period)
            next_=now+period;
        else
            next_+=period;
        // Keep the existing phase through a small scheduler oversleep. A long
        // stall starts a new phase instead of queuing a burst of catch-up frames.
        cap_=cap;scheduled_=true;
    }
    void reset() noexcept {next_={};cap_=0;scheduled_=false;}
private:
    TimePoint next_{};
    unsigned cap_=0;
    bool scheduled_=false;
};
}
