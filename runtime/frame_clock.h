#pragma once
#include <cstdint>
namespace gdl {
// An exact fixed-tick scheduler. The period must come from measured reference
// evidence. Changing display refresh/render_cap must never change this value.
class FrameClock {
public:
 explicit FrameClock(std::uint64_t period_attoseconds);
 void advance_wall_ns(std::uint64_t elapsed_ns);
 std::uint64_t take_logic_ticks(std::uint64_t maximum);
 std::uint64_t pending_ticks() const noexcept { return pending_; }
 std::uint64_t completed_ticks() const noexcept { return completed_; }
 std::uint64_t period_attoseconds() const noexcept { return period_; }
 // If logic is behind, show its latest state; never extrapolate into the future.
 double interpolation_alpha() const noexcept;
 void set_paused(bool paused) noexcept { paused_=paused; }
 bool paused() const noexcept { return paused_; }
 void reset() noexcept;
private:
 std::uint64_t period_, phase_=0, pending_=0, completed_=0;
 bool paused_=false;
};
}
