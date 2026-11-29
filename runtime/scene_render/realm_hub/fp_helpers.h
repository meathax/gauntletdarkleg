#pragma once
// Helpers for the forest and province hub builders (realm_hub/forest.h, province.h), in their own namespace (fp) so
// other realms' helpers cannot clash. Included by scene_realm_hub_fx.h after Ctx; any realm may use them.
//
// set_grade / facing forward to the shared rules in scene_realm_hub_fx.h.

namespace gdl::scene_render::realm_hub::fp {

inline void set_grade(Ctx& c, const float centre[3], const float edge[3]) { realm_hub::set_grade(c, centre, edge); }

// local-frame triangle / quad (a b c d in order round the edge)
inline void tri_local(Ctx& c, uint8_t layer, const float a[3], const float b[3], const float d[3], const float col[4]) {
    float wa[3], wb[3], wd[3];
    c.fr.at(a[0], a[1], a[2], wa); c.fr.at(b[0], b[1], b[2], wb); c.fr.at(d[0], d[1], d[2], wd);
    c.tri_world(layer, wa, wb, wd, col);
}
inline void quad_local(Ctx& c, uint8_t layer, const float a[3], const float b[3], const float d[3], const float e[3], const float col[4]) {
    tri_local(c, layer, a, b, d, col);
    tri_local(c, layer, a, d, e, col);
}

// 0..1: how much the camera faces this diorama (realm_hub::facing).
inline float facing(const Ctx& c) { return realm_hub::facing(c); }

// firefly / wisp style blink: mostly dark, a soft swell every period seconds
inline float blink(float t, float period, float phase) {
    const float u = std::fmod(t / period + phase, 1.0f);
    return std::pow(std::max(0.0f, std::sin(3.14159265f * std::min(1.0f, u * 2.2f))), 3.0f);
}

} // namespace gdl::scene_render::realm_hub::fp
