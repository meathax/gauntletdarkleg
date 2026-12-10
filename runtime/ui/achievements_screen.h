#pragma once
// Achievements screen (host screen): totals, a tier filter and a list of cards (medallions, progress bars,
// unlock dates) with a cursor, in the title menu's lettering and look. Opened from the title menu, the pause menu and Options > General.
#include "host_screen.h"
#include "ui_sounds.h"

#include <functional>

namespace gdl {

class AchievementsScreen final : public HostScreen {
public:
    bool process_event(const SDL_Event &event) override;
    void draw(float ui_scale) override;
    bool done() const override { return done_; }
    void set_sound_hook(std::function<void(UiSound)> hook) { sound_ = std::move(hook); }
private:
    void play(UiSound s) const { if (sound_) sound_(s); }
    std::function<void(UiSound)> sound_;
    bool done_ = false;
    int tab_ = 0;          // 0 all, 1..4 tiers
    int cursor_ = 0, count_ = 0, cols_ = 1;   // the card under the cursor; cards shown; columns
    bool follow_ = true;   // scroll to keep the cursor in view (off while the wheel scrolls)
    double opened_ = -1, tab_at_ = -1, moved_at_ = -1;
    float scroll_ = 0, target_ = 0, row_h_ = 1, max_scroll_ = 0;
    bool stick_held_[2] = {false, false};
    void move(int by);
    void set_tab(int tab);
};

}  // namespace gdl
