#pragma once
#include "enemy_roster.h"
#include <functional>
#include <memory>

namespace gdl::bestiary {
struct Model;
// Tuning runs only (autoplay key "forms", tools/companion/form_lab.py). The
// scripted bot replaces the live pads, and with them the UI code that decodes
// a body and hands it to the party. The simulation does that for it. From
// there on everything is the code a normal game runs.
struct ScriptedForms {
    std::array<std::atomic<int>,4> want{{-1,-1,-1,-1}};
    std::atomic<unsigned> seats{0};
    std::atomic<bool> on{false};
    // Set once before the run when there is a renderer to show the body.
    // Without one the form's number is all the simulation needs.
    std::function<std::shared_ptr<const Model>(int)> load;
    void wear(unsigned seat,int id) {
        if(seat>=4)return;
        want[seat]=form(id)?id:-1;
        seats|=1u<<seat;
        on=true;
    }
};
inline ScriptedForms scripted;
} // namespace gdl::bestiary
