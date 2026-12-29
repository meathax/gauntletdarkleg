#pragma once
// The scene of the select stage for one frame: what the renderer (and the off-screen tool) draws. No Direct3D.
#include "hero_rig.h"
#include "select3d_bridge.h"

namespace gdl::select3d {

// Fills `f` (state, view of the picture band kBandTop..kBandBottom for a target whose renderer game width is
// game_w, the posed heroes of the columns) and returns per column the class drawn (-1 none) in shown[4].
// new_models: the heroes are drawn with the new models (class_framing). Missing models leave their column empty; store.error() says why. `performer`: shows the port's own performances of the
// same clips (runtime/scene/hero_perform.h) in place of the arcade's; it is stepped here.
void build_stage_frame(HeroStore& store, FileSource& files, const Request::Column columns[4], float game_w,
                       bool new_models, scene::SceneFrame& f, int shown[4], scene::HeroPerformer* performer = nullptr);

} // namespace gdl::select3d
