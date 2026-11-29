#pragma once
// The single list of special_fx layers (owned by fxcore). Each spfx_layer_<name>.h belongs to its layer agent and
// exports make_spfx_layer_<name>(); a nullptr result leaves that layer out. Order = record order within a stage.

#include "spfx_api.h"
#include "spfx_layer_decals.h"
#include "spfx_layer_distortion.h"
#include "spfx_layer_echo.h"
#include "spfx_layer_particles.h"
#include "spfx_layer_rim.h"
#include "spfx_layer_ribbons.h"
#include "spfx_layer_screen.h"

#include <memory>
#include <vector>

namespace gdl::spfx {

inline std::vector<std::unique_ptr<SpfxLayer>> make_spfx_layers() {
    std::vector<std::unique_ptr<SpfxLayer>> layers;
    auto add = [&](std::unique_ptr<SpfxLayer> l) { if (l) layers.push_back(std::move(l)); };
    add(make_spfx_layer_decals());       // kStageAfterOpaque
    add(make_spfx_layer_particles());    // kStageAfterParticles
    add(make_spfx_layer_ribbons());
    add(make_spfx_layer_echo());
    add(make_spfx_layer_distortion());   // kStagePostScene
    add(make_spfx_layer_screen());
    add(make_spfx_layer_rim());          // kStageAfterOpaque (fxcore4; L2 id: the W0 hero_rim sheen on the owner's body)
    return layers;
}

} // namespace gdl::spfx
