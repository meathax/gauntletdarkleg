#pragma once
// Hall of Heroes screen (host screen): horizontal showcase of every character in the game
// (8 base heroes, 8 alter egos, 26 secret code characters) with their tall select-screen
// portrait artwork and current save game level, experience, progress bar and stats.
#include "host_screen.h"
#include "ui_sounds.h"

#include <functional>

namespace gdl {

class HallOfHeroesScreen final : public HostScreen {
public:
    HallOfHeroesScreen();
    bool process_event(const SDL_Event &event) override;
    void draw(float ui_scale) override;
    bool done() const override { return done_; }
    void set_sound_hook(std::function<void(UiSound)> hook) { sound_ = std::move(hook); }

private:
    void play(UiSound s) const { if (sound_) sound_(s); }
    void set_tab(int next);
    void step_selection(int delta);
    void cycle_save(int delta);
    int filtered_count() const;

    bool done_ = false;
    int tab_ = 0;            // 0 All, 1 Heroes, 2 Alter Egos, 3 Secret
    int save_index_ = 0;     // index into profile::heroes()
    int selected_ = 0;       // focused card inside current filter
    float scroll_ = 0.0f;    // current horizontal scroll offset (pixels)
    float target_ = 0.0f;    // target horizontal scroll offset (pixels)
    float step_px_ = 280.0f; // card width + gap (updated each frame)
    float max_scroll_ = 0.0f;
    float stick_x_ = 0.0f;   // live left analog stick X (-1..1)
    bool stick_active_ = false;
    bool snap_to_selected_ = true;
    bool dragging_ = false;
    float drag_last_x_ = 0.0f;
    bool gamepad_last_ = false;
    int pad_style_ = 0;
    std::function<void(UiSound)> sound_;
};

}  // namespace gdl
