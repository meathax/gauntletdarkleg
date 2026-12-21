#pragma once
#include "host_screen.h"
#include "ui_sounds.h"
#include "bestiary/enemy_forms.h"
#include "bestiary/preview.h"
#include <functional>
#include <future>

namespace gdl {
class BestiaryScreen final : public HostScreen {
public:
    using Apply=std::function<void(int)>;
    BestiaryScreen(unsigned seat,int companion_form,Apply apply,std::function<void(UiSound)> sound);
    bool process_event(const SDL_Event& event) override;
    void draw(float scale) override;
    bool done() const override {return done_;}
private:
    void select(int index);
    void move(int delta,bool family);
    void confirm();
    void demo(bestiary::Motion motion);
    void service();
    const unsigned seat_;
    Apply apply_;
    std::function<void(UiSound)> sound_;
    bool done_=false;
    std::array<int,bestiary::FamilyCount> remembered_{};
    int axis_=0;
    double repeat_=0;
    int index_=-1,loaded_=-2;
    float yaw_=0,zoom_=1,turn_=0,lt_=0,rt_=0;
    double started_=0,last_render_=-1;
    bestiary::Motion motion_=bestiary::Motion::Idle;
    bestiary::Body body_;
    bestiary::Preview preview_;
    struct Result { int index; bestiary::Body body; std::string error; };
    std::future<Result> job_;
    std::string error_;
};
}
