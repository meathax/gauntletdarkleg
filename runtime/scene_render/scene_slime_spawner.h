#pragma once
// Living slime spawners (renderer side only): the creature generators of the green floor-slime enemies get a real
// liquid / wet look. Data and the pure rules here; the per-frame scan and the draw hook are in scene_slime_spawner.inl
// (members of SceneRenderer::Impl), the HLSL in scene_slime_spawner_shaders.h.
//
// Toggle: GDL_SCENE_SLIME_SPAWNERS (unset = on; 0 / off = off). Never in the exact 5-6-5 mode. Debug:
// GDL_SCENE_SLIME_SPAWNER_DEBUG=1 paints the matched generator meshes by variant (red bowl, blue shell, yellow mound),
// GDL_SCENE_SLIME_SPAWNER_LOG=1 prints the generators of each frame, GDL_SCENE_SLIME_SPAWNER_T=seconds offsets the
// effect clock (offline animation checks; the clock is otherwise the game time).
//
// Identification (measured 2026-12-01 on the 63 gameplay snapshots, tools: build/agent_slime_spawner/scan_gens.py):
// generators are class-3 items of G_ITEMS (0x8021CDA8, stride 0xD8; item +4 = the node that is drawn, +0x2C position,
// +0xC4 creature kind, +0xC6 spawn count, +0xCA level 1..3, +0xCC spawn timer). The slime creature kinds are
// 12 MAGGOT (town realm), 14 PLAGUE and 21 ACID (sky realm). The drawn node is the item node itself; the item's level
// picks a different object of the generator model (damage stages: PLAGUE level 1 -> object 1, level 2 -> object 2), so a
// hit that lowers the level changes the mesh.

#include <cmath>
#include <cstdint>

namespace gdl::scene_render {

enum class SlimeSpawnerVariant : uint8_t { kNone = 0, kBowl = 1, kShell = 2, kMound = 3 };

// Creature kind (item +0xC4) and level (+0xCA) -> look. kNone for every generator that does not make slime.
// Measured (debug view + close-ups, sky-k1/k3/k4, town-g1/g3/g4): ACID level 2 draws object 4 of its model, a clay
// bowl of bright goo; ACID level 1 draws object 3, a dark mottled shell / pod with green patches (no level 3 ACID in
// the snapshots: treated as the bowl). MAGGOT (town) is a fleshy toothed nest in a green goo puddle. PLAGUE (sky) is a
// wooden thatched hut: not a slime source, left alone.
inline SlimeSpawnerVariant slime_spawner_variant(int kind, int level) {
    switch (kind) {
    case 21: return level >= 2 ? SlimeSpawnerVariant::kBowl : SlimeSpawnerVariant::kShell;
    case 12: return SlimeSpawnerVariant::kMound;
    default: return SlimeSpawnerVariant::kNone;
    }
}

// The slow "breathing" of a spawner, shared by the shader (ssp_breath) and the floor-glow strength: one steady clock
// (game time), a per-generator phase. 0..1.
inline float slime_spawner_breath(float t, float seed) {
    const float s = 0.5f + 0.5f * std::sin(t * 1.15f + seed * 6.2831853f);
    return s * s;
}
// The charge heartbeat (as generator_pulse in scene_gore.h): beats accelerate with the charge, no phase jump.
inline float slime_spawner_pulse(float charge) {
    const float beats = 6.0f * (charge + charge * charge * charge);
    const float w = 0.5f + 0.5f * std::cos(6.28318531f * beats);
    return w * w * w * w;
}
// Health of the spawner 0..1 from its level (3 = whole, 1 = last stage before it breaks).
inline float slime_spawner_health(int level) { return level >= 3 ? 1.0f : level == 2 ? 0.80f : 0.50f; }   // = ssp_shade

inline constexpr unsigned kSlimeSpawnerGlowMax = 8;     // floor glows per frame (Frame constant buffer slots)
inline constexpr float kSlimeSpawnerSpawnLife = 1.4f;   // seconds of the spawn bulge / spill
inline constexpr float kSlimeSpawnerHitLife = 0.9f;     // seconds of the goo flash after a hit lowered the level

} // namespace gdl::scene_render
