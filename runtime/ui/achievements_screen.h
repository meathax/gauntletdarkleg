#pragma once
// Achievements screen (host screen): totals, a tier filter and a scrolling list of cards with medallions,
// progress bars and unlock dates. Opened from the title menu, the pause menu and Options > General.
#include "host_screen.h"

namespace gdl {

class AchievementsScreen final : public HostScreen {
public:
    bool process_event(const SDL_Event &event) override;
    void draw(float ui_scale) override;
    bool done() const override { return done_; }
private:
    bool done_ = false;
    int tab_ = 0;          // 0 all, 1..4 tiers
    float scroll_ = 0, target_ = 0, row_h_ = 1, max_scroll_ = 0;
};

}  // namespace gdl
