#pragma once
#include <algorithm>

namespace gdl {
inline constexpr double menu_reserve_ms = 210.0;

// Fraction added to host frame time. Only offline menus can build a large
// reserve. Recover a depleted gameplay queue gently without replaying debt.
inline double audio_pacing_adjustment(double queue_ms, bool menu, bool offline) {
    if (queue_ms < 0) return 0;
    if (!menu && queue_ms < 150.0) {
        if (!offline) return 0;
        return -std::clamp((95.0 - queue_ms) / 3000.0, 0.0, 0.015);
    }
    const double error = queue_ms - (110.0 + (menu ? menu_reserve_ms : 0.0));
    const double outside = error - std::clamp(error, -15.0, 15.0);
    // Restore the reserve between consecutive screen changes. Keep the
    // existing 5% cap and drain excess at the original rate.
    return std::clamp(outside / (outside < 0 ? 1000.0 : 2000.0), -0.05, 0.05);
}
}
