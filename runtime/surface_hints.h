#pragma once
// Surface hints for the footstep sounds (docs/audio/SOUND_ENGINE.md, "Footsteps").
//
// A one-way, header-only hand-off: the scene renderer (which already finds the level's water surfaces for the fog and
// water passes, scene_fluids.inl fluid_build_boxes) publishes the world boxes of those surfaces; the sound engine reads
// the latest set on the simulation thread to play water footsteps when an actor stands in a known pool. Neither side
// links to the other: both only include this header (C++17 inline variables give one instance per program). Guest RAM
// is never written. With no renderer, or water/fog effects off, nothing is published and footsteps use the per-level
// material table alone.
#include <cstdint>
#include <mutex>

namespace gdl::surface_hints {

struct Box { float lo[3], hi[3]; };  // world space (guest coordinates, y up)

struct WaterSet {
    uint32_t level = 0xFFFFFFFFu;  // guest level id (0x8021CBE8) the boxes belong to
    uint32_t serial = 0;           // increments on every publish
    unsigned count = 0;
    Box box[8]{};
};

inline std::mutex g_water_mutex;
inline WaterSet g_water;

// Renderer side: the merged water boxes of the frame (at most 8; extra boxes are ignored).
inline void publish_water(uint32_t level_id, const Box *boxes, unsigned count) {
    std::lock_guard<std::mutex> lock(g_water_mutex);
    g_water.level = level_id;
    g_water.count = count < 8 ? count : 8;
    for (unsigned i = 0; i < g_water.count; ++i) g_water.box[i] = boxes[i];
    ++g_water.serial;
}

// Sound side: copy of the latest set (cheap: a few hundred bytes).
inline WaterSet read_water() {
    std::lock_guard<std::mutex> lock(g_water_mutex);
    return g_water;
}

// True when a point stands in (or wades through) one of the boxes: inside its x/z extent (small margin) and its feet
// between 3 units under and 0.6 over the water's top. Dry ground above a merged box stays dry.
inline bool in_water(const WaterSet &w, uint32_t level_id, const float p[3]) {
    if (w.level != level_id) return false;
    for (unsigned i = 0; i < w.count; ++i) {
        const Box &b = w.box[i];
        if (p[0] < b.lo[0] - 0.3f || p[0] > b.hi[0] + 0.3f || p[2] < b.lo[2] - 0.3f || p[2] > b.hi[2] + 0.3f) continue;
        if (p[1] <= b.hi[1] + 0.6f && p[1] >= b.hi[1] - 3.0f) return true;
    }
    return false;
}

}  // namespace gdl::surface_hints
