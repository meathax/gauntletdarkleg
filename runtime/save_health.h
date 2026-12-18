#pragma once
#include <atomic>

namespace gdl::save_health {
// A successful write of one file must never clear a warning for another.
enum Part : unsigned { cmos=1, pic=2, overlay=4, snapshot=8, profile=16 };
inline std::atomic<unsigned> failed{0};
}
