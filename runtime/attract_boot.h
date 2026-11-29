#pragma once
#include <cstdint>

namespace gdl {
// The high-score step starts the normal asynchronous world load and waits for
// it before entering the demo. Skip the movie, never the world-loading step.
inline uint32_t fast_boot_load_step(uint32_t state, uint32_t next, const uint32_t* steps, uint32_t count) {
    if(state!=0x8000 || next>=count || steps[next]!=0x8001) return UINT32_MAX;
    for(uint32_t i=next+1;i+1<count;++i)
        if(steps[i]==0x8007 && steps[i+1]==0x8008) return i;
    return UINT32_MAX;
}
inline bool skip_attract_intro(uint32_t state, bool ending) {
    return !ending && (state == 0x8000 || state == 0x8001 || state == 0x8002 ||
                       state == 0x8004 || state == 0x8005 || state == 0x8007);
}
// Observe normal guest execution; never change the arcade state or its clock.
struct AttractBootGate {
    bool startup_seen = false, credits_seen = false;
    uint32_t candidate = 0, first_field = 0;
    uint64_t first_cycle = 0;
    bool ready(uint32_t attract, uint32_t game, uint32_t field, uint32_t switches, uint64_t cycle) {
        if (attract < 0x8000 || attract > 0x8008) startup_seen = true;
        if (startup_seen && attract == 0x8000) credits_seen = true;
        if (!credits_seen || attract != 0x8008 || game != attract || (switches & 0x6AAu)) {
            candidate = 0;
            return false;
        }
        if (candidate != attract) { candidate = attract; first_field = field; first_cycle = cycle; }
        // Wait for released skip input and fresh gameplay fields, not a movie,
        // high-score screen or the previous screen's framebuffer.
        return uint32_t(field - first_field) >= 2 && cycle - first_cycle >= 2ull * 250000000;
    }
};
}
