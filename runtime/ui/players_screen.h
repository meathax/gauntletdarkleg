#ifndef GDL_UI_PLAYERS_SCREEN_H
#define GDL_UI_PLAYERS_SCREEN_H
// Players screen (docs/controls.md, "Players screen"): local co-op for up to four players. Each
// player presses a button on their controller to take the next free slot; B on a joined controller
// leaves the slot; Start (or Enter, or Done) keeps the assignment. Assignments are the per-player
// controller settings (pN_gamepad_device), applied and saved through the settings menu.
#include "host_screen.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
namespace gdl {
struct PlayersScreenPad {uint32_t instance_id=0;std::string key,name,type;};
class PlayersScreen final:public HostScreen {
public:
    using Pads=std::function<std::vector<PlayersScreenPad>()>;
    using Finish=std::function<void(const std::array<std::string,4>&)>;
    PlayersScreen(Pads pads,Finish finish,std::array<std::string,4> keyboard_hints);
    bool process_event(const SDL_Event &event) override;
    void draw(float ui_scale) override;
    bool done() const override {return done_;}
    // Diagnostic: the device key in each slot (empty: free).
    const std::array<std::string,4> &slots() const {return slots_;}
private:
    void finish(bool keep);
    Pads pads_;Finish finish_;std::array<std::string,4> keyboard_;
    std::array<std::string,4> slots_{};std::array<std::string,4> names_{},types_{};
    bool done_=false;double flash_[4]={-10,-10,-10,-10};
};
}
#endif
