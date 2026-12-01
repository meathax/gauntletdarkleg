#ifndef GDL_CP0_DERIVED_H
#define GDL_CP0_DERIVED_H
#include <stdint.h>
namespace gdl {
// R5000 CP0 Random after `delta` CPU cycles with `wired` (< 48) entries wired,
// n = 48 - wired. Exactly the original formula
//   in range [wired,47] and delta < n: 47-((47-random+delta) reduced once by n)
//   otherwise:                         47-(((unsigned)(47-random)%n + delta%n)%n)
// without the two divisions: for an in-range Random (the normal state, every
// published value is in range) (47-random) is already < n, and short deltas
// are reduced by subtraction. Called on every CPU clock publication (each
// MMIO access, interrupt and CP0 observer).
inline uint64_t cp0_random_after(uint64_t random,unsigned wired,uint64_t delta) {
    const unsigned n=48-wired;
    unsigned phase=(random>=wired&&random<=47)?47u-unsigned(random):unsigned(47-random)%n;
    uint64_t step=delta;
    if(step>=n) {
        if(step<uint64_t(n)*8) {do step-=n;while(step>=n);}
        else step%=n;
    }
    phase+=unsigned(step);
    if(phase>=n)phase-=n;
    return 47u-phase;
}
}
#endif
