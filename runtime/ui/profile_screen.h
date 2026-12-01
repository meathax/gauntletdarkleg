#pragma once
// The save screens (docs/save_game.md), shown above everything as a host screen:
//  - the name keyboard: a controller-friendly grid (A-Z, 0-9, space, delete, done) that a keyboard can also
//    type into; one to six characters;
//  - the hero list: Load Game (with delete) and a joining player's choice (their saved hero or a new one);
//  - the New Game question when a save would be erased.
// It makes and deletes heroes itself (runtime/save_profile.h); the host reads the outcome with result().
#include "gold_progress.h"
#include "host_screen.h"
#include "ui_sounds.h"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gdl {

enum class ProfilePurpose { NewGame, Load, Join, Online };

struct ProfileResult {
    enum class Kind { None, Cancel, Hero, Erase };
    Kind kind = Kind::None;
    ProfilePurpose purpose = ProfilePurpose::NewGame;
    int player = 0;
    std::string name;     // Kind::Hero: the hero chosen or made
    bool created = false; // ... made now
};

class ProfileScreen final : public HostScreen {
public:
    // `busy`: names already playing (not offered, cannot be typed).
    // `erasing`: New Game with the save about to be erased - the heroes being wiped do not block their names.
    static std::shared_ptr<ProfileScreen> keyboard(int player, ProfilePurpose purpose, std::vector<std::string> busy = {}, bool erasing = false);
    static std::shared_ptr<ProfileScreen> list(int player, ProfilePurpose purpose, std::vector<std::string> busy = {});
    static std::shared_ptr<ProfileScreen> confirm_erase();
    void set_sound_hook(std::function<void(UiSound)> hook) { sound_ = std::move(hook); }

    bool process_event(const SDL_Event &event) override;
    void draw(float ui_scale) override;
    bool done() const override { return result_.kind != ProfileResult::Kind::None; }
    const ProfileResult &result() const { return result_; }
    ProfilePurpose purpose() const { return purpose_; }
    int player() const { return player_; }
    // Diagnostics / tests.
    std::string typed() const { return text_; }
    std::string error() const { return error_; }
    void type_text(const std::string &text);
    void submit();

private:
    enum class Mode { Keyboard, List, Confirm };
    struct Row { std::string name, detail, when; bool busy = false, add = false; gold_progress::Progress gold; };   // gold: the Hoard line
    void play(UiSound s) const { if (sound_) sound_(s); }
    void finish(ProfileResult::Kind kind, std::string name = {}, bool created = false);
    void cancel();
    // Keyboard.
    void press_key(int index);
    void type_char(char c);
    void erase_char();
    void move_key(int dx, int dy);
    // List.
    void refresh_rows();
    void choose_row();
    void ask_delete();
    void move_row(int d);

    Mode mode_ = Mode::Keyboard;
    ProfilePurpose purpose_ = ProfilePurpose::NewGame;
    int player_ = 0;
    std::vector<std::string> busy_;
    bool erasing_ = false;
    std::function<void(UiSound)> sound_;
    ProfileResult result_;
    std::string text_, error_;
    int key_ = 0;                       // key under the cursor
    std::vector<Row> rows_;
    int row_ = 0;
    float scroll_ = 0;
    bool deleting_ = false;             // List: "delete this hero?" is up
    int confirm_ = 1;                   // Confirm / delete: 0 yes, 1 no
    bool came_from_list_ = false;       // Keyboard opened from the list's New Hero: Back returns there
    bool gamepad_last_ = false;
    int pad_style_ = 0;
    std::array<bool, 2> stick_held_{};
    double opened_ = 0;
    // Hit boxes of the last frame (mouse).
    std::vector<std::array<float, 4>> key_rects_, row_rects_, button_rects_;
};

}  // namespace gdl
