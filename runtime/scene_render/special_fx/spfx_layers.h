#pragma once
// The single list of special_fx layers (owned by fxcore). Each spfx_layer_<name>.h belongs to its layer agent and
// exports make_spfx_layer_<name>(); a nullptr result leaves that layer out. Order = record order within a stage.

#include "spfx_api.h"
#include "spfx_layer_decals.h"
#include "spfx_layer_distortion.h"
#include "spfx_layer_echo.h"
#include "spfx_layer_magic.h"
#include "spfx_layer_particles.h"
#include "spfx_layer_rim.h"
#include "spfx_layer_ribbons.h"
#include "spfx_layer_screen.h"
#include "spfx_layer_turbo.h"

#include <memory>
#include <vector>

namespace gdl::spfx {

inline std::vector<std::unique_ptr<SpfxLayer>> make_spfx_layers() {
    std::vector<std::unique_ptr<SpfxLayer>> layers;
    auto add = [&](std::unique_ptr<SpfxLayer> l) { if (l) layers.push_back(std::move(l)); };
    add(make_spfx_layer_decals());       // kStageAfterOpaque (slot 0)
    add(make_spfx_layer_particles());    // kStageAfterParticles (slot 1)
    add(make_spfx_layer_ribbons());      // (slot 2)
    add(make_spfx_layer_echo());         // (slot 3)
    add(make_spfx_layer_distortion());   // kStagePostScene (slot 4)
    add(make_spfx_layer_screen());       // (slot 5)
    add(make_spfx_layer_rim());          // kStageAfterOpaque (slot 6)
    add(make_spfx_layer_magic());        // kStageAfterOpaque | kStageAfterParticles (slot 7)
    add(make_spfx_layer_turbo());        // kStageAfterOpaque | kStageAfterParticles (slot 8)
    return layers;
}

} // namespace gdl::spfx
