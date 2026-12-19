#pragma once
#include <chrono>

namespace gdl {
// VSync with a frame rate below the display's: every picture stays a whole number of refreshes, the one whose rate is
// nearest to the cap (60 on 144 Hz: two refreshes, 72 a second); a timer beside VSync would beat against it. 30
// (Original) and uncapped present every refresh. Used by the presenter and by the menu's estimate.
inline unsigned vsync_refreshes_per_frame(double hz,unsigned cap) {
    if(!cap||cap==30||!(hz>1))return 1;
    const double n=hz/cap+0.5;
    return n<2?1u:n>=4?4u:unsigned(n);   // Present allows four at most
}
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
        // 30 (Original) is the arcade's own rate, two of its 60.3864734 Hz fields: an exact 30 drops a picture every 5 s.
        const auto period=std::chrono::nanoseconds(cap==30?33120000LL:1000000000LL/cap);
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
