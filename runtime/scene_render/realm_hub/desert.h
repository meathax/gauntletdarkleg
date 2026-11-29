#pragma once
// Realm-select hub, DESERT diorama (autoplay realm 3, anchor object 0x1A3 of model 9: the dune slab): three gold
// pyramids under a blazing sun, the blue capstone beam rising from the great pyramid.
// Included by scene_realm_hub_fx.h after its helpers (Ctx, layers, rnd, vnoise, smooth01); renderer-only, a pure
// function of game time.
//
// Local frame (units of the hub model), origin = centroid of object 0x1A3, y relative to it; right = looking at the
// diorama from the ring centre; out = away from the centre. Measured on a recorded hub (scene record, 2026-11-26):
// pyramid faces are objects 0xB1..0xB6 (front faces only), the beam card 0xB7 rises from the great pyramid's flat top
// (0, 6.2, 6.15) to y 15.1; the dune slab is y -0.6 at the front (out -3), rising to crests y 1..1.9 at out 1..3; the
// sky ring is 6.6..10 units behind the origin, so the sun hangs at out 6.

namespace gdl::scene_render::realm_hub {
namespace desert_fx {

struct V3 { float x, y, z; };
// a face of a pyramid as a quad (a triangle repeats its apex): top a0..a1, foot b0..b1; a0 -> b0 is the front arris.
// lit = turned to the sun (the painted faces are lit from the right, and the sun is put there)
struct Face { V3 a0, a1, b0, b1; bool lit; };
inline constexpr Face kFaces[] = {
    {{-4.98f, 4.09f, 5.52f}, {-4.98f, 4.09f, 5.52f}, {-6.12f, 0.16f, 2.09f}, {-9.04f, -0.91f, 5.50f}, false},   // 0xB2 small left pyramid, left
    {{-4.98f, 4.09f, 5.52f}, {-4.98f, 4.09f, 5.52f}, {-6.12f, 0.16f, 2.09f}, {-1.40f, -0.23f, 3.48f}, true},    // 0xB1 its front-right face
    {{-0.69f, 6.19f, 6.02f}, {-0.69f, 6.19f, 6.02f}, {-0.90f, -0.08f, 3.30f}, {-4.94f, -1.25f, 6.85f}, false},  // 0xB4 great pyramid, left
    {{-0.69f, 6.19f, 6.02f}, {0.55f, 6.23f, 6.11f}, {-0.90f, -0.08f, 3.30f}, {5.99f, -1.53f, 6.42f}, true},     // 0xB3 its right face
    {{5.78f, 2.52f, 4.54f}, {5.78f, 2.52f, 4.54f}, {5.01f, -0.17f, 2.20f}, {3.01f, -0.90f, 4.53f}, false},      // 0xB5 small right pyramid, left
    {{5.78f, 2.52f, 4.54f}, {5.78f, 2.52f, 4.54f}, {5.01f, -0.17f, 2.20f}, {8.98f, -1.05f, 3.66f}, true},       // 0xB6 its right face
};
constexpr int kFaceN = sizeof(kFaces) / sizeof(kFaces[0]);
inline constexpr V3 kApex[3] = {{-4.98f, 4.09f, 5.52f}, {-0.07f, 6.25f, 6.07f}, {5.78f, 2.52f, 4.54f}};
inline constexpr V3 kCap = {0.0f, 6.22f, 6.15f};   // the beam's foot on the great pyramid
inline constexpr V3 kSun = {7.4f, 6.8f, 6.0f};   // upper right, beside the realm name, where the painted faces are lit from

inline V3 lerp3(const V3& a, const V3& b, float s);
// point on a face: u across (a0/b0 side 0 .. a1/b1 side 1), v down (top 0 .. foot 1)
inline V3 face_at(const Face& f, float u, float v);
inline V3 lerp3(const V3& a, const V3& b, float s) { return {a.x + (b.x - a.x) * s, a.y + (b.y - a.y) * s, a.z + (b.z - a.z) * s}; }
// rough height of the dune slab at a given out coordinate (measured, ±0.3)
inline float sand_y(float z) {
    const float zs[] = {-30.0f, -3.0f, -1.0f, 0.0f, 1.0f, 2.0f, 3.0f, 9.0f}, ys[] = {-1.6f, -0.6f, -0.45f, -0.1f, 0.4f, 1.2f, 1.4f, 1.4f};
    for (int i = 0; i + 1 < 8; ++i)
        if (z <= zs[i + 1]) return ys[i] + (ys[i + 1] - ys[i]) * std::clamp((z - zs[i]) / (zs[i + 1] - zs[i]), 0.0f, 1.0f);
    return 1.4f;
}
inline V3 face_at(const Face& f, float u, float v) { return lerp3(lerp3(f.a0, f.a1, u), lerp3(f.b0, f.b1, u), v); }

}  // namespace desert_fx

inline void desert(Ctx& c) {
    using namespace desert_fx;
    const float t = c.t;
    constexpr float pi = 3.14159265f;
    float eye[3];   // eye in the local frame
    {
        const float d[3] = {c.eye[0] - c.fr.o[0], c.eye[1] - c.fr.o[1], c.eye[2] - c.fr.o[2]};
        eye[0] = d[0] * c.fr.r[0] + d[1] * c.fr.r[1] + d[2] * c.fr.r[2];
        eye[1] = d[1];
        eye[2] = d[0] * c.fr.f[0] + d[1] * c.fr.f[1] + d[2] * c.fr.f[2];
    }
    auto lifted = [&](V3 p, float dist) {
        const float d[3] = {eye[0] - p.x, eye[1] - p.y, eye[2] - p.z};
        const float n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-4f;
        return V3{p.x + d[0] / n * dist, p.y + d[1] / n * dist, p.z + d[2] / n * dist};
    };
    auto tri = [&](uint8_t layer, V3 a, V3 b, V3 cc, const float col[4]) {
        float wa[3], wb[3], wc[3];
        c.fr.at(a.x, a.y, a.z, wa); c.fr.at(b.x, b.y, b.z, wb); c.fr.at(cc.x, cc.y, cc.z, wc);
        c.tri_world(layer, wa, wb, wc, col);
    };
    auto beam3 = [&](uint8_t layer, V3 a, V3 b, float wa, float wb, const float ca[4], const float cb[4]) {
        const float pa[3] = {a.x, a.y, a.z}, pb[3] = {b.x, b.y, b.z};
        c.beam(layer, pa, pb, wa, wb, ca, cb);
    };
    const float beam_pulse = 0.78f + 0.14f * std::sin(t * 3.1f) + 0.08f * std::sin(t * 7.7f + 1.0f) + 0.10f * vnoise(t * 5.0f, 3301u);

    // ---- deep blue desert sky laid over the painted lavender (wide soft vertical bands in front of the sky panel,
    // behind the pyramids): saturated blue at the zenith, paler and greener toward the hot horizon
    for (int i = 0; i < 15; ++i) {
        const float x = -17.5f + 2.5f * i;
        const float edge = 1.0f - smooth01(12.0f, 18.0f, std::fabs(x));
        for (int k = 0; k < 2; ++k) {
            const float xo = x + 1.25f * k;
            const float sun_d = std::hypot(xo - kSun.x, 0.0f);
            const float near_sun = std::exp(-sun_d / 5.0f);   // the sky bleaches round the sun
            const float lo[3] = {xo, -0.2f, 6.35f}, mid[3] = {xo, 5.0f, 6.35f}, hi[3] = {xo, 15.0f, 6.35f};
            const float cl[4] = {1.0f, 0.86f, 0.62f, 0.50f * edge};   // a hot white-gold horizon
            const float cm[4] = {0.10f + 0.45f * near_sun, 0.32f + 0.35f * near_sun, 0.86f, (0.75f - 0.45f * near_sun) * edge};
            const float ch[4] = {0.02f, 0.10f, 0.50f, (0.95f - 0.3f * near_sun) * edge};
            c.beam(kSkyAlpha, lo, mid, 2.4f, 2.4f, cl, cm);
            c.beam(kSkyAlpha, mid, hi, 2.4f, 2.5f, cm, ch);
        }
    }

    // ---- the sun: no hard disc; a blinding point with a steep bloom falloff, anamorphic streak and a starburst
    {
        const size_t sun_first = c.fx.prims.size();
        const float sh = 0.95f + 0.05f * std::sin(t * 0.6f);
        struct L { float r, a, g, b; };
        const L ls[] = {{24.0f, 0.10f, 0.62f, 0.30f}, {13.0f, 0.18f, 0.72f, 0.40f}, {7.0f, 0.30f, 0.82f, 0.55f},
                        {3.6f, 0.45f, 0.90f, 0.70f}, {1.8f, 0.70f, 0.96f, 0.86f}, {0.9f, 1.0f, 1.0f, 0.96f}};
        for (const L& l : ls) c.sprite(kSkyAdd, kSun.x, kSun.y, kSun.z, l.r, l.r, 1.0f, l.g, l.b, l.a * sh);
        // after the grade: the core stays white and feeds the bloom
        c.sprite(kGlowAdd, kSun.x, kSun.y, kSun.z - 0.5f, 1.1f, 1.1f, 1.0f, 0.97f, 0.88f, 1.0f);
        c.sprite(kGlowAdd, kSun.x, kSun.y, kSun.z - 0.5f, 0.45f, 0.45f, 1.0f, 1.0f, 1.0f, 1.0f);
        c.sprite(kGlowAdd, kSun.x, kSun.y, kSun.z - 0.5f, 2.6f, 2.6f, 1.0f, 0.85f, 0.55f, 0.35f);
        // starburst: six long thin spikes and fine rays, turning very slowly
        for (int i = 0; i < 6; ++i) {
            const float ang = i * (pi / 3.0f) + 0.26f + t * 0.01f;
            const float len = (i % 3 == 0 ? 4.2f : 2.6f) * (0.92f + 0.08f * std::sin(t * 0.9f + i));
            const float s0[3] = {kSun.x, kSun.y, kSun.z - 0.5f};
            for (int sd = -1; sd <= 1; sd += 2) {
                const float e[3] = {kSun.x + sd * std::cos(ang) * len, kSun.y + sd * std::sin(ang) * len, kSun.z - 0.5f};
                const float ca[4] = {1.0f, 0.96f, 0.85f, 0.55f}, cb[4] = {1.0f, 0.80f, 0.50f, 0.0f};
                c.beam(kGlowAdd, s0, e, 0.09f, 0.02f, ca, cb);
            }
        }
        for (int i = 0; i < 24; ++i) {
            const float ang = i * (2.0f * pi / 24.0f) + 0.04f * std::sin(t * 0.2f + i * 1.7f) + t * 0.01f;
            const float len = 4.0f + 8.0f * rnd(3101, i) + 1.5f * std::sin(t * 0.3f + i);
            const float flick = 0.5f + 0.5f * vnoise(t * 0.4f + i * 2.7f, 3103u + i);
            const float b[3] = {kSun.x + std::cos(ang) * len, kSun.y + std::sin(ang) * len, kSun.z + 0.3f};
            const float s[3] = {kSun.x, kSun.y, kSun.z};
            const float ca[4] = {1.0f, 0.90f, 0.65f, (0.08f + 0.10f * rnd(3105, i)) * flick}, cb[4] = {1.0f, 0.7f, 0.35f, 0.0f};
            c.beam(kSkyAdd, s, b, 0.12f, 0.6f + 0.8f * rnd(3107, i), ca, cb);
        }
        // anamorphic streak across the sky
        const float l0[3] = {kSun.x - 9.0f, kSun.y, kSun.z - 0.5f}, l1[3] = {kSun.x + 9.0f, kSun.y, kSun.z - 0.5f}, s0[3] = {kSun.x, kSun.y, kSun.z - 0.5f};
        const float ce[4] = {0.75f, 0.85f, 1.0f, 0.0f}, cm[4] = {1.0f, 0.95f, 0.85f, 0.35f};
        c.beam(kGlowAdd, l0, s0, 0.04f, 0.22f, ce, cm);
        c.beam(kGlowAdd, s0, l1, 0.22f, 0.04f, cm, ce);
        // hot glare spilling over the sun side of the sky and the pyramid tops
        c.sprite(kSkyAdd, 4.5f, 4.0f, 5.5f, 10.0f, 5.0f, 1.0f, 0.80f, 0.45f, 0.08f);
        // the sun is near the anchor (inside kSpillNear), so the spill guard leaves it: fade it ourselves when the camera
        // looks at a neighbour (it showed as a white disc in the dream title view)
        const float sf = facing(c);
        for (size_t k = sun_first; k < c.fx.prims.size(); ++k) { c.fx.prims[k].rgba[0][3] *= sf; c.fx.prims[k].rgba[1][3] *= sf; }
    }

    // ---- lens flare: ghosts strung from the sun through the screen centre, close to the eye (nothing occludes them)
    if (c.centred > 0.01f) {
        float sw[3];
        c.fr.at(kSun.x, kSun.y, kSun.z, sw);
        const float d[3] = {sw[0] - c.eye[0], sw[1] - c.eye[1], sw[2] - c.eye[2]};
        const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float cen[3] = {c.eye[0] + c.fwd[0] * dist, c.eye[1] + c.fwd[1] * dist, c.eye[2] + c.fwd[2] * dist};
        struct Ghost { float k, size, r, g, b, a; };
        const Ghost gh[] = {{0.28f, 0.35f, 1.0f, 0.75f, 0.35f, 0.16f}, {0.55f, 0.9f, 1.0f, 0.55f, 0.25f, 0.08f}, {0.82f, 0.22f, 0.55f, 0.85f, 1.0f, 0.16f},
                            {1.18f, 1.4f, 0.55f, 0.40f, 1.0f, 0.06f}, {1.45f, 0.5f, 0.45f, 1.0f, 0.65f, 0.10f}, {1.80f, 2.2f, 1.0f, 0.70f, 0.45f, 0.05f},
                            {2.10f, 0.30f, 1.0f, 0.90f, 0.70f, 0.14f}};
        const float near_d = dist * 0.5f;
        for (const Ghost& g : gh) {
            float p[3];
            for (int k = 0; k < 3; ++k) p[k] = sw[k] + (cen[k] - sw[k]) * g.k;
            float e[3] = {p[0] - c.eye[0], p[1] - c.eye[1], p[2] - c.eye[2]};
            const float l = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]) + 1e-4f;
            for (int k = 0; k < 3; ++k) p[k] = c.eye[k] + e[k] / l * near_d;
            const float sz = g.size * near_d / dist * 2.2f;
            const float col[4] = {g.r, g.g, g.b, 2.6f * g.a * c.centred};
            c.sprite_world(kGlowAdd, p, sz, sz, col);
        }
    }

    // ---- far haze between and behind the pyramids (heat-bleached horizon), soft against the scene
    for (int i = 0; i < 14; ++i) {
        const float span = 30.0f;
        const float x = -15.0f + std::fmod(rnd(3201, i) * span + t * (0.15f + 0.1f * rnd(3203, i)) + span * 6.0f, span);
        const float edge = smooth01(-15.0f, -10.0f, x) * (1.0f - smooth01(10.0f, 15.0f, x));
        c.sprite(kFogAlpha, x, 0.4f + rnd(3205, i) * 1.4f, 4.0f + rnd(3207, i) * 2.5f, 4.5f + 3.0f * rnd(3209, i), 1.0f + 0.6f * rnd(3211, i),
                 1.0f, 0.78f, 0.45f, 0.08f * edge);
    }

    // ---- pyramid shading: the sunlit faces warm and glowing at the top, the far faces in amber shadow, darker at the foot
    for (int f = 0; f < kFaceN; ++f) {
        const Face& fc = kFaces[f];
        const int bands = 6;
        for (int k = 0; k < bands; ++k) {
            const float s0 = k / float(bands), s1 = (k + 1) / float(bands);
            const V3 p0 = lifted(face_at(fc, 0, s0), 0.22f), q0 = lifted(face_at(fc, 1, s0), 0.22f);
            const V3 p1 = lifted(face_at(fc, 0, s1), 0.22f), q1 = lifted(face_at(fc, 1, s1), 0.22f);
            const float mid = (s0 + s1) * 0.5f;
            if (fc.lit) {
                const float col[4] = {1.0f, 0.70f, 0.22f, 0.22f * (1.0f - mid * 0.7f)};
                tri(kGlowAdd, p0, q0, q1, col);
                tri(kGlowAdd, p0, q1, p1, col);
            } else {
                const float col[4] = {0.18f, 0.08f, 0.03f, 0.26f + 0.30f * mid};
                tri(kSolidAlpha, p0, q0, q1, col);
                tri(kSolidAlpha, p0, q1, p1, col);
            }
        }
        // the front arris catches a bleached highlight on the sun side
        if (fc.lit) {
            const V3 tip = lifted(fc.a0, 0.3f), foot = lifted(fc.b0, 0.3f);
            const float ca[4] = {1.0f, 0.95f, 0.80f, 0.50f}, cb[4] = {1.0f, 0.80f, 0.45f, 0.0f};
            beam3(kGlowAdd, tip, foot, 0.04f, 0.025f, ca, cb);
            const float ga[4] = {1.0f, 0.85f, 0.5f, 0.15f}, gb[4] = {1.0f, 0.7f, 0.3f, 0.0f};
            beam3(kGlowAdd, tip, foot, 0.22f, 0.10f, ga, gb);
        }
    }

    // ---- capstone energy beam: a pulsing core, a wide blue glow, energy rings climbing and arcs crackling round it
    {
        const V3 top = {kCap.x, 15.5f, kCap.z};
        const V3 foot = lifted(kCap, 0.15f);
        const float core_a[4] = {0.80f, 0.93f, 1.0f, 0.95f * beam_pulse}, core_b[4] = {0.55f, 0.75f, 1.0f, 0.55f * beam_pulse};
        beam3(kGlowAdd, foot, top, 0.10f, 0.16f, core_a, core_b);
        const float glo_a[4] = {0.30f, 0.55f, 1.0f, 0.42f * beam_pulse}, glo_b[4] = {0.25f, 0.40f, 1.0f, 0.10f};
        beam3(kGlowAdd, foot, top, 0.55f, 0.9f, glo_a, glo_b);
        const float wide_a[4] = {0.25f, 0.45f, 1.0f, 0.14f * beam_pulse}, wide_b[4] = {0.2f, 0.3f, 1.0f, 0.0f};
        beam3(kSkyAdd, foot, top, 1.6f, 3.0f, wide_a, wide_b);
        // capstone: blinding blue-white crown and a halo flare
        c.sprite(kGlowAdd, foot.x, foot.y + 0.1f, foot.z, 2.4f, 1.6f, 0.35f, 0.60f, 1.0f, 0.35f * beam_pulse);
        c.sprite(kGlowAdd, foot.x, foot.y + 0.1f, foot.z, 0.75f, 0.55f, 0.70f, 0.88f, 1.0f, 0.85f * beam_pulse);
        c.sprite(kGlowAdd, foot.x, foot.y + 0.1f, foot.z, 3.5f, 0.10f, 0.60f, 0.80f, 1.0f, 0.45f * beam_pulse);
        // energy rings climbing the beam
        for (int i = 0; i < 6; ++i) {
            const float u = std::fmod(t * 0.35f + i / 6.0f, 1.0f);
            const float y = kCap.y + 0.3f + u * 8.5f;
            const float a = std::sin(pi * u) * 0.55f;
            c.sprite(kGlowAdd, kCap.x, y, kCap.z - 0.1f, 0.45f + 0.2f * u, 0.07f, 0.65f, 0.85f, 1.0f, a);
        }
        // crackling arcs: jagged branches leap out of the beam and back, re-struck 12 times a second
        const uint32_t tick = static_cast<uint32_t>(std::floor(t * 12.0f));
        for (int k = 0; k < 4; ++k) {
            const uint32_t ss = tick * 2654435761u + k * 97u + 5u;
            if (rnd(ss, 1) < 0.35f) continue;
            const float y0 = kCap.y + 0.6f + rnd(ss, 2) * 7.5f;
            const float side = rnd(ss, 3) < 0.5f ? -1.0f : 1.0f;
            V3 p = {kCap.x, y0, kCap.z - 0.1f};
            const int segs = 4;
            for (int sgi = 0; sgi < segs; ++sgi) {
                const float out = std::sin(pi * (sgi + 1) / segs) * (0.5f + 0.6f * rnd(ss, 4));
                V3 q = {kCap.x + side * out + (rnd(ss, 10 + sgi) - 0.5f) * 0.25f, p.y + 0.25f + (rnd(ss, 20 + sgi) - 0.4f) * 0.45f, kCap.z - 0.1f + (rnd(ss, 30 + sgi) - 0.5f) * 0.3f};
                const float a = 0.85f * beam_pulse;
                const float ca[4] = {0.85f, 0.95f, 1.0f, a}, ha[4] = {0.40f, 0.60f, 1.0f, 0.30f * a};
                beam3(kGlowAdd, p, q, 0.022f, 0.022f, ca, ca);
                beam3(kGlowAdd, p, q, 0.12f, 0.12f, ha, ha);
                p = q;
            }
        }
        // its blue light on the pyramid tops: the great pyramid's upper faces and the near faces of the small ones
        for (int f = 0; f < kFaceN; ++f) {
            const Face& fc = kFaces[f];
            const bool great = (f == 2 || f == 3);
            const float reach = great ? 0.45f : 0.30f;
            const float strength = great ? 0.30f : 0.10f;
            const int bands = 3;
            for (int k = 0; k < bands; ++k) {
                const float s0 = reach * k / bands, s1 = reach * (k + 1) / bands;
                const V3 p0 = lifted(face_at(fc, 0, s0), 0.25f), q0 = lifted(face_at(fc, 1, s0), 0.25f);
                const V3 p1 = lifted(face_at(fc, 0, s1), 0.25f), q1 = lifted(face_at(fc, 1, s1), 0.25f);
                const float col[4] = {0.30f, 0.55f, 1.0f, strength * beam_pulse * (1.0f - (k + 0.5f) / bands)};
                tri(kGlowAdd, p0, q0, q1, col);
                tri(kGlowAdd, p0, q1, p1, col);
            }
        }
        // sparks of energy sliding down the great pyramid's faces
        for (int i = 0; i < 14; ++i) {
            const float life = 1.4f + rnd(3401, i);
            const float u = std::fmod(t / life + rnd(3403, i), 1.0f);
            const Face& fc = kFaces[(i & 1) ? 2 : 3];
            const float w = rnd(3405, i);
            const V3 p = lifted(face_at(fc, w, u * 0.55f), 0.3f);
            const float a = std::sin(pi * u) * 0.9f;
            c.sprite(kGlowAdd, p.x, p.y, p.z, 0.07f, 0.07f, 0.60f, 0.85f, 1.0f, a);
        }
    }

    // ---- gold glints twinkling on the faces (more on the sunlit ones)
    for (int i = 0; i < 46; ++i) {
        const int f = (i % 3 == 0) ? static_cast<int>(rnd(3501, i) * kFaceN) % kFaceN : 1 + 2 * (static_cast<int>(rnd(3501, i) * 3.0f) % 3);   // mostly the sunlit faces
        const Face& fc = kFaces[f];
        const V3 p = lifted(face_at(fc, rnd(3503, i), 0.08f + 0.9f * std::sqrt(rnd(3505, i))), 0.3f);
        const float w = std::max(0.0f, std::sin(t * (1.1f + 1.6f * rnd(3507, i)) + rnd(3509, i) * 6.28f));
        const float tw = std::pow(w, 10.0f) * (fc.lit ? 1.0f : 0.45f);
        if (tw < 0.01f) continue;
        const float s = 0.22f + 0.22f * rnd(3511, i);
        const float rot = 0.3f + t * 0.4f;
        c.sprite(kGlowAdd, p.x, p.y, p.z, s * 1.6f, 0.012f, 1.0f, 0.92f, 0.65f, tw, rot);
        c.sprite(kGlowAdd, p.x, p.y, p.z, 0.012f, s * 1.3f, 1.0f, 0.92f, 0.65f, tw, rot);
        c.sprite(kGlowAdd, p.x, p.y, p.z, 0.09f, 0.09f, 1.0f, 0.97f, 0.85f, tw);
        c.sprite(kGlowAdd, p.x, p.y, p.z, 0.32f, 0.32f, 1.0f, 0.75f, 0.30f, 0.25f * tw);
    }

    // ---- sand blowing off the pyramid tops and the dune crests, streaming downwind (to the right)
    for (int k = 0; k < 3; ++k) {
        for (int i = 0; i < 9; ++i) {
            const float life = 2.5f + rnd(3601 + k, i) * 1.5f;
            const float u = std::fmod(t / life + rnd(3603 + k, i), 1.0f);
            const V3& ap = kApex[k];
            const float x = ap.x + 0.2f + u * (2.5f + 1.5f * rnd(3605 + k, i)), y = ap.y - 0.15f + u * 0.5f + 0.2f * std::sin(t * 2.0f + i) * u;
            const float a = 0.30f * std::sin(pi * u) * (1.0f - u * 0.5f);
            c.sprite(kSolidAlpha, x, y, ap.z - 0.3f, 0.35f + 1.1f * u, 0.10f + 0.25f * u, 0.97f, 0.86f, 0.62f, a);
        }
    }
    // wind-blown sand streams low over the dunes
    for (int i = 0; i < 38; ++i) {
        const float span = 26.0f;
        const float spd = 2.0f + 1.6f * rnd(3701, i);
        const float x0 = -13.0f + std::fmod(rnd(3703, i) * span + t * spd + span * 20.0f, span);
        const float z = -9.0f + rnd(3705, i) * 11.0f;
        const float y = sand_y(z) + 0.06f + 0.25f * rnd(3707, i);
        const float len = 2.0f + 3.0f * rnd(3709, i);
        const float wav = 0.08f * std::sin(t * 3.0f + i);
        const float edge = smooth01(-13.0f, -9.0f, x0) * (1.0f - smooth01(9.0f, 13.0f, x0));
        const float a = (0.07f + 0.07f * rnd(3711, i)) * edge;
        const float pa[3] = {x0 - len, y, z}, pm[3] = {x0 - len * 0.45f, y + wav, z}, pb[3] = {x0, y + 0.03f, z};
        const float c0[4] = {1.0f, 0.85f, 0.60f, 0.0f}, c1[4] = {1.0f, 0.88f, 0.66f, a};
        c.beam(kGlowAdd, pa, pm, 0.03f, 0.09f, c0, c1);
        c.beam(kGlowAdd, pm, pb, 0.09f, 0.03f, c1, c0);
    }
    // flying grains catching the sun
    for (int i = 0; i < 60; ++i) {
        const float span = 22.0f;
        const float x = -11.0f + std::fmod(rnd(3801, i) * span + t * (3.0f + 2.0f * rnd(3803, i)) + span * 20.0f, span);
        const float z = -8.0f + rnd(3805, i) * 9.0f;
        const float y = sand_y(z) + 0.1f + 0.6f * rnd(3807, i) + 0.15f * std::sin(t * 4.0f + i * 1.3f);
        const float a = 0.8f * std::pow(std::max(0.0f, std::sin(t * 5.0f + i * 2.1f)), 3.0f) * smooth01(-11.0f, -8.0f, x) * (1.0f - smooth01(8.0f, 11.0f, x));
        c.sprite(kGlowAdd, x, y, z, 0.03f, 0.03f, 1.0f, 0.90f, 0.65f, a);
    }

    // ---- a slow dust devil wandering over the dunes on the left
    {
        const float bx = -5.6f + 1.0f * std::sin(t * 0.055f) + 0.4f * std::sin(t * 0.17f), bz = -4.0f + 0.8f * std::sin(t * 0.043f + 1.0f);
        const float by = sand_y(bz) - 0.05f;
        const int n = 34;
        for (int i = 0; i < n; ++i) {
            const float h = (i + 0.5f) / n;
            const float y = by + h * 4.2f;
            const float rad = 0.12f + 0.75f * h * h + 0.05f * std::sin(t * 2.0f + i);
            const float ang = t * (5.5f - 2.5f * h) + i * 2.4f;
            const float lean = 0.6f * h * h + 0.2f * std::sin(t * 0.7f) * h;
            const float x = bx + lean + std::cos(ang) * rad, z = bz + std::sin(ang) * rad * 0.6f;
            const float a = 0.50f * smooth01(0.0f, 0.12f, h) * (1.0f - smooth01(0.7f, 1.0f, h)) + 0.06f;
            const float lit = 0.82f + 0.18f * std::sin(ang);   // the sun side of the column is lighter
            c.sprite(kSolidAlpha, x, y, z, 0.25f + 0.55f * h, 0.20f + 0.35f * h, 0.84f * lit, 0.70f * lit, 0.50f * lit, a, ang);
        }
        for (int i = 0; i < 26; ++i) {   // grains whirling in it
            const float h = rnd(3901, i);
            const float ang = t * (6.5f - 3.0f * h) + rnd(3903, i) * 6.28f;
            const float rad = 0.15f + 0.85f * h * h;
            const float x = bx + 0.6f * h * h + std::cos(ang) * rad, z = bz + std::sin(ang) * rad * 0.6f;
            c.sprite(kSolidAlpha, x, by + h * 4.0f, z, 0.025f, 0.025f, 0.55f, 0.44f, 0.30f, 0.8f);
        }
        c.sprite(kSolidAlpha, bx, by + 0.15f, bz, 1.4f, 0.35f, 0.90f, 0.78f, 0.56f, 0.30f);   // the skirt kicked up at its foot
    }

    // ---- drifting dust banks over the sand, and dense sand haze filling the dark void at the slab sides
    for (int i = 0; i < 26; ++i) {
        const float span = 30.0f;
        const float x = -15.0f + std::fmod(rnd(4001, i) * span + t * (0.35f + 0.25f * rnd(4003, i)) + span * 6.0f, span);
        const float z = -14.0f + rnd(4005, i) * 16.0f;
        const float y = sand_y(z) + 0.2f + 0.5f * rnd(4007, i);
        const float edge = smooth01(-15.0f, -11.0f, x) * (1.0f - smooth01(11.0f, 15.0f, x));
        const float breathe = 0.7f + 0.3f * std::sin(t * 0.3f + i * 1.7f);
        c.sprite(kFogAlpha, x, y, z, 3.0f + 3.0f * rnd(4009, i), 0.5f + 0.4f * rnd(4011, i), 0.95f, 0.66f, 0.30f, 0.10f * edge * breathe);
    }
    for (int s = -1; s <= 1; s += 2) {
        for (int i = 0; i < 26; ++i) {
            const float x = s * (9.0f + 9.0f * rnd(4013 + s, i)) + 0.6f * std::sin(t * 0.25f + i);
            const float y = -3.2f + 1.6f * rnd(4015 + s, i) + 0.2f * std::sin(t * 0.31f + i * 1.3f);
            const float z = -20.0f + 20.0f * rnd(4017 + s, i);
            const float hw = 3.5f + 2.5f * rnd(4019 + s, i);
            c.sprite(kFogAlpha, x, y, z, hw, hw * 0.55f, 0.36f, 0.20f, 0.08f, 0.45f);
        }
    }
    for (int i = 0; i < 14; ++i) {   // a dusky dust floor under the slab, so no black shows through
        const float x = -18.0f + 2.7f * i;
        c.sprite(kFogAlpha, x, -3.6f, -6.0f + 2.0f * std::sin(i * 1.9f), 5.5f, 2.2f, 0.30f, 0.17f, 0.07f, 0.55f);
    }

    // ---- heat shimmer rising off the sand and round the pyramid feet
    for (int i = 0; i < 16; ++i) {
        const float x = -9.0f + 18.0f * (i + 0.5f) / 16.0f;
        const float z = (i % 2) ? 2.0f : -1.5f;
        const float y = sand_y(z) + 0.7f;
        c.sprite(kHaze, x, y, z, 1.6f, 0.8f, 0.30f, std::fmod(t * 0.55f + i * 0.29f, 1.0f), 0.55f, 0.75f);
    }

    // ---- grade: hot gold in the middle (sand, pyramids), a cool deep-blue rim that keeps the sky blue at the corners
    const float cen[3] = {1.00f, 0.84f, 0.50f}, edg[3] = {0.46f, 0.44f, 0.50f};
    set_grade(c, cen, edg);
}

}  // namespace gdl::scene_render::realm_hub
