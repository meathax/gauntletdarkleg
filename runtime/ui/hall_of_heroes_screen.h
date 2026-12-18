#pragma once
// Hall of Heroes screen (host screen): every character in the game (8 base heroes, 8 alter egos, 26 secret code
// characters) as a grid of tall portrait cards beside a dossier of the focused hero: level, experience, attributes,
// the battle record of that hero with that class (achievements tracker) and the whole-hero legacy of the save.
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
    void move_selection(int delta);
    void cycle_save(int delta);
    int filtered_count() const;

    bool done_ = false;
    int tab_ = 0;            // 0 All, 1 Heroes, 2 Alter Egos, 3 Secret
    int save_index_ = 0;     // index into profile::heroes()
    int selected_ = 0;       // focused card inside current filter
    int cols_ = 5;           // grid columns (updated each frame)
    int rows_visible_ = 2;   // whole rows that fit (updated each frame)
    float scroll_ = 0.0f;    // current vertical scroll offset (pixels)
    float target_ = 0.0f;    // target vertical scroll offset (pixels)
    float row_step_ = 300.0f;
    float max_scroll_ = 0.0f;
    bool follow_selection_ = true;   // false after the mouse wheel moved the grid
    double selected_at_ = -1.0;      // when the focus last changed (dossier entrance; < 0: this frame)
    float stick_x_ = 0.0f, stick_y_ = 0.0f;
    int stick_dir_ = 0;
    float stick_timer_ = 0.0f;
    bool gamepad_last_ = false;
    int pad_style_ = 0;
    std::function<void(UiSound)> sound_;
};

// UI thread stopped, before the static destructors run: cancels and joins the portrait decoder thread, so it
// never works against statics that are being destroyed.
void hall_of_heroes_shutdown();

}  // namespace gdl
