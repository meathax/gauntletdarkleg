#pragma once
// Realm-select hub (journey ring, game state 0x400C): per-realm atmosphere around each diorama.
//
// The ring is one model (model 9). Each realm's diorama is identified by the object index of its main mesh
// (obj_id & 0xFFFF); its object-space vertex centroid is the anchor, and a local frame (right, up, out) is built
// from the ring centre (world origin) through the anchor, so every effect stays attached to its diorama while the
// ring turns and side dioramas keep their own atmosphere. Everything is a function of game_time (stable under
// display interpolation). No Direct3D here: build() returns world-space primitives; scene_renderer.cpp projects and
// submits them (realm_hub_pass) before bloom, so the glows feed the bloom.
//
// Gate: GDL_SCENE_REALM_HUB_FX (default on when the realm-atmosphere enhancement is on; 0 = off, untouched picture).
// Castle here; the other realms in realm_hub/*.h, listed in kRealms with their anchor and builder.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>
#include "scene/scene_capture.h"

namespace gdl::scene_render::realm_hub {

inline bool hub_state(uint32_t game_state) { return game_state == 0x400Cu; }

// The rotating rune wheel in front of the realm ring (model 9 objects 0x05..0x10, twelve stone segments around the
// view centre, radius about 3.6) is part of the stage-select hub and is drawn with the hub enhancements on.
// GDL_HUB_HIDE=a-b[,c...] hides the listed object indices (diagnostic; unset or "none" keeps them all).
inline bool hub_hidden_object(uint32_t obj_id) {
    if ((obj_id >> 16) != 9u) return false;
    static const std::vector<std::pair<unsigned, unsigned>> ranges = [] {
        std::vector<std::pair<unsigned, unsigned>> r;
        const char* e = std::getenv("GDL_HUB_HIDE");
        if (!e || !*e) return r;   // the rune wheel stays in the hub
        for (const char* q = e; *q;) {
            char* end = nullptr;
            const unsigned a = static_cast<unsigned>(std::strtoul(q, &end, 0));
            if (end == q) break;
            unsigned b = a;
            q = end;
            if (*q == '-') b = static_cast<unsigned>(std::strtoul(q + 1, &end, 0)), q = end;
            r.emplace_back(a, b);
            while (*q == ',' || *q == ' ') ++q;
        }
        return r;
    }();
    const unsigned i = obj_id & 0xFFFFu;
    for (const auto& [a, b] : ranges) if (i >= a && i <= b) return true;
    return false;
}

// 1 on (default), 0 off; -1 = follow the enhancement default
inline int env_gate() {
    static const int v = [] { const char* s = std::getenv("GDL_SCENE_REALM_HUB_FX"); return s && *s ? std::atoi(s) : -1; }();
    return v;
}

// Draw layers, submitted in this order by the renderer.
enum Layer : uint8_t {
    kSkyAlpha = 0,   // alpha blend, soft: storm clouds rolling across the sky behind a diorama
    kSkyAdd = 1,     // additive, soft against the scene depth: moon halo, god rays, cloud flashes
    kFogAlpha = 2,   // alpha blend, soft: ground fog banks
    kSolidAlpha = 3, // alpha blend, depth tested: bats, pennants, poles
    kGrade = 4,      // full-screen multiply grade (built by the renderer from HubFx::grade)
    kGlowAdd = 5,    // additive, depth tested: torches, lanterns, windows, embers, water sheen, lightning bolts
    kHeat = 6,       // heat haze, depth tested: each sprite re-draws the picture behind it shifted by rgba.rg (1080p pixels), alpha = strength
    kHaze = 7,       // heat haze, depth tested: the picture so far, rippled (rgba = amplitude, phase, ripple scale, strength)
    kLayers = 8,
};

struct Prim {
    enum Kind : uint8_t { kSprite, kBeam, kTri };
    Kind kind = kSprite;
    uint8_t layer = kGlowAdd;
    float p[3][3] = {};      // sprite: p[0] centre; beam: p[0] -> p[1]; tri: three corners (world)
    float size[2] = {};      // sprite: half width / height (world units); beam: half width at p[0] / p[1]
    float rgba[2][4] = {};   // sprite / tri: rgba[0]; beam: at p[0] / p[1]
    float rot = 0.0f;        // sprite: screen rotation (radians)
    uint8_t tex = 0;         // 0 = soft glow disc, 1 = procedural cloud puff, 2 = GPU living mist, 3 = GPU living volumetric cloud
    uint8_t variant = 0;     // cloud puff 0..3 (tex 1) or unique living-fx seed 0..255 (tex 2/3)
};

// Procedural cloud puffs (our own art, generated): 512 x 512, four 256 x 256 puffs, white with fBm detail in rgb
// (darker crevices) and alpha (billowing edge), faded to zero at the quadrant border.
inline const std::vector<uint8_t>& cloud_texture() {
    static const std::vector<uint8_t> px = [] {
        constexpr int W = 512, Q = 256;
        std::vector<uint8_t> out(static_cast<size_t>(W) * W * 4);
        auto lattice = [](int x, int y, uint32_t seed) {
            uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return static_cast<float>((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
        };
        auto noise = [&](float x, float y, uint32_t seed) {
            const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
            const float fx = x - ix, fy = y - iy;
            const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
            const float a = lattice(ix, iy, seed), b = lattice(ix + 1, iy, seed), c = lattice(ix, iy + 1, seed), d = lattice(ix + 1, iy + 1, seed);
            return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
        };
        for (int q = 0; q < 4; ++q) {
            const uint32_t seed = 77u + q * 31u;
            for (int y = 0; y < Q; ++y) for (int x = 0; x < Q; ++x) {
                const float u = (x + 0.5f) / Q * 2 - 1, v = (y + 0.5f) / Q * 2 - 1;
                float f = 0, amp = 0.5f, fr = 3.0f;
                for (int o = 0; o < 6; ++o) { f += amp * noise(u * fr + 11.0f * q, v * fr + 5.0f, seed + o); amp *= 0.5f; fr *= 2.03f; }
                // billow: lumpy dome, flatter underside
                const float r2 = u * u * 0.85f + (v > 0 ? v * v * 1.6f : v * v * 0.9f);
                const float dome = std::max(0.0f, 1.0f - r2);
                const float a = std::clamp((f * 1.25f - 0.30f) * 2.2f, 0.0f, 1.0f) * std::min(1.0f, dome * 2.5f) * dome;
                const float shade = std::clamp(0.55f + 0.9f * (f - 0.5f) + 0.25f * (-v), 0.25f, 1.0f);   // lighter tops
                const size_t i = (static_cast<size_t>((q >> 1) * Q + y) * W + (q & 1) * Q + x) * 4;
                out[i] = out[i + 1] = out[i + 2] = static_cast<uint8_t>(shade * 255.0f);
                out[i + 3] = static_cast<uint8_t>(a * 255.0f);
            }
        }
        return out;
    }();
    return px;
}

struct Grade {
    float weight = 0.0f;                 // 0 = no grade
    float centre[3] = {1, 1, 1}, edge[3] = {1, 1, 1};   // multiply colour at the screen centre / corners
};

struct HubFx {
    std::vector<Prim> prims;
    Grade grade;
};

// ---- helpers
inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
    return x;
}
inline float rnd(uint32_t seed, uint32_t k) { return static_cast<float>(hash32(seed * 0x9E3779B9u + k * 0x85EBCA6Bu + 0x632BE5ABu) >> 8) * (1.0f / 16777216.0f); }
inline float smooth01(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// smooth 1D value noise
inline float vnoise(float x, uint32_t seed) {
    const float i = std::floor(x), f = x - i;
    const float a = rnd(seed, static_cast<uint32_t>(static_cast<int32_t>(i))), b = rnd(seed, static_cast<uint32_t>(static_cast<int32_t>(i) + 1));
    const float s = f * f * (3.0f - 2.0f * f);
    return a + (b - a) * s;
}

// Local frame of one diorama.
struct Frame {
    float o[3] = {}, r[3] = {1, 0, 0}, u[3] = {0, 1, 0}, f[3] = {0, 0, 1};
    void at(float x, float y, float z, float out[3]) const {
        for (int k = 0; k < 3; ++k) out[k] = o[k] + r[k] * x + u[k] * y + f[k] * z;
    }
};

struct Ctx {
    HubFx& fx;
    Frame fr;
    float t = 0;              // game time, seconds
    float centred = 1;        // effect strength for the builders: always 1, so every diorama keeps its full effects while the ring turns
    float view = 0;           // 0..1: how squarely the camera looks at this diorama (picks the one screen grade)
    float eye[3] = {}, fwd[3] = {};
    uint32_t seed = 1;

    Prim& add(Prim::Kind kind, uint8_t layer) { fx.prims.emplace_back(); Prim& p = fx.prims.back(); p.kind = kind; p.layer = layer; return p; }
    void sprite(uint8_t layer, float x, float y, float z, float hw, float hh, float r, float g, float b, float a, float rot = 0.0f) {
        if (a <= 0.003f) return;
        Prim& p = add(Prim::kSprite, layer);
        fr.at(x, y, z, p.p[0]);
        p.size[0] = hw; p.size[1] = hh; p.rot = rot;
        p.rgba[0][0] = r; p.rgba[0][1] = g; p.rgba[0][2] = b; p.rgba[0][3] = a;
    }
    void cloud(uint8_t layer, float x, float y, float z, float hw, float hh, float r, float g, float b, float a, float rot, uint32_t variant) {
        sprite(layer, x, y, z, hw, hh, r, g, b, a, rot);
        if (a > 0.003f) { fx.prims.back().tex = 1; fx.prims.back().variant = static_cast<uint8_t>(variant & 3u); }
    }
    void mist(uint8_t layer, float x, float y, float z, float hw, float hh, float r, float g, float b, float a, float rot, uint32_t seed) {
        sprite(layer, x, y, z, hw, hh, r, g, b, a, rot);
        if (a > 0.003f) { fx.prims.back().tex = 2; fx.prims.back().variant = static_cast<uint8_t>(seed & 255u); }
    }
    void vol_cloud(uint8_t layer, float x, float y, float z, float hw, float hh, float r, float g, float b, float a, float rot, uint32_t seed) {
        sprite(layer, x, y, z, hw, hh, r, g, b, a, rot);
        if (a > 0.003f) { fx.prims.back().tex = 3; fx.prims.back().variant = static_cast<uint8_t>(seed & 255u); }
    }
    void sprite_world(uint8_t layer, const float w[3], float hw, float hh, const float c[4]) {
        if (c[3] <= 0.003f) return;
        Prim& p = add(Prim::kSprite, layer);
        for (int k = 0; k < 3; ++k) p.p[0][k] = w[k];
        p.size[0] = hw; p.size[1] = hh;
        for (int k = 0; k < 4; ++k) p.rgba[0][k] = c[k];
    }
    void beam_world(uint8_t layer, const float a[3], const float b[3], float wa, float wb, const float ca[4], const float cb[4]) {
        if (ca[3] <= 0.003f && cb[3] <= 0.003f) return;
        Prim& p = add(Prim::kBeam, layer);
        for (int k = 0; k < 3; ++k) { p.p[0][k] = a[k]; p.p[1][k] = b[k]; }
        p.size[0] = wa; p.size[1] = wb;
        for (int k = 0; k < 4; ++k) { p.rgba[0][k] = ca[k]; p.rgba[1][k] = cb[k]; }
    }
    void beam(uint8_t layer, const float a[3], const float b[3], float wa, float wb, const float ca[4], const float cb[4]) {
        float wa3[3], wb3[3];
        fr.at(a[0], a[1], a[2], wa3); fr.at(b[0], b[1], b[2], wb3);
        beam_world(layer, wa3, wb3, wa, wb, ca, cb);
    }
    void tri_world(uint8_t layer, const float a[3], const float b[3], const float c[3], const float col[4]) {
        if (col[3] <= 0.003f) return;
        Prim& p = add(Prim::kTri, layer);
        for (int k = 0; k < 3; ++k) { p.p[0][k] = a[k]; p.p[1][k] = b[k]; p.p[2][k] = c[k]; }
        for (int k = 0; k < 4; ++k) p.rgba[0][k] = col[k];
    }
};

// The one grade rule for every realm: each builder runs every frame (side dioramas included) and they share one
// HubFx::grade, so a realm writes its colours only when it is at least as centred as whatever was written before.
// The grade follows the diorama the camera faces whatever order the realms are built in.
inline void set_grade(Ctx& c, const float centre[3], const float edge[3]) {
    if (c.view <= 0.0f || c.view < c.fx.grade.weight) return;
    c.fx.grade.weight = c.view;
    for (int k = 0; k < 3; ++k) {
        c.fx.grade.centre[k] = std::min(1.0f, centre[k]);
        c.fx.grade.edge[k] = std::min(1.0f, edge[k]);
    }
}

// 0..1: how much the camera faces this diorama. Measured view dots: the centred diorama 0.990..1.000, its neighbours
// 0.897..0.926 (about 23 degrees off axis) while it is centred, except dream beside the battlefield title view (0.952);
// both about 0.975 half way through a turn. 1 within ~9.5 degrees, 0 from ~18, so a neighbour's far-reaching layers
// are gone by the time the camera settles on a realm (dream included) and still about 0.7 half way through a turn.
// Held at 1 (every diorama always shows its enhanced look, so scrolling the ring never reverts a side diorama to the
// original); facing_raw() keeps the measured curve.
inline float facing(const Ctx&) { return 1.0f; }
inline float facing_raw(const Ctx& c) {
    const float d[3] = {c.fr.o[0] - c.eye[0], c.fr.o[1] - c.eye[1], c.fr.o[2] - c.eye[2]};
    const float n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-6f;
    return smooth01(0.952f, 0.986f, (d[0] * c.fwd[0] + d[1] * c.fwd[1] + d[2] * c.fwd[2]) / n);
}

// Cross-realm spill guard, applied by build() to every realm's primitives after its builder ran: anything reaching
// further than kSpillNear from the diorama's anchor (horizontally, sprite half width included) is faded by facing(),
// fully beyond kSpillFar, so fog banks, veils, cloud decks, ray fans and wide-flying bats stay home when the camera
// looks at a neighbour; props on the diorama itself (reach < kSpillNear) stay. Centred views are unchanged (facing 1).
// Whatever reach, a side diorama's atmosphere (sky, fog and haze layers) and its large additive glows (drawn after the
// grade, so the centred realm's grade never tones them: halos, light spills, ray sheaths over ~kSpillGlow wide) fade by
// facing too, so a neighbour never tints or hazes another realm's title view; its small lights (windows, eyes, torches,
// stars) and solid props stay, so the side diorama still reads lit.
inline constexpr float kSpillNear = 8.0f, kSpillFar = 14.0f, kSpillGlow = 0.9f;
inline bool spill_atmosphere(const Prim& p) {
    if (p.layer == kSkyAlpha || p.layer == kSkyAdd || p.layer == kFogAlpha || p.layer == kHeat || p.layer == kHaze) return true;
    if (p.layer != kGlowAdd) return false;
    if (p.kind == Prim::kSprite) return std::max(p.size[0], p.size[1]) > kSpillGlow;
    if (p.kind == Prim::kBeam) return std::max(p.size[0], p.size[1]) > kSpillGlow;
    return true;   // additive triangles: sheets / fans
}
// Every diorama keeps its own effects at full strength while the ring turns (facing() = 1), but the wide sky / fog
// sheets that reach past kSpillFar (the sky realm's opaque sky curtain, the ice aurora and polar night, the mountain
// overcast) fade by how squarely the camera faces their diorama: left on, they laid a pale sheet with a hard edge over
// the neighbouring title views (mountain ridges washed grey-green, ice aurora over the desert).
inline void fade_spill(const Ctx& c, Prim* first, Prim* last) {
    const float sheet_face = facing_raw(c);
    for (Prim* p = first; p != last; ++p) {
        if (sheet_face < 0.999f && (p->layer == kSkyAlpha || p->layer == kSkyAdd || p->layer == kFogAlpha)) {
            const int n = p->kind == Prim::kSprite ? 1 : p->kind == Prim::kBeam ? 2 : 3;
            float reach = 0.0f;
            for (int k = 0; k < n; ++k) {
                const float d[3] = {p->p[k][0] - c.fr.o[0], p->p[k][1] - c.fr.o[1], p->p[k][2] - c.fr.o[2]};
                const float lr = d[0] * c.fr.r[0] + d[2] * c.fr.r[2], lo = d[0] * c.fr.f[0] + d[2] * c.fr.f[2];
                reach = std::max(reach, std::sqrt(lr * lr + lo * lo) + (p->kind == Prim::kSprite ? p->size[0] : p->kind == Prim::kBeam ? p->size[k] : 0.0f));
            }
            const float w = 1.0f + (sheet_face - 1.0f) * smooth01(kSpillNear, kSpillFar, reach);
            p->rgba[0][3] *= w;
            p->rgba[1][3] *= w;
        }
    }
    const float face = facing(c);
    if (face >= 0.999f) return;
    for (Prim* p = first; p != last; ++p) {
        const int n = p->kind == Prim::kSprite ? 1 : p->kind == Prim::kBeam ? 2 : 3;
        float reach = 0.0f;
        for (int k = 0; k < n; ++k) {
            const float d[3] = {p->p[k][0] - c.fr.o[0], p->p[k][1] - c.fr.o[1], p->p[k][2] - c.fr.o[2]};
            const float lr = d[0] * c.fr.r[0] + d[2] * c.fr.r[2], lo = d[0] * c.fr.f[0] + d[2] * c.fr.f[2];
            reach = std::max(reach, std::sqrt(lr * lr + lo * lo) + (p->kind == Prim::kSprite ? p->size[0] : p->kind == Prim::kBeam ? p->size[k] : 0.0f));
        }
        const float w = spill_atmosphere(*p) ? face : 1.0f + (face - 1.0f) * smooth01(kSpillNear, kSpillFar, reach);
        p->rgba[0][3] *= w;
        p->rgba[1][3] *= w;
    }
}

// ======================================================================================== CASTLE
// Local coordinates (units of the hub model), origin = centroid of the castle mesh (object 0x7F), y relative to it;
// right: looking at the castle from the ring centre; out: away from the centre (behind the castle).
// Measured on the mesh (GDL_HUB_LOG=2 dump, ray cast of the picture): keep block r -0.55..1.15, roof +3.79, front
// o -0.9; turrets: centres (-1.84, o 0.37) r 0.62 and (2.63, 0.09) r 0.55, cone tips (-1.78, 2.86, 0.79) and
// (2.55, 2.63, 0.59); the only windows of the model are the two lattice windows on the turret fronts at
// (-1.81, 0.99, -0.25) and (2.69, 0.90, -0.46); gate r 0.36, y -1.98..-0.65 on the face o -1.35; wings r -4.5..-3.2 and
// 3.4..4.9 up to y 0.2..0.5. The painted sky ring is only 7-10 units behind the castle (radius 36-40 vs 29): sky
// effects stay at o <= +5.5. The rune wheel is at the ring centre (radius about 6.5): nothing is drawn within 9.5 of it.
inline float castle_water_y(float r, float o) { return -5.26f + 0.074f * r - 0.021f * o; }   // fitted to the moat quad 0x155

inline void castle_bat(Ctx& c, const float body[3], const float fwd[3], float size, float flap_phase, float fold, float flash) {
    // a bat silhouette: body, ears, and two membrane wings on three finger struts, scalloped between the fingers
    float up[3] = {0, 1, 0}, side[3] = {fwd[2], 0, -fwd[0]};
    const float sn = std::sqrt(side[0] * side[0] + side[2] * side[2]) + 1e-5f;
    side[0] /= sn; side[2] /= sn;
    const float elev = std::sin(flap_phase) * 0.85f;                // wing elevation (rad)
    const float spread = 1.0f - 0.45f * fold;                       // folded on the upstroke
    const float ce = std::cos(elev), se = std::sin(elev);
    auto P = [&](float x, float y, float z, float out[3]) {         // x: along the wing (side), y: up, z: forward
        for (int k = 0; k < 3; ++k) out[k] = body[k] + (side[k] * x + up[k] * y + fwd[k] * z) * size;
    };
    const float lit = 0.05f + 0.25f * flash;
    const float col[4] = {lit * 0.6f, lit * 0.75f, lit * 1.0f, 0.97f};
    float head[3], neck[3], belly[3], tail[3], earL[3], earR[3];
    P(0, 0.05f, 0.22f, head); P(0, 0.02f, 0.10f, neck); P(0, -0.02f, -0.12f, belly); P(0, 0.0f, -0.30f, tail);
    P(-0.06f, 0.13f, 0.24f, earL); P(0.06f, 0.13f, 0.24f, earR);
    float nl[3], nr[3];
    P(-0.07f, 0.0f, 0.10f, nl); P(0.07f, 0.0f, 0.10f, nr);
    c.tri_world(kSolidAlpha, head, nl, nr, col);
    c.tri_world(kSolidAlpha, nl, nr, belly, col);
    c.tri_world(kSolidAlpha, nl, belly, tail, col);
    c.tri_world(kSolidAlpha, nr, belly, tail, col);
    c.tri_world(kSolidAlpha, head, earL, nl, col);
    c.tri_world(kSolidAlpha, head, earR, nr, col);
    for (int s = -1; s <= 1; s += 2) {
        // wing joints in the wing plane (x out along the span, z fore/aft), then tilted by the elevation
        struct J { float x, z; };
        const J shoulder{0.07f, 0.10f}, wrist{0.42f * spread, 0.16f}, f1{0.95f * spread, 0.10f}, f2{0.86f * spread, -0.12f},
                f3{0.62f * spread, -0.28f}, hip{0.08f, -0.14f};
        // scallops: trailing-edge points between fingers pulled towards the body
        const J s12{0.72f * spread, -0.02f}, s23{0.58f * spread, -0.16f}, s3h{0.30f * spread, -0.20f};
        auto W = [&](const J& j, float out[3]) {
            const float x = j.x * ce, y = j.x * se * (0.8f + 0.2f * fold);
            P(s * x, y + 0.02f, j.z, out);
        };
        float a[3], b[3], d1[3], d2[3], d3[3], h[3], k12[3], k23[3], k3h[3];
        W(shoulder, a); W(wrist, b); W(f1, d1); W(f2, d2); W(f3, d3); W(hip, h); W(s12, k12); W(s23, k23); W(s3h, k3h);
        c.tri_world(kSolidAlpha, a, b, k12, col);
        c.tri_world(kSolidAlpha, b, d1, k12, col);
        c.tri_world(kSolidAlpha, b, k12, d2, col);
        c.tri_world(kSolidAlpha, a, k12, k23, col);
        c.tri_world(kSolidAlpha, k12, d2, k23, col);
        c.tri_world(kSolidAlpha, k23, d3, k3h, col);
        c.tri_world(kSolidAlpha, a, k23, k3h, col);
        c.tri_world(kSolidAlpha, a, k3h, h, col);
        // finger struts: thin darker lines read on the membrane against the moon
        const float strut[4] = {0.01f, 0.0f, 0.02f, 1.0f};
        c.beam_world(kSolidAlpha, b, d1, 0.012f * size, 0.006f * size, strut, strut);
        c.beam_world(kSolidAlpha, b, d2, 0.012f * size, 0.006f * size, strut, strut);
        c.beam_world(kSolidAlpha, b, d3, 0.012f * size, 0.006f * size, strut, strut);
        c.beam_world(kSolidAlpha, a, b, 0.016f * size, 0.012f * size, strut, strut);
    }
}

// A cloth banner on a pole: a grid of segments waving in the wind (travelling wave growing towards the free end),
// shaded across its folds, dark red with gold borders and centre band, swallowtail end. vertical = hangs from a bar.
inline void castle_banner(Ctx& c, const float root[3], float length, float height, int id, bool vertical, float flash, float torch) {
    const float t = c.t;
    constexpr int NX = 12;
    const float rows[] = {0.0f, 0.07f, 0.47f, 0.53f, 0.93f, 1.0f};   // gold trim, red, thin gold band, red, gold trim
    constexpr int NY = 6;
    float grid[NX + 1][NY][3];
    float shade[NX + 1];
    for (int i = 0; i <= NX; ++i) {
        const float u = static_cast<float>(i) / NX;
        const float ph = t * (vertical ? 2.2f : 5.2f) - u * (vertical ? 3.0f : 6.5f) + id * 1.9f;
        const float amp = (vertical ? 0.06f : 0.20f) * u * (0.8f + 0.2f * std::sin(t * 0.9f + id));
        const float wave = std::sin(ph) * amp + std::sin(ph * 2.1f + 1.0f) * amp * 0.3f;
        const float slope = std::cos(ph) * amp * (vertical ? 3.0f : 6.5f);
        shade[i] = std::clamp(0.70f + 0.55f * slope, 0.30f, 1.15f);
        for (int j = 0; j < NY; ++j) {
            float v = rows[j];
            float along = u * length;
            if (i == NX) along -= length * 0.22f * (1.0f - std::fabs(v - 0.5f) * 2.0f);   // swallowtail notch
            for (int k = 0; k < 3; ++k) {
                if (!vertical) {
                    const float droop = -0.10f * u * u + 0.03f * std::sin(t * 3.3f + u * 4.0f + id);
                    grid[i][j][k] = root[k] + c.fr.r[k] * along + c.fr.f[k] * wave + c.fr.u[k] * (droop - v * height * (1.0f - 0.25f * u));
                } else {
                    // hangs down from a bar along r; sways out of the wall plane
                    grid[i][j][k] = root[k] - c.fr.u[k] * along + c.fr.r[k] * ((v - 0.5f) * height + wave * 0.4f) - c.fr.f[k] * (0.04f + wave);
                }
            }
        }
    }
    const float light = 1.0f + 1.6f * flash;
    for (int i = 0; i < NX; ++i) {
        for (int j = 0; j + 1 < NY; ++j) {
            const bool gold = (j == 0 || j == 2 || j == 4);
            const float sh = 0.5f * (shade[i] + shade[i + 1]) * light;
            float col[4];
            if (gold) { col[0] = 0.62f * sh + 0.20f * torch; col[1] = 0.45f * sh + 0.10f * torch; col[2] = 0.10f * sh; }
            else      { col[0] = 0.40f * sh + 0.16f * torch; col[1] = 0.025f * sh + 0.03f * torch; col[2] = 0.04f * sh; }
            for (float& x : col) x = std::min(x, 1.0f);
            col[3] = 1.0f;
            c.tri_world(kSolidAlpha, grid[i][j], grid[i + 1][j], grid[i + 1][j + 1], col);
            c.tri_world(kSolidAlpha, grid[i][j], grid[i + 1][j + 1], grid[i][j + 1], col);
        }
    }
}

inline void castle(Ctx& c) {
    const float t = c.t;
    constexpr float pi = 3.14159265f;
    // ---- lightning: a strike every 5.5..9 s (deterministic), double flicker; the bolt falls beside the castle
    float flash = 0.0f, bolt_x = 0.0f;
    uint32_t bolt_seed = 0;
    {
        const float slot_len = 7.5f;
        const int slot = static_cast<int>(std::floor(t / slot_len));
        for (int s = slot - 1; s <= slot; ++s) {
            const uint32_t ss = static_cast<uint32_t>(s) * 2654435761u + 17u;
            const float at = s * slot_len + 0.6f + rnd(ss, 1) * 5.0f;
            const float dt = t - at;
            if (dt < 0.0f || dt > 0.9f) continue;
            const float e = std::exp(-dt * 9.0f) + 0.75f * std::exp(-std::fabs(dt - 0.16f) * 30.0f) + 0.45f * std::exp(-std::fabs(dt - 0.33f) * 26.0f);
            if (e > flash) {
                flash = std::min(e, 1.4f);
                bolt_x = (rnd(ss, 3) < 0.5f ? -1.0f : 1.0f) * (5.5f + 4.0f * rnd(ss, 2));
                bolt_seed = ss;
            }
        }
    }
    // sheet lightning flickering inside the clouds between strikes
    float sheet = 0.0f, sheet_x = 0.0f, sheet_y = 8.0f;
    {
        const float slot_len = 1.9f;
        const int slot = static_cast<int>(std::floor(t / slot_len));
        const uint32_t ss = static_cast<uint32_t>(slot) * 2246822519u + 5u;
        const float dt = t - (slot * slot_len + rnd(ss, 1) * 1.4f);
        if (dt >= 0.0f && dt < 0.25f && rnd(ss, 4) < 0.7f) {
            sheet = std::exp(-dt * 14.0f) + 0.6f * std::exp(-std::fabs(dt - 0.09f) * 40.0f);
            sheet_x = -14.0f + 28.0f * rnd(ss, 2);
            sheet_y = 5.0f + 7.0f * rnd(ss, 3);
        }
    }
    const float moon[3] = {7.9f, 1.9f, 1.8f};   // in front of the cloud layers, clear of the castle (r > 5) and of the title
    // Everything that reaches out into the sky (moon, halo, rays, cloud deck) fades when a neighbour is in view, so the
    // castle's night never tints the forest or province views (the moon core alone is within kSpillNear of the anchor).
    const float face = facing(c);

    // ---- night sky: the painted hub sky behind the castle is magenta, and a multiply grade cannot turn magenta blue
    //      (its green is too low). A backdrop of flat steel-navy panels just in front of the sky ring (following its
    //      curve, radius ~37 about the ring centre, 4.5 units inside it: the low horizon part of the ring is nearer) turns it into a cold night sky, densest at the top.
    //      Behind the castle only: columns at r -18..18, faded out towards the ends and by facing; about 18600 flat triangles (3 stacked).
    {
        // Flat triangles carry one alpha each, so the ramps (up from the horizon, out towards the column ends) are cut
        // into thin strips (0.25 units: steps of about one 8-bit level, no panel seams) and the flat middle into a few
        // big ones; requested alpha (the glow tile gives about a third, so 3 stacked copies).
        float ys[48], xs[96];
        int nr = 0, nc = 0;
        for (int k = 0; k <= 34; ++k) ys[nr++] = -5.0f + 0.25f * k;                 // ramp -5 .. 3.5
        for (int k = 1; k <= 3; ++k) ys[nr++] = 3.5f + 12.5f * k / 3.0f;            // flat to 16
        for (int k = 0; k <= 40; ++k) xs[nc++] = -18.0f + 0.25f * k;                // end ramp -18 .. -8
        for (int k = 1; k <= 4; ++k) xs[nc++] = -8.0f + 4.0f * k;                   // flat middle
        for (int k = 1; k <= 40; ++k) xs[nc++] = 8.0f + 0.25f * k;                  // end ramp 8 .. 18
        auto ring_o = [](float r) { return std::sqrt(std::max(1.0f, 37.0f * 37.0f - r * r)) - 29.2f - 4.5f; };
        for (int ci = 0; ci + 1 < nc; ++ci) {
            const float r0 = xs[ci], r1 = xs[ci + 1];
            const float end = 1.0f - smooth01(8.0f, 18.0f, std::fabs(0.5f * (r0 + r1)));
            if (end * face <= 0.003f) continue;
            for (int ri = 0; ri + 1 < nr; ++ri) {
                const float al = 0.25f + 0.75f * smooth01(-5.0f, 3.5f, 0.5f * (ys[ri] + ys[ri + 1]));
                float a[3], b[3], d[3], e[3];
                c.fr.at(r0, ys[ri], ring_o(r0), a); c.fr.at(r1, ys[ri], ring_o(r1), b);
                c.fr.at(r1, ys[ri + 1], ring_o(r1), d); c.fr.at(r0, ys[ri + 1], ring_o(r0), e);
                const float col[4] = {0.06f, 0.11f, 0.20f, al * end * face};
                for (int s = 0; s < 3; ++s) { c.tri_world(kSkyAlpha, a, b, d, col); c.tri_world(kSkyAlpha, a, d, e, col); }
            }
        }
        // the moat mirrors that night: a dark steel film just above the water (the island, causeway and banks rise
        // through it), so the reflected magenta goes; moon column and glints are additive on top
        for (int ci = 0; ci < 4; ++ci)
            for (int ri = 0; ri < 3; ++ri) {
                const float r0 = -16.0f + 8.0f * ci, r1 = r0 + 8.0f, o0 = -18.0f + 7.0f * ri, o1 = o0 + 7.0f;
                float a[3], b[3], d[3], e[3];
                c.fr.at(r0, castle_water_y(r0, o0) + 0.06f, o0, a); c.fr.at(r1, castle_water_y(r1, o0) + 0.06f, o0, b);
                c.fr.at(r1, castle_water_y(r1, o1) + 0.06f, o1, d); c.fr.at(r0, castle_water_y(r0, o1) + 0.06f, o1, e);
                const float col[4] = {0.03f, 0.07f, 0.12f, face};
                for (int s = 0; s < 2; ++s) { c.tri_world(kSkyAlpha, a, b, d, col); c.tri_world(kSkyAlpha, a, d, e, col); }
            }
    }
    // ---- storm sky: two layers of rolling slate cloud banks (clusters of three puffs) that darken the painted magenta
    //      sky to a cold night, silver rims towards the moon, lit from inside by the lightning. Kept to 22 clusters of
    //      3 puffs (66 large textured sprites, was 246 plus rim and flash copies): the old deck cost about 5 ms at 1080p.
    {
        struct Layer { float o, speed, alpha, ylo, yhi, size; int n; };
        const Layer layers[] = {{3.7f, 0.35f, 1.0f, 1.5f, 13.0f, 1.45f, 12}, {2.8f, 0.7f, 0.9f, 3.0f, 11.0f, 1.05f, 10}};
        int li = 0;
        for (const Layer& L : layers) {
            for (int i = 0; i < L.n; ++i) {
                const uint32_t sd = 1000u + li * 100u + i;
                const float span = 60.0f;
                const float x = -30.0f + std::fmod(rnd(sd, 1) * span + t * L.speed * (0.7f + 0.6f * rnd(sd, 2)) + span * 8.0f, span);
                const float y = L.ylo + rnd(sd, 3) * (L.yhi - L.ylo);
                const float edge = smooth01(-30.0f, -23.0f, x) * (1.0f - smooth01(23.0f, 30.0f, x)) * smooth01(L.ylo, L.ylo + 2.0f, y);
                if (edge <= 0.01f) continue;
                const float dm = std::hypot(x - moon[0], y - moon[1]);
                const float near_moon = std::max(0.0f, 1.0f - dm / 13.0f);
                const float inner = flash * std::max(0.0f, 1.0f - std::fabs(x - bolt_x) / 14.0f) + sheet * std::max(0.0f, 1.0f - std::hypot(x - sheet_x, y - sheet_y) / 9.0f);
                for (int p = 0; p < 3; ++p) {
                    const float px = x + (rnd(sd, 10 + p) - 0.5f) * 8.0f * L.size;
                    const float py = y + (rnd(sd, 20 + p) - 0.5f) * 2.2f * L.size + 0.25f * std::sin(t * 0.3f + p + i);
                    const float pw = (3.2f + rnd(sd, 30 + p) * 2.6f) * L.size, ph = pw * (0.50f + 0.22f * rnd(sd, 40 + p));
                    const float dk = 0.55f + 0.45f * rnd(sd, 50 + p);
                    const float rot = (rnd(sd, 60 + p) - 0.5f) * 0.5f + 0.02f * std::sin(t * 0.2f + p);
                    const uint32_t var = static_cast<uint32_t>(i * 7 + p * 19 + li * 53);
                    c.vol_cloud(kSkyAlpha, px, py, L.o + 0.12f * p, pw, ph, 0.035f * dk + 0.055f * near_moon, 0.052f * dk + 0.075f * near_moon,
                                0.082f * dk + 0.110f * near_moon, L.alpha * edge * (1.0f - 0.72f * near_moon * near_moon) * face, rot, var);
                    // silver rim on the moon side of the puffs nearest the moon (one per cluster)
                    if (p == 0 && near_moon > 0.22f) {
                        const float dx = (moon[0] - px) / (dm + 1e-3f), dy = (moon[1] - py) / (dm + 1e-3f);
                        c.vol_cloud(kSkyAdd, px + dx * pw * 0.12f, py + dy * ph * 0.12f, L.o - 0.05f, pw * 0.98f, ph * 0.98f, 0.46f, 0.60f, 0.86f,
                                    0.30f * near_moon * edge * face, rot, var);
                    }
                    if (p == 0 && inner > 0.05f)
                        c.vol_cloud(kSkyAdd, px, py, L.o - 0.1f, pw * 1.3f, ph * 1.3f, 0.55f, 0.68f, 1.0f, 0.42f * std::min(inner, 1.2f) * edge * face, rot, var);
                }
            }
            ++li;
        }
    }
    // ---- the moon: a crisp disc (flat tri fan, hard edge), faint maria, a tight cold halo; few slow rays round the keep
    const float pulse = 0.90f + 0.10f * std::sin(t * 0.7f) + 0.05f * std::sin(t * 1.9f + 1.3f);
    const float src[3] = {0.4f, 0.8f, 3.4f};   // backlight behind the keep
    {
        c.sprite(kSkyAdd, moon[0], moon[1], moon[2] + 0.05f, 5.0f, 5.0f, 0.22f, 0.34f, 0.60f, 0.22f * pulse * face);   // wide cold halo
        c.sprite(kSkyAdd, moon[0], moon[1], moon[2] + 0.04f, 2.4f, 2.4f, 0.45f, 0.62f, 0.95f, 0.40f * pulse * face);
        // disc: a 28-segment fan in kSkyAdd (flat colour = hard edge), then a slightly smaller brighter core disc
        const float rad = 1.05f;
        for (int pass = 0; pass < 2; ++pass) {
            const float rr = pass ? rad * 0.93f : rad;
            const float col[4] = {pass ? 0.40f : 0.50f, pass ? 0.42f : 0.58f, pass ? 0.42f : 0.68f, face};
            float ctr[3];
            c.fr.at(moon[0], moon[1], moon[2], ctr);
            constexpr int S = 28;
            for (int s = 0; s < S; ++s) {
                const float a0 = 2.0f * pi * s / S, a1 = 2.0f * pi * (s + 1) / S;
                float p0[3], p1[3];
                c.fr.at(moon[0] + std::cos(a0) * rr, moon[1] + std::sin(a0) * rr, moon[2], p0);
                c.fr.at(moon[0] + std::cos(a1) * rr, moon[1] + std::sin(a1) * rr, moon[2], p1);
                c.tri_world(kSkyAdd, ctr, p0, p1, col);
            }
        }
        // a faint white pass after the grade (kGlowAdd) so the disc reads bone-white rather than graded blue
        {
            float ctr[3];
            c.fr.at(moon[0], moon[1], moon[2] - 0.03f, ctr);
            constexpr int S = 28;
            const float col[4] = {0.95f, 0.95f, 0.88f, 0.30f * face};
            for (int s = 0; s < S; ++s) {
                const float a0 = 2.0f * pi * s / S, a1 = 2.0f * pi * (s + 1) / S;
                float p0[3], p1[3];
                c.fr.at(moon[0] + std::cos(a0) * rad * 0.97f, moon[1] + std::sin(a0) * rad * 0.97f, moon[2] - 0.03f, p0);
                c.fr.at(moon[0] + std::cos(a1) * rad * 0.97f, moon[1] + std::sin(a1) * rad * 0.97f, moon[2] - 0.03f, p1);
                c.tri_world(kGlowAdd, ctr, p0, p1, col);
            }
        }
        // maria: soft grey-blue patches laid over the disc (alpha layer after the additive sky)
        const float maria[][3] = {{-0.30f, 0.25f, 0.34f}, {0.22f, 0.32f, 0.26f}, {0.12f, -0.18f, 0.30f}, {-0.38f, -0.30f, 0.18f}, {0.45f, -0.05f, 0.14f}};
        for (const auto& m : maria)
            c.sprite(kSolidAlpha, moon[0] + m[0], moon[1] + m[1], moon[2] - 0.02f, m[2], m[2] * 0.85f, 0.42f, 0.48f, 0.58f, 0.55f * face);
        // thin living cloud wisps sliding across the moon face
        for (int w = 0; w < 2; ++w) {
            const float u = std::fmod(t * 0.045f + w * 0.5f, 1.0f);
            const float wx = moon[0] - 4.0f + 8.0f * u, wy = moon[1] - 0.5f + 0.9f * w;
            const float a = std::sin(pi * u) * 0.58f * face;
            c.mist(kSolidAlpha, wx, wy, moon[2] - 0.15f, 2.8f, 0.55f, 0.08f, 0.11f, 0.17f, a, 0.05f, 20u + w * 13u);
        }
        // the keep backlit: a narrow cold glow hugging the keep and turret outlines
        c.sprite(kSkyAdd, src[0], src[1] + 1.2f, src[2], 4.5f, 3.2f, 0.25f, 0.38f, 0.70f, 0.22f * pulse * face);
        const float halos[][3] = {{-0.75f, 2.4f, 3.0f}, {1.35f, 2.4f, 3.0f}, {-2.6f, 1.2f, 2.0f}, {3.3f, 1.1f, 1.7f}};
        for (const auto& h : halos) c.sprite(kSkyAdd, h[0], h[1], h[2], 1.2f, 2.4f, 0.30f, 0.45f, 0.80f, 0.14f * pulse * face);
        // a few slow rays leaving the keep sideways and downwards (read round the title): dim, narrow, cold
        const int rays = 14;
        for (int i = 0; i < rays; ++i) {
            const float side = (i % 2) ? 1.0f : -1.0f;
            const float k = static_cast<float>(i / 2) / (rays / 2 - 1);
            const float ang = side * (0.55f + 1.05f * k + 0.04f * std::sin(t * 0.17f + i * 1.7f));
            const float len = 16.0f + 10.0f * rnd(91, i) + 3.0f * std::sin(t * 0.21f + i);
            const float flick = 0.45f + 0.55f * vnoise(t * 0.35f + i * 3.1f, 1234u + i);
            const float a0 = (0.07f + 0.06f * rnd(93, i)) * flick * pulse * (1.0f + 0.8f * flash) * face;
            const float end[3] = {src[0] + std::sin(ang) * len, src[1] + std::cos(ang) * len * 0.55f, 5.2f};
            const float w1 = 0.9f + 1.6f * rnd(95, i);
            const float ca[4] = {0.55f, 0.70f, 1.00f, a0}, cb[4] = {0.20f, 0.32f, 0.70f, 0.0f};
            c.beam(kSkyAdd, src, end, 0.25f, w1, ca, cb);
        }
        // moon shafts slanting down across the sky
        for (int i = 0; i < 4; ++i) {
            const float ang = -2.3f - 0.40f * i + 0.05f * std::sin(t * 0.2f + i);
            const float end[3] = {moon[0] + std::sin(ang) * 20.0f, moon[1] + std::cos(ang) * 13.0f, moon[2] + 0.6f};
            const float ca[4] = {0.50f, 0.65f, 1.0f, 0.06f * pulse * face}, cb[4] = {0.25f, 0.35f, 0.80f, 0.0f};
            c.beam(kSkyAdd, moon, end, 0.5f, 2.6f, ca, cb);
        }
    }
    // ---- strike: clouds flash, the bolt forks down beside the castle (in front of the sky ring, behind the castle)
    if (flash > 0.01f) c.sprite(kSkyAdd, bolt_x * 0.6f, 5.0f, 5.0f, 30.0f, 12.0f, 0.45f, 0.60f, 1.0f, 0.24f * flash * face);
    if (flash > 0.30f) {
        const float a = std::min(1.0f, flash);
        float p[3] = {bolt_x, 10.5f, 2.6f};
        int seg = 0;
        while (p[1] > -4.5f && seg < 20) {
            float q[3] = {p[0] + (rnd(bolt_seed, 100 + seg) - 0.5f) * 2.2f, p[1] - 0.8f - rnd(bolt_seed, 200 + seg) * 0.9f, p[2]};
            const float core[4] = {0.95f, 0.98f, 1.0f, a}, halo[4] = {0.50f, 0.68f, 1.0f, 0.35f * a}, glow[4] = {0.35f, 0.50f, 1.0f, 0.12f * a};
            c.beam(kGlowAdd, p, q, 0.06f, 0.06f, core, core);
            c.beam(kGlowAdd, p, q, 0.35f, 0.35f, halo, halo);
            c.beam(kGlowAdd, p, q, 1.4f, 1.4f, glow, glow);
            if (seg % 3 == 1) {
                float br[3] = {q[0], q[1], q[2]};
                for (int b = 0; b < 3; ++b) {
                    const float nb[3] = {br[0] + (rnd(bolt_seed, 400 + seg * 7 + b) - 0.3f) * 1.6f * (bolt_x > 0 ? 1.0f : -1.0f), br[1] - 0.7f, br[2]};
                    const float bc[4] = {0.80f, 0.90f, 1.0f, 0.7f * a * (1.0f - b * 0.3f)};
                    c.beam(kGlowAdd, br, nb, 0.04f, 0.02f, bc, bc);
                    for (int k = 0; k < 3; ++k) br[k] = nb[k];
                }
            }
            for (int k = 0; k < 3; ++k) p[k] = q[k];
            ++seg;
        }
        c.sprite(kGlowAdd, bolt_x, 10.5f, 2.6f, 3.0f, 2.0f, 0.6f, 0.75f, 1.0f, 0.5f * a);
    }

    // ---- moat & courtyard living mist: swirling moonlit ground fog curling over the water and cliff base
    {
        const float lit = 1.0f + 0.9f * flash;
        for (int i = 0; i < 20; ++i) {
            const float span = 28.0f;
            float x = -14.0f + std::fmod(rnd(7, i) * span + t * (0.14f + 0.08f * (i % 3)) * (i % 2 ? 1.0f : -0.7f) + span * 4.0f, span);
            const float z = -13.5f + rnd(11, i) * 12.5f;
            const float y = castle_water_y(x, z) + 0.25f + 0.22f * (i % 3) + 0.14f * std::sin(t * 0.35f + i);
            const float edge = smooth01(-14.0f, -9.5f, x) * (1.0f - smooth01(9.5f, 14.0f, x));
            const float hw = 3.8f + rnd(13, i) * 3.4f, hh = 0.72f + rnd(17, i) * 0.55f;
            const float breathe = 0.70f + 0.30f * std::sin(t * 0.23f + i * 1.3f);
            c.mist(kFogAlpha, x, y, z, hw, hh, 0.38f * lit, 0.50f * lit, 0.68f * lit, 0.42f * edge * breathe, 0.04f * std::sin(i * 1.7f), static_cast<uint32_t>(i * 11 + 3));
        }
        // higher curling valley wisps drifting slowly past the castle flanks
        for (int i = 0; i < 8; ++i) {
            const float side = (i & 1) ? 1.0f : -1.0f;
            const float x = side * (4.2f + 5.5f * rnd(19, i)) + 0.9f * std::sin(t * 0.14f + i * 1.9f);
            const float y = -3.4f + 2.2f * rnd(23, i) + 0.25f * std::sin(t * 0.26f + i);
            const float z = -8.5f + rnd(29, i) * 7.5f;
            const float breathe = 0.68f + 0.32f * std::sin(t * 0.19f + i * 2.1f);
            c.mist(kFogAlpha, x, y, z, 3.6f + 2.2f * rnd(31, i), 1.05f + 0.55f * rnd(37, i), 0.32f * lit, 0.44f * lit, 0.64f * lit,
                   0.28f * breathe * face, 0.08f * side, static_cast<uint32_t>(90 + i * 13));
        }
        for (int i = 0; i < 10; ++i) {
            const float x = -14.0f + 3.1f * i + 0.8f * std::sin(t * 0.2f + i);
            c.sprite(kFogAlpha, x, -7.4f, -1.0f + 2.0f * std::sin(i * 2.1f), 6.0f, 1.6f, 0.03f, 0.05f, 0.08f, 0.45f);
        }
    }

    // ---- bats: a flock circling the towers, one swooping at a time, a few crossing the moon
    {
        for (int i = 0; i < 16; ++i) {
            const bool moon_bat = i >= 13;
            const float size = (0.65f + 0.6f * rnd(41, i)) * (moon_bat ? 0.8f : 1.0f);
            const float sp = (0.32f + rnd(33, i) * 0.30f) * (i % 4 == 0 ? -1.0f : 1.0f);
            float ph = rnd(35, i) * 2.0f * pi + t * sp;
            float cx, cy, cz, rr;
            if (!moon_bat) {
                rr = 3.8f + rnd(31, i) * 5.5f;
                cy = 1.6f + rnd(37, i) * 4.5f + 0.6f * std::sin(t * 0.8f + i);
                // swoop: every 6 s one bat of the flock dives towards the gate and climbs back (2.2 s)
                const float sw_age = std::fmod(t + 1.3f, 6.0f);
                const bool swooper = static_cast<int>(std::floor((t + 1.3f) / 6.0f)) % 13 == i;
                const float dive = (swooper && sw_age < 2.2f) ? std::sin(pi * sw_age / 2.2f) : 0.0f;
                cy -= dive * 4.0f;
                rr *= 1.0f - 0.45f * dive;
                ph += dive * 0.8f;
                cx = 0.4f + std::cos(ph) * rr;
                cz = 0.8f + std::sin(ph) * rr * 0.7f;
            } else {
                rr = 2.0f + rnd(31, i) * 2.5f;
                cx = moon[0] + std::cos(ph * 1.3f) * rr;
                cy = moon[1] + std::sin(ph * 1.3f) * rr * 0.5f;
                cz = moon[2] - 1.2f;
            }
            float body[3];
            c.fr.at(cx, cy, cz, body);
            const float dx = -std::sin(ph) * sp, dz = std::cos(ph) * sp * 0.7f;
            const float n = std::sqrt(dx * dx + dz * dz) + 1e-4f;
            float fwd[3];
            for (int k = 0; k < 3; ++k) fwd[k] = (c.fr.r[k] * dx + c.fr.f[k] * dz) / n;
            const float fp = t * (11.0f + 4.0f * rnd(39, i)) + i * 1.7f;
            const float fold = 0.5f + 0.5f * std::cos(fp);   // folded while the wings rise
            castle_bat(c, body, fwd, size, fp, fold, flash);
        }
    }

    // ---- banners: pennants streaming from the turret cones and the keep, two long drapes on the keep front
    {
        const float torch = 0.15f + 0.1f * std::sin(t * 9.0f);
        struct Pole { float x, y, z, h, len, height; };
        const Pole poles[] = {{-1.78f, 2.86f, 0.79f, 1.0f, 1.5f, 0.45f}, {2.55f, 2.63f, 0.59f, 1.0f, 1.5f, 0.45f}, {0.30f, 3.79f, 1.0f, 1.5f, 2.0f, 0.6f}};
        int id = 0;
        for (const Pole& pl : poles) {
            float b[3], top[3], root[3];
            c.fr.at(pl.x, pl.y - 0.1f, pl.z, b);
            c.fr.at(pl.x, pl.y + pl.h, pl.z, top);
            c.fr.at(pl.x, pl.y + pl.h - 0.08f, pl.z, root);
            const float pc[4] = {0.08f, 0.06f, 0.07f, 1.0f}, gold[4] = {0.75f, 0.55f, 0.15f, 1.0f};
            c.beam_world(kSolidAlpha, b, top, 0.035f, 0.025f, pc, pc);
            c.sprite_world(kSolidAlpha, top, 0.07f, 0.07f, gold);
            castle_banner(c, root, pl.len, pl.height, id++, false, flash, 0.0f);
        }
        // drapes hanging from the keep roof on its front face
        for (int d = 0; d < 2; ++d) {
            float root[3];
            c.fr.at(d == 0 ? -0.15f : 0.75f, 3.55f, -0.98f, root);
            castle_banner(c, root, 1.9f, 0.42f, 10 + d, true, flash, torch);
        }
    }

    // ---- warm light: gate, torches, the two turret windows, causeway lanterns; light spills on stone and road
    auto flicker = [&](int i) { return 0.72f + 0.18f * vnoise(t * 7.0f + i * 13.0f, 501u + i) + 0.10f * std::sin(t * 23.0f + i * 5.0f); };
    {
        const float fg = flicker(0);
        c.sprite(kGlowAdd, 0.36f, -1.3f, -1.55f, 3.2f, 2.4f, 1.0f, 0.36f, 0.06f, 0.20f * fg);   // firelight spilling over the gate stones
        c.sprite(kGlowAdd, 0.36f, -1.45f, -1.5f, 0.75f, 0.9f, 1.0f, 0.58f, 0.20f, 0.55f * fg);
        c.sprite(kGlowAdd, 0.36f, -1.7f, -1.5f, 0.30f, 0.38f, 1.0f, 0.88f, 0.55f, 0.70f * fg);
        const float torch[][3] = {{-0.62f, -0.95f, -1.55f}, {1.34f, -0.95f, -1.55f}, {-3.55f, -1.2f, -0.75f}, {4.35f, -1.3f, -0.7f}};
        for (int i = 0; i < 4; ++i) {
            const float fl = flicker(i + 1);
            // warm pool on the wall behind, glow, then the fire itself: a hot white-yellow core and three orange tongues
            // licking upwards (each its own flicker and sway), sparks flicking off the top
            c.sprite(kGlowAdd, torch[i][0], torch[i][1] + 0.4f, torch[i][2] + 0.25f, 2.4f, 2.1f, 1.0f, 0.32f, 0.05f, 0.13f * fl);
            c.sprite(kGlowAdd, torch[i][0], torch[i][1] + 0.1f, torch[i][2], 1.1f, 1.2f, 1.0f, 0.40f, 0.08f, 0.30f * fl);
            for (int k = 0; k < 3; ++k) {
                const float ph = t * (13.0f + 3.0f * k) + i * 2.3f + k * 2.1f;
                const float h = 0.20f + 0.10f * vnoise(t * 9.0f + k * 7.0f + i * 3.0f, 777u + i * 5u + k);
                const float sx = 0.035f * std::sin(ph) + (k - 1) * 0.045f;
                c.sprite(kGlowAdd, torch[i][0] + sx, torch[i][1] + 0.08f + h * 0.55f, torch[i][2], 0.07f, h * 0.65f, 1.0f, 0.48f + 0.10f * k, 0.10f, 0.85f * fl,
                         0.15f * std::sin(ph * 0.7f) - (k - 1) * 0.18f);
            }
            c.sprite(kGlowAdd, torch[i][0], torch[i][1] + 0.08f, torch[i][2], 0.10f, 0.16f, 1.0f, 0.86f, 0.45f, 1.0f);
            c.sprite(kGlowAdd, torch[i][0], torch[i][1] + 0.05f, torch[i][2], 0.05f, 0.08f, 1.0f, 1.0f, 0.90f, 1.0f);
            for (int k = 0; k < 3; ++k) {
                const float u = std::fmod(t * (1.1f + 0.3f * k) + rnd(i, k), 1.0f);
                c.sprite(kGlowAdd, torch[i][0] + 0.12f * std::sin(t * 3.0f + k * 2.0f + i) * u, torch[i][1] + 0.25f + u * 0.9f, torch[i][2], 0.025f, 0.025f,
                         1.0f, 0.70f, 0.25f, 0.9f * (1.0f - u));
            }
        }
        const float win[][3] = {{-1.81f, 0.99f, -0.30f}, {2.69f, 0.90f, -0.51f}};   // measured lattice windows
        for (int i = 0; i < 2; ++i) {
            const float fl = flicker(10 + i);
            c.sprite(kGlowAdd, win[i][0], win[i][1], win[i][2], 0.85f, 0.85f, 1.0f, 0.42f, 0.08f, 0.26f * fl);
            c.sprite(kGlowAdd, win[i][0], win[i][1] - 0.02f, win[i][2], 0.20f, 0.17f, 1.0f, 0.70f, 0.30f, 0.75f * fl);
        }
        struct RoadPt { float o, rgt, y; };
        const RoadPt road[] = {{-24.0f, 0.4f, -4.9f}, {-17.0f, 0.1f, -4.8f}, {-12.0f, -0.9f, -4.6f}, {-8.0f, -2.2f, -4.2f}, {-5.0f, -1.4f, -3.3f}, {-3.0f, -0.3f, -2.6f}};
        auto road_at = [&](float o, float& rgt, float& y) {
            for (int i = 0; i + 1 < 6; ++i) {
                if (o <= road[i + 1].o || i == 4) {
                    const float s = std::clamp((o - road[i].o) / (road[i + 1].o - road[i].o), 0.0f, 1.0f);
                    rgt = road[i].rgt + (road[i + 1].rgt - road[i].rgt) * s;
                    y = road[i].y + (road[i + 1].y - road[i].y) * s;
                    return;
                }
            }
        };
        for (int i = 0; i < 6; ++i) {
            const float o = -16.5f + i * 2.6f;
            float rgt, y;
            road_at(o, rgt, y);
            const float lx = rgt + ((i % 2) ? 1.5f : -1.5f);
            const float fl = flicker(30 + i);
            float postb[3], postt[3];
            c.fr.at(lx, y - 0.1f, o, postb);
            c.fr.at(lx, y + 0.75f, o, postt);
            const float pc[4] = {0.06f, 0.05f, 0.06f, 1.0f};
            c.beam_world(kSolidAlpha, postb, postt, 0.05f, 0.04f, pc, pc);
            c.sprite(kGlowAdd, lx, y + 0.1f, o, 2.4f, 0.9f, 1.0f, 0.45f, 0.12f, 0.18f * fl);
            c.sprite(kGlowAdd, lx, y + 0.85f, o, 0.9f, 0.9f, 1.0f, 0.50f, 0.16f, 0.30f * fl);
            c.sprite(kGlowAdd, lx, y + 0.85f, o, 0.13f, 0.17f, 1.0f, 0.88f, 0.55f, 1.0f);
        }
    }

    // ---- moon rim light on the moon-side edges of the keep, turrets and right wing
    {
        const float rim = (0.30f + 0.10f * std::sin(t * 0.7f)) * (1.0f + 1.5f * flash);
        struct Edge { float x, y0, y1, z; };
        const Edge edges[] = {{1.15f, 1.1f, 3.79f, -0.95f}, {-1.24f, -0.1f, 2.0f, 0.15f}, {3.16f, -0.2f, 1.95f, -0.15f}, {4.88f, -2.1f, 0.12f, -0.55f}, {2.1f, -0.75f, 0.85f, -0.95f}};
        for (const Edge& e : edges) {
            const float a[3] = {e.x, e.y0, e.z}, b[3] = {e.x, e.y1, e.z};
            const float ca[4] = {0.45f, 0.62f, 1.0f, 0.0f}, cb[4] = {0.62f, 0.78f, 1.0f, rim};
            c.beam(kGlowAdd, a, b, 0.05f, 0.05f, ca, cb);
        }
        const float ta[3] = {-0.55f, 3.81f, -0.92f}, tb[3] = {1.15f, 3.81f, -0.92f};
        const float ca[4] = {0.45f, 0.62f, 1.0f, rim * 0.4f}, cb[4] = {0.62f, 0.78f, 1.0f, rim};
        c.beam(kGlowAdd, ta, tb, 0.05f, 0.05f, ca, cb);
    }

    // ---- moat: a long broken moon column, torch and lantern reflections, glints
    {
        for (int i = 0; i < 18; ++i) {
            const float z = -14.0f + i * 0.8f;
            const float x = moon[0] * (0.25f + 0.035f * i) + 0.35f * std::sin(t * 1.3f + i * 1.7f);
            const float a = (0.30f + 0.25f * std::sin(t * 2.3f + i * 1.9f)) * (1.0f + 1.2f * flash);
            c.sprite(kGlowAdd, x, castle_water_y(x, z) + 0.12f, z, 1.9f - i * 0.06f, 0.07f, 0.70f, 0.84f, 1.0f, a);
        }
        const float warm[][2] = {{0.36f, -9.0f}, {-1.2f, -11.0f}, {1.6f, -12.5f}, {-3.0f, -13.0f}};
        for (int w = 0; w < 4; ++w)
            for (int i = 0; i < 5; ++i) {
                const float x = warm[w][0] + 0.25f * std::sin(t * 2.0f + i * 2.3f + w);
                const float z = warm[w][1] - i * 0.55f;
                const float a = 0.22f * (0.6f + 0.4f * std::sin(t * 3.1f + i + w)) * (1.0f - i * 0.15f);
                c.sprite(kGlowAdd, x, castle_water_y(x, z) + 0.12f, z, 0.55f - i * 0.05f, 0.06f, 1.0f, 0.55f, 0.18f, a);
            }
        for (int i = 0; i < 26; ++i) {
            const float x = -12.0f + rnd(51, i) * 24.0f;
            const float z = -14.0f + rnd(53, i) * 10.0f;
            const float shim = std::max(0.0f, std::sin(t * (1.3f + rnd(55, i)) + i * 2.7f));
            const float a = 0.30f * shim * shim * (1.0f + 1.5f * flash);
            c.sprite(kGlowAdd, x, castle_water_y(x, z) + 0.12f, z, 0.9f + rnd(57, i) * 1.4f, 0.05f, 0.55f, 0.72f, 1.0f, a);
        }
    }

    // ---- drizzle: fine slanted streaks catching the light, and embers rising round the castle
    {
        for (int i = 0; i < 140; ++i) {
            const float fall = 9.0f + rnd(71, i) * 3.0f;
            const float u = std::fmod(t * fall / 16.0f + rnd(73, i), 1.0f);
            const float x = -11.0f + rnd(75, i) * 22.0f - u * 1.6f;
            const float z = -12.0f + rnd(77, i) * 15.0f;
            const float y = 10.0f - u * 16.0f;
            const float a[3] = {x, y, z}, b[3] = {x + 0.12f, y + 0.75f, z};
            const float alpha = 0.16f * (1.0f + 1.5f * flash) * std::sin(pi * u) * face;   // the rain stays home (province view)
            const float ca[4] = {0.60f, 0.72f, 0.92f, alpha}, cb[4] = {0.60f, 0.72f, 0.92f, 0.0f};
            c.beam(kGlowAdd, a, b, 0.012f, 0.012f, ca, cb);
        }
        for (int i = 0; i < 60; ++i) {
            const float life = 6.0f + rnd(61, i) * 6.0f;
            const float u = std::fmod(t / life + rnd(63, i), 1.0f);
            const float x = -9.0f + rnd(65, i) * 18.0f + 0.8f * std::sin(t * 0.7f + i);
            const float z = -8.0f + rnd(67, i) * 12.0f + 0.5f * std::cos(t * 0.5f + i);
            const float y = -5.0f + u * 11.0f;
            const bool ember = (i % 3) != 0;
            const float a = std::sin(pi * u) * (ember ? 0.85f : 0.35f) * (0.6f + 0.4f * std::sin(t * 9.0f + i * 3.0f));
            if (ember) c.sprite(kGlowAdd, x, y, z, 0.06f, 0.06f, 1.0f, 0.55f, 0.18f, a);
            else       c.sprite(kGlowAdd, x, y, z, 0.07f, 0.07f, 0.55f, 0.70f, 1.0f, 0.6f * a);
        }
    }

    // ---- grade: cold steel-blue moonlit night (red pulled well down, so the painted magenta sky turns slate), deep
    //      vignette; the torches, windows and moon core are additive after the grade and stay warm / white. Flashes lift it.
    const float lift = 0.12f * flash + 0.04f * sheet;
    const float cen[3] = {0.42f + lift, 0.64f + lift, 0.92f}, edg[3] = {0.07f + lift, 0.13f + lift, 0.27f + lift};   // display effect about m^0.6 (the grade multiplies linear colour)
    set_grade(c, cen, edg);
}

} // namespace gdl::scene_render::realm_hub

// ======================================================================================== per-realm headers
// Each opens gdl::scene_render::realm_hub itself (realm-local helpers in a nested namespace) and uses Ctx, set_grade
// and the helpers above; fp_helpers.h first (forest and province use it).
#include "realm_hub/fp_helpers.h"
#include "realm_hub/forest.h"
#include "realm_hub/province.h"
#include "realm_hub/ice.h"
#include "realm_hub/sky.h"
#include "realm_hub/dream.h"
#include "realm_hub/battlefield.h"
#include "realm_hub/mountain.h"
#include "realm_hub/desert.h"

// ======================================================================================== realms
namespace gdl::scene_render::realm_hub {
struct RealmSpec {
    int realm;               // autoplay realm id (1 castle, 2 mountain, 3 desert, 4 forest, 7 province, 9 ice, 10 dream, 11 sky)
    uint16_t anchor;         // object index (obj_id & 0xFFFF) of the diorama's main mesh in model 9
    void (*build)(Ctx&);
};
inline const RealmSpec kRealms[] = {
    {1, 0x007F, castle},
    {4, 0x00E3, forest},
    {7, 0x0093, province},
    {9, 0x0125, ice_hub::build},
    {11, 0x0101, sky_hub::build},
    {10, 0x0099, dream},
    {8, 0x00E4, battlefield},
    {2, 0x007E, mountain},
    {3, 0x01A3, desert},
};

// Builds the effects for one frame. get_mesh(object) returns the object's mesh (or null); the anchor centroid is
// computed once per object index from its object-space vertices.
template <class GetMesh>
inline void build(const gdl::scene::SceneFrame& f, const gdl::scene::ViewState& v, GetMesh get_mesh, HubFx& out) {
    out.prims.clear();
    out.grade = Grade{};
    static std::unordered_map<uint32_t, std::array<float, 3>> centroid_cache;
    float eye[3], ahead[3];
    const float zero[3] = {0, 0, 0}, one[3] = {0, 0, 1};
    gdl::scene::mat_xform(v.cam_matrix, zero, eye);
    gdl::scene::mat_xform(v.cam_matrix, one, ahead);
    float fwd[3] = {ahead[0] - eye[0], ahead[1] - eye[1], ahead[2] - eye[2]};
    {
        const float n = std::sqrt(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]) + 1e-6f;
        for (float& x : fwd) x /= n;
    }
    // GDL_HUB_LOG=3: every model-9 object once per frame: index, world centroid (ring centre = origin), horizontal radius
    if (const char* e = std::getenv("GDL_HUB_LOG"); e && std::atoi(e) == 3) {
        for (const auto& ob : f.objects) {
            if ((ob.obj_id >> 16) != 9u) continue;
            const auto* g = get_mesh(ob);
            if (!g || g->pos.size() < 3) continue;
            const auto w = gdl::scene::mat_concat(v.cam_matrix, ob.model_view);
            const size_t n = g->pos.size() / 3;
            float c[3] = {0, 0, 0}, rmax = 0, ymin = 1e9f, ymax = -1e9f;
            std::vector<float> wp(n * 3);
            for (size_t i = 0; i < n; ++i) { gdl::scene::mat_xform(w, &g->pos[i * 3], &wp[i * 3]); for (int k = 0; k < 3; ++k) c[k] += wp[i * 3 + k]; }
            for (float& x : c) x /= static_cast<float>(n);
            for (size_t i = 0; i < n; ++i) {
                rmax = std::max(rmax, std::sqrt(wp[i * 3] * wp[i * 3] + wp[i * 3 + 2] * wp[i * 3 + 2]));
                ymin = std::min(ymin, wp[i * 3 + 1]); ymax = std::max(ymax, wp[i * 3 + 1]);
            }
            std::fprintf(stderr, "HUBOBJ t %.3f idx %04X verts %zu c %.2f %.2f %.2f hr %.2f rmax %.2f y %.2f..%.2f m %.3f %.3f tex %X tris %zu type %d\n",
                         f.state.game_time, ob.obj_id & 0xFFFFu, n, c[0], c[1], c[2], std::sqrt(c[0] * c[0] + c[2] * c[2]), rmax, ymin, ymax, w[0],
                         w[2], g->tris.empty() ? 0u : g->tris[0].tex, g->tris.size(), g->mesh_type);
        }
    }
    static const unsigned skip_mask = [] { const char* e = std::getenv("GDL_HUB_SKIP"); return e && *e ? static_cast<unsigned>(std::strtoul(e, nullptr, 0)) : 0u; }();   // diagnostic: bit = realm id
    for (const RealmSpec& spec : kRealms) {
        if (skip_mask & (1u << spec.realm)) continue;
        for (const auto& ob : f.objects) {
            if ((ob.obj_id >> 16) != 9u || (ob.obj_id & 0xFFFFu) != spec.anchor) continue;
            auto it = centroid_cache.find(ob.lodrec ^ (static_cast<uint32_t>(spec.anchor) << 20));
            if (it == centroid_cache.end()) {
                const auto* g = get_mesh(ob);
                if (!g || g->pos.size() < 3) break;
                std::array<float, 3> c{0, 0, 0};
                const size_t n = g->pos.size() / 3;
                for (size_t i = 0; i < n; ++i) for (int k = 0; k < 3; ++k) c[k] += g->pos[i * 3 + k];
                for (float& x : c) x /= static_cast<float>(n);
                it = centroid_cache.emplace(ob.lodrec ^ (static_cast<uint32_t>(spec.anchor) << 20), c).first;
            }
            const auto w = gdl::scene::mat_concat(v.cam_matrix, ob.model_view);
            Ctx c{out};
            gdl::scene::mat_xform(w, it->second.data(), c.fr.o);
            const float len = std::sqrt(c.fr.o[0] * c.fr.o[0] + c.fr.o[2] * c.fr.o[2]);
            if (len < 1e-3f) break;
            const float fx = c.fr.o[0] / len, fz = c.fr.o[2] / len;
            c.fr.f[0] = fx; c.fr.f[1] = 0; c.fr.f[2] = fz;
            c.fr.r[0] = fz; c.fr.r[1] = 0; c.fr.r[2] = -fx;
            c.fr.u[0] = 0; c.fr.u[1] = 1; c.fr.u[2] = 0;
            c.t = f.state.game_time;
            for (int k = 0; k < 3; ++k) { c.eye[k] = eye[k]; c.fwd[k] = fwd[k]; }
            float d[3] = {c.fr.o[0] - eye[0], c.fr.o[1] - eye[1], c.fr.o[2] - eye[2]};
            const float dn = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-6f;
            const float dotv = (d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2]) / dn;
            c.view = smooth01(0.90f, 0.985f, dotv);
            c.seed = static_cast<uint32_t>(spec.realm) * 7919u + 1u;
            const size_t first = out.prims.size();
            spec.build(c);
            // nothing inside the rune wheel at the ring centre (its cut-out stone edges would show light behind them)
            out.prims.erase(std::remove_if(out.prims.begin() + static_cast<std::ptrdiff_t>(first), out.prims.end(), [](const Prim& p) {
                const int n = p.kind == Prim::kSprite ? 1 : p.kind == Prim::kBeam ? 2 : 3;
                for (int k = 0; k < n; ++k)
                    if (p.p[k][0] * p.p[k][0] + p.p[k][2] * p.p[k][2] < 9.5f * 9.5f) return true;
                return p.kind == Prim::kSprite && p.p[0][0] * p.p[0][0] + p.p[0][2] * p.p[0][2] < (9.5f + p.size[0]) * (9.5f + p.size[0]);
            }), out.prims.end());
            fade_spill(c, out.prims.data() + first, out.prims.data() + out.prims.size());
            out.prims.erase(std::remove_if(out.prims.begin() + static_cast<std::ptrdiff_t>(first), out.prims.end(), [](const Prim& p) {
                return p.rgba[0][3] <= 0.003f && (p.kind != Prim::kBeam || p.rgba[1][3] <= 0.003f);
            }), out.prims.end());
            static const bool log = std::getenv("GDL_HUB_LOG") != nullptr;
            if (log) std::fprintf(stderr, "HUBFX realm %d t %.3f anchor %.2f %.2f %.2f lod %08X centred %.3f dot %.4f prims %zu\n", spec.realm, c.t,
                                  c.fr.o[0], c.fr.o[1], c.fr.o[2], ob.lodrec, c.view, dotv, out.prims.size());
            // GDL_HUB_LOG=2: the anchor mesh once, local frame and view space (to measure windows and edges)
            static bool dumped = false;
            if (log && !dumped && std::atoi(std::getenv("GDL_HUB_LOG")) == 2) {
                dumped = true;
                std::fprintf(stderr, "HUBVIEW xs %.4f ys %.4f xc %.4f yc %.4f\n", v.xscale, v.yscale, v.xcenter, v.ycenter);
                if (const auto* g = get_mesh(ob)) {
                    for (size_t i = 0; i + 2 < g->pos.size(); i += 3) {
                        float wp[3], vp[3];
                        gdl::scene::mat_xform(w, &g->pos[i], wp);
                        gdl::scene::mat_xform(ob.model_view, &g->pos[i], vp);
                        const float dp[3] = {wp[0] - c.fr.o[0], wp[1] - c.fr.o[1], wp[2] - c.fr.o[2]};
                        std::fprintf(stderr, "HUBL %.3f %.3f %.3f  %.3f %.3f %.3f\n", dp[0] * c.fr.r[0] + dp[2] * c.fr.r[2], dp[1],
                                     dp[0] * c.fr.f[0] + dp[2] * c.fr.f[2], vp[0], vp[1], vp[2]);
                    }
                }
            }
            break;
        }
    }
}

// ---- Stage-select boss keys: the realm's 3D key model (pickup pack record BOSSKEY@<letter>) in place of its key card ----
// MapScreenStart (src/ui/character_select_map2.c) hangs eight nodes "RUNE_ONXS<c>_KEY" (CS_LEVEL_NODES 0x802017F0,
// c = the hub table's letter, CS_LEVELS 0x80155850 + i * 0x24 + 4) below the map root that also holds the twelve rune
// stones, and hides each one (node flag 1) unless the players hold that realm's passport bit (its boss beaten). Each
// node draws one flat two-triangle type-12 card of model 9 (objects 0x1D..0x24, one 64x128 /worldsel key picture:
// records 37, 55, 60, 63, 65, 294, 312, 440) lying in the wheel's plane, its bow pointing out from the wheel centre,
// so the card turns with the wheel as the stage selection scrolls. Gate: GDL_SCENE_PROPS (the pickup-models option)
// and GDL_HUB_KEYS (default 1; 0 keeps the arcade cards).
inline constexpr uint32_t kHubLevelNodes = 0x802017F0u, kHubLevels = 0x80155850u;
inline bool hub_keys_enabled() {
    static const bool on = [] { const char* e = std::getenv("GDL_HUB_KEYS"); return !(e && *e == '0'); }();
    return on;
}
// Turning angle of the stage-select keys at game time t: the model's own spin rate, else one turn in about four seconds.
// Each realm starts at its own phase (golden-angle steps), so the keys on the wheel are never all edge-on at once.
inline float hub_key_angle(float spin, float t, char letter) {
    return (spin > 0.05f ? spin : 1.6f) * t + 2.3999632f * static_cast<float>(letter - 'A');
}
// The realm letter of a stage-select key card ('A' castle .. 'K' sky), 0 for any other draw.
template <class Ram>
inline char hub_key_letter(const Ram& ram, const gdl::scene::SceneObject& o) {
    if ((o.obj_id >> 16) != 9u || !ram.ok(kHubLevelNodes, 32) || !ram.ok(kHubLevels, 8 * 0x24)) return 0;
    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t n = ram.u32(kHubLevelNodes + i * 4u);
        if (!n || (n != o.node && n != o.parent)) continue;
        // the node name's letter (+4: C D F I L M N P) is the worldsel model's own; the realm is the entry's level id (+0)
        const int32_t realm = static_cast<int32_t>(ram.u32(kHubLevels + i * 0x24u));
        return realm >= 1 && realm <= 26 ? static_cast<char>('A' + realm - 1) : 0;
    }
    return 0;
}
// Rows of each realm's 64x128 /worldsel key picture that hold the key (alpha > 32), as top / bottom fractions of the
// card from its top edge (measured on build/hdtex_full/originals: A 17..105, B 6..117, C 6..117, D 12..117, G 6..120,
// I 14..116, J 11..116, K 9..110 of 128 rows).
inline bool hub_key_rows(char letter, float& top, float& bottom) {
    switch (letter) {
    case 'A': top = 17.0f; bottom = 106.0f; break;
    case 'B': case 'C': top = 6.0f; bottom = 118.0f; break;
    case 'D': top = 12.0f; bottom = 118.0f; break;
    case 'G': top = 6.0f; bottom = 121.0f; break;
    case 'I': top = 14.0f; bottom = 117.0f; break;
    case 'J': top = 11.0f; bottom = 117.0f; break;
    case 'K': top = 9.0f; bottom = 111.0f; break;
    default: top = 0.0f; bottom = 128.0f; return false;
    }
    top /= 128.0f; bottom /= 128.0f;
    return true;
}
// World matrix of the key model (normalised: height 1, base at y = 0, picture side -z) on its card: up = the picture's
// up (texture v falling), exactly as tall as the key in the card's picture (hub_key_rows) and standing on that key's
// lower edge, so it covers what the picture covered; centred across the card, its picture side towards the camera, in
// the card's plane; it turns about the picture's up axis by `angle`, the near side moving to the picture's right (as
// the arcade boss-key flipbooks turn). False when the card has no usable picture frame.
template <class Mesh>
inline bool hub_key_world(const Mesh& g, const gdl::scene::Mat34& w, const gdl::scene::Mat34& cam, char letter, float angle,
                          gdl::scene::Mat34& out) {
    const size_t n = std::min(g.vertex_count(), g.uv.size() / 2);
    if (n < 3 || g.pos.size() < n * 3) return false;
    std::vector<float> p(n * 3);
    float m[3] = {0, 0, 0}, mu = 0, mv = 0;
    for (size_t i = 0; i < n; ++i) {
        gdl::scene::mat_xform(w, &g.pos[i * 3], &p[i * 3]);
        for (int k = 0; k < 3; ++k) m[k] += p[i * 3 + k];
        mu += g.uv[i * 2]; mv += g.uv[i * 2 + 1];
    }
    for (float& x : m) x /= static_cast<float>(n);
    mu /= static_cast<float>(n); mv /= static_cast<float>(n);
    float r[3] = {0, 0, 0}, up[3] = {0, 0, 0};
    for (size_t i = 0; i < n; ++i)
        for (int k = 0; k < 3; ++k) {
            const float d = p[i * 3 + k] - m[k];
            r[k] += d * (g.uv[i * 2] - mu);
            up[k] -= d * (g.uv[i * 2 + 1] - mv);
        }
    auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    auto unit = [&](float* a) { const float l = std::sqrt(dot(a, a)); if (!(l > 1e-6f)) return false; for (int k = 0; k < 3; ++k) a[k] /= l; return true; };
    if (!unit(up)) return false;
    const float ru = dot(r, up);
    for (int k = 0; k < 3; ++k) r[k] -= ru * up[k];
    if (!unit(r)) return false;
    float lo = 1e30f, hi = -1e30f, rlo = 1e30f, rhi = -1e30f;
    for (size_t i = 0; i < n; ++i) {
        const float d[3] = {p[i * 3] - m[0], p[i * 3 + 1] - m[1], p[i * 3 + 2] - m[2]};
        lo = std::min(lo, dot(d, up)); hi = std::max(hi, dot(d, up));
        rlo = std::min(rlo, dot(d, r)); rhi = std::max(rhi, dot(d, r));
    }
    if (!(hi > lo)) return false;
    // z: away from the camera (the model's picture side, -z, faces it); x completes a right-handed frame (x = y cross z)
    float z[3] = {r[1] * up[2] - r[2] * up[1], r[2] * up[0] - r[0] * up[2], r[0] * up[1] - r[1] * up[0]};
    const float toward[3] = {cam[9] - m[0], cam[10] - m[1], cam[11] - m[2]};
    if (dot(z, toward) > 0.0f) for (float& c : z) c = -c;
    const float x[3] = {up[1] * z[2] - up[2] * z[1], up[2] * z[0] - up[0] * z[2], up[0] * z[1] - up[1] * z[0]};
    // the near side (-z) goes towards -x as the angle grows: turn the other way when x is the picture's right
    const float a = dot(x, r) > 0.0f ? -angle : angle;
    float top = 0.0f, bottom = 1.0f;
    hub_key_rows(letter, top, bottom);
    const float c = std::cos(a), s = std::sin(a), size = (hi - lo) * (bottom - top), base = lo + (hi - lo) * (1.0f - bottom);
    for (int k = 0; k < 3; ++k) {
        out[k] = (c * x[k] - s * z[k]) * size;
        out[3 + k] = up[k] * size;
        out[6 + k] = (s * x[k] + c * z[k]) * size;
        out[9 + k] = m[k] + up[k] * base + r[k] * 0.5f * (rlo + rhi);
    }
    return true;
}

} // namespace gdl::scene_render::realm_hub
