#ifndef GDL_UI_HOST_SCREEN_H
#define GDL_UI_HOST_SCREEN_H
// A full-window screen the platform shows above everything else (the first-run import, the
// players screen). While one is shown the game gets no input; screens opened from the settings
// menu keep the game paused through the open menu underneath.
#include <SDL3/SDL_events.h>
namespace gdl {
class HostScreen {
public:
    virtual ~HostScreen()=default;
    // SDL events while shown; true: consumed (otherwise ImGui gets it).
    virtual bool process_event(const SDL_Event &event){(void)event;return false;}
    // Inside an ImGui frame.
    virtual void draw(float ui_scale)=0;
    // Polled after every frame; the platform removes the screen once it is done.
    virtual bool done() const=0;
};
}
#endif
