// SPDX-License-Identifier: BSD-3-Clause
// Widescreen gameplay (docs/DECOMP_PLAN.md M1, GOAL.md 5.5 "Gameplay rule"): one view description that the
// game's 4:3 gameplay rules use when the option is on. Off (the default) changes nothing: no guest word is
// written and the run is byte-identical to the arcade. See docs/widescreen_gameplay.md.
#pragma once

#include <cstddef>
#include <cstdint>

namespace gdl::widescreen {

// The shared view description. Horizontal extents are multiples of the arcade's 4:3 width (1 = arcade).
struct ViewDescription {
    bool enabled = false;          // GDL_WIDE_ACTIVATION=1 and a view wider than 4:3
    float display_aspect = 4.0f / 3.0f; // aspect of the 3D view (GDL_SCENE_ASPECT, resolved)
    float view_extent = 1.0f;      // visibility tests (enemy activation, AI "in view", generators): display_aspect / (4/3)
    float play_extent = 1.0f;      // player screen limits, spawn placement, camera fit: max(1, view_extent * safe_area)
    float safe_area = 1.0f;        // GDL_SAFE_AREA (setting safe_area, 0.5 .. 1.0)
};

// Current description (updated at every game frame while enabled; all extents 1 when off).
ViewDescription view_description();
// Online party: while held the module writes nothing into the game and removes what it installed.
void party_hold(uint8_t* rdram, size_t size, bool hold);

}
