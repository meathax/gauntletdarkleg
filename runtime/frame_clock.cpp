#include "frame_clock.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
namespace gdl {
FrameClock::FrameClock(std::uint64_t period_attoseconds):period_(period_attoseconds){
 if(period_<1000000000ULL || period_>1000000000000000000ULL)
  throw std::invalid_argument("logic period must be measured and between 1 ns and 1 second");
}
void FrameClock::advance_wall_ns(std::uint64_t elapsed_ns){
 if(paused_ || !elapsed_ns)return;
 // Divide elapsed_ns * 10^9 by the tick period without a 128-bit extension.
 // Quotient/remainder doubling takes exactly 64 steps, even after a long stall.
 // The remainder is <10^18, so doubling it cannot overflow uint64_t.
 constexpr auto max=std::numeric_limits<std::uint64_t>::max();
 std::uint64_t q=0,r=0;
 for(int bit=63;bit>=0;--bit){
  if(q>max/2)throw std::overflow_error("logic tick debt overflow");
  q*=2;
  r=r*2+(((elapsed_ns>>bit)&1)?1000000000ULL:0ULL);
  const auto carry=r/period_;
  if(q>max-carry)throw std::overflow_error("logic tick debt overflow");
  q+=carry;r%=period_;
 }
 r+=phase_;
 const auto carry=r/period_;
 if(q>max-carry || pending_>max-(q+carry))
  throw std::overflow_error("logic tick debt overflow");
 pending_+=q+carry;phase_=r%period_;
}
std::uint64_t FrameClock::take_logic_ticks(std::uint64_t maximum){
 if(paused_)return 0;
 auto n=std::min(pending_,maximum);
 if(completed_>std::numeric_limits<std::uint64_t>::max()-n)
  throw std::overflow_error("logic tick index overflow");
 pending_-=n;completed_+=n;return n;
}
double FrameClock::interpolation_alpha()const noexcept{
 return pending_?1.0:double(phase_)/double(period_);
}
void FrameClock::reset()noexcept{phase_=pending_=completed_=0;paused_=false;}
}
