#pragma once
// Realm-select hub: ICE diorama (autoplay realm 9). Included by scene_realm_hub_fx.h after Ctx/helpers.
//
// Local frame as for the castle: origin = centroid of the ice diorama's main mesh, x right (seen from the ring centre),
// y up, z out (away from the ring centre, towards the painted sky ring, which is only 7-10 units behind; keep z <= 6).
// The camera sits on the far side of the ring, about 48 units in front (z about -48).
//
// Effects: aurora curtains, snow at three depths, spindrift off the peaks, glowing crystal spires with travelling
// refraction bands, sweeping glints and prismatic sparkles, frozen pool sheen with glowing cracks and cold light,
// creeping freezing mist, ice dust motes, a cold horizon glow, crisp cyan grade.

namespace gdl::scene_render::realm_hub::ice_hub {

struct Spire { float bx, by, bz, tx, ty, tz, rad; };
struct Peak { float x, y, z; };

// Measured on the diorama (hub frames, see build/agent_hub_ice); local units.
inline constexpr Spire kSpires[] = {
    {-3.6f, 0.5f, -0.5f, -2.0f, 4.5f, -0.5f, 0.50f}, {-4.8f, -0.9f, -0.5f, -5.1f, 3.4f, -0.5f, 0.45f},
    {3.6f, 0.7f, -0.5f, 4.3f, 4.6f, -0.5f, 0.50f},   {2.4f, -0.6f, -0.5f, 2.8f, 3.2f, -0.5f, 0.45f},
    {7.6f, -0.2f, -0.5f, 8.0f, 1.4f, -0.5f, 0.40f},  {-5.7f, -0.2f, -0.5f, -6.0f, 1.2f, -0.5f, 0.40f},
};
inline constexpr Peak kPeaks[] = {{-6.6f, 2.7f, 1.0f}, {-3.2f, 3.3f, 1.5f}, {3.4f, 3.0f, 1.5f}, {6.2f, 3.0f, 1.0f}};
inline constexpr float kPool[5] = {0.0f, -1.3f, 1.5f, -9.0f, 0.5f};   // channel centre x, ice y, half width, near z, far z
inline constexpr float kGround = -1.6f;                         // foot of the diorama

inline void hsv(float h, float s, float v, float out[3]) {
    h = h - std::floor(h);
    const float r = std::fabs(h * 6.0f - 3.0f) - 1.0f, g = 2.0f - std::fabs(h * 6.0f - 2.0f), b = 2.0f - std::fabs(h * 6.0f - 4.0f);
    const float c[3] = {std::clamp(r, 0.0f, 1.0f), std::clamp(g, 0.0f, 1.0f), std::clamp(b, 0.0f, 1.0f)};
    for (int k = 0; k < 3; ++k) out[k] = v * (1.0f - s + s * c[k]);
}

// a four-point star glint (two crossed streaks, a smaller diagonal pair and a core)
inline void star(Ctx& c, uint8_t layer, float x, float y, float z, float size, const float col[3], float a, float rot) {
    c.sprite(layer, x, y, z, size, size * 0.045f, col[0], col[1], col[2], a, rot);
    c.sprite(layer, x, y, z, size, size * 0.045f, col[0], col[1], col[2], a, rot + 1.5707963f);
    c.sprite(layer, x, y, z, size * 0.45f, size * 0.035f, col[0], col[1], col[2], a * 0.6f, rot + 0.7853982f);
    c.sprite(layer, x, y, z, size * 0.45f, size * 0.035f, col[0], col[1], col[2], a * 0.6f, rot - 0.7853982f);
    c.sprite(layer, x, y, z, size * 0.22f, size * 0.22f, 1.0f, 1.0f, 1.0f, a);
}

inline void build(Ctx& c) {
    const float t = c.t;
    constexpr float pi = 3.14159265f;

    // ---- polar night: a deep-blue sky over the whole view (the painted day sky and the neighbours' green / lilac
    //      skies would otherwise wash the frame); the sprites sit behind the dioramas, which occlude them
    //      (flat-colour strips sampled at the glow disc's centre, so they cover at the requested alpha; 24 rows from
    //      the horizon up make the gradient smooth; each strip reaches past kSpillFar, so neighbours never show it)
    for (int j = 0; j < 24; ++j) {
        const float y0 = -1.6f + 0.70f * j, y1 = y0 + 0.70f;
        const float u = (j + 0.5f) / 24.0f;
        const float a = std::min(0.96f, 0.80f + 0.30f * smooth01(0.0f, 0.35f, u));
        const float col[4] = {0.004f + 0.012f * (1.0f - u), 0.012f + 0.040f * (1.0f - u), 0.055f + 0.110f * (1.0f - u), a};
        // on a cylinder round the hub centre (local z -29), radius 34.6 ahead (behind the diorama's back peaks) easing to
        // 32.6 at the sides: in front of the painted sky ring (radius 36+) across the view, behind every diorama
        for (int i = 0; i < 16; ++i) {
            const float a0 = -1.15f + 2.3f * i / 16.0f, a1 = a0 + 2.3f / 16.0f;
            const float r0 = 34.6f - 2.0f * (a0 / 1.15f) * (a0 / 1.15f), r1 = 34.6f - 2.0f * (a1 / 1.15f) * (a1 / 1.15f);
            const float x0 = r0 * std::sin(a0), z0 = r0 * std::cos(a0) - 29.0f, x1 = r1 * std::sin(a1), z1 = r1 * std::cos(a1) - 29.0f;
            float p00[3], p10[3], p11[3], p01[3];
            c.fr.at(x0, y0, z0, p00); c.fr.at(x1, y0, z1, p10); c.fr.at(x1, y1, z1, p11); c.fr.at(x0, y1, z0, p01);
            c.tri_world(kSkyAlpha, p00, p11, p10, col);   // winding that faces the camera
            c.tri_world(kSkyAlpha, p00, p01, p11, col);
        }
    }

    // ---- cold horizon glow behind the peaks (the light the aurora sky throws down onto the snow)
    {
        const float br = 0.85f + 0.15f * std::sin(t * 0.37f);
        c.sprite(kSkyAdd, 0.0f, 2.2f, 3.3f, 14.0f, 0.9f, 0.05f, 0.45f, 0.80f, 0.10f * br);
        c.sprite(kSkyAdd, 0.0f, 2.0f, 3.25f, 10.0f, 0.22f, 0.55f, 0.95f, 1.00f, 0.14f * br);   // thin bright rim on the horizon
    }

    // ---- stars in the polar night (crisp points twinkling between the aurora curtains; a few bright ones with spikes)
    for (int i = 0; i < 110; ++i) {
        const float x = -30.0f + 60.0f * rnd(1281, i), y = 3.0f + 11.0f * rnd(1283, i);
        const float tw = 0.55f + 0.45f * std::sin(t * (1.5f + 2.0f * rnd(1285, i)) + i * 2.3f);
        const float sz = 0.05f + 0.07f * rnd(1287, i) * rnd(1289, i);
        c.sprite(kSkyAdd, x, y, 3.5f, sz, sz, 0.80f, 0.92f, 1.0f, 0.95f * tw);
        if (i % 11 == 0) {
            const float col[3] = {0.80f, 0.93f, 1.0f};
            star(c, kSkyAdd, x, y, 3.48f, 0.45f * tw, col, 0.6f * tw, 0.0f);
        }
    }

    // ---- aurora: three folded curtains of soft vertical rays drifting across the sky behind the peaks
    for (int k = 0; k < 3; ++k) {
        const int n = 84;
        const float yb = 3.9f + 0.9f * k, zb = 2.5f + 0.35f * k;
        const float hue_shift = 0.12f * k;
        for (int i = 0; i < n; ++i) {
            const float s = i / float(n - 1);
            const float x = -17.0f + 34.0f * s + 2.8f * std::sin(s * 5.0f + t * 0.13f + k * 1.7f);
            const float y = yb + 1.6f * std::sin(s * 3.3f + t * 0.09f + k * 2.1f) + 0.6f * std::sin(s * 11.0f - t * 0.31f + k);
            const float z = zb + 0.3f * std::sin(s * 3.7f + t * 0.11f + k * 2.0f);
            const float w0 = vnoise(s * 14.0f - t * (0.55f + 0.15f * k) + k * 5.0f, 1301u + k), w1 = vnoise(s * 37.0f + t * 0.9f + k * 3.0f, 1305u + k);
            const float wave = w0 * w0 * (0.55f + 0.45f * w1);
            const float flare = std::pow(std::max(0.0f, std::sin(s * 2.1f - t * 0.21f + k * 1.3f)), 3.0f);
            const float edge = smooth01(0.0f, 0.18f, s) * (1.0f - smooth01(0.82f, 1.0f, s));
            // quieter in the middle, where the curtains cross the diorama's own green glow behind the spires
            const float mid_fade = 0.45f + 0.55f * smooth01(3.0f, 7.5f, std::fabs(x));
            const float a = std::min(1.0f, (0.26f + 0.55f * wave + 0.45f * flare) * edge * mid_fade * (k == 2 ? 0.7f : 1.0f));
            const float h = 2.4f + 2.6f * vnoise(s * 4.0f + t * 0.17f + k, 1311u + k) + 2.0f * flare;
            const float a3[3] = {x, y, z}, b3[3] = {x + 0.6f * std::sin(t * 0.2f + s * 4.0f), y + h, z + 0.15f};
            // rays wide enough to overlap their neighbours (0.40 apart): narrow ones read as a comb of hard vertical stripes
            const float lo[4] = {0.10f + 0.5f * hue_shift, 1.0f, 0.55f + hue_shift, a * 0.5f}, hi[4] = {0.05f + hue_shift, 0.55f, 1.0f, 0.0f};
            c.beam(kSkyAdd, a3, b3, 0.80f, 1.10f, lo, hi);
            c.sprite(kSkyAdd, x, y + h * 0.35f, z + 0.05f, 1.3f, h * 0.45f, 0.12f + 0.5f * hue_shift, 1.0f, 0.70f, a * 0.11f);   // luminous body
            // bright lower fringe (white-mint where the curtain flares, a touch of rose at the hottest folds)
            c.sprite(kSkyAdd, x, y + 0.25f, z - 0.1f, 0.75f, 0.30f, 0.50f + 0.40f * flare, 1.0f, 0.85f, a * 0.42f);
        }
        // a few fine moving rays that sweep along the curtain
        for (int j = 0; j < 6; ++j) {
            const float s = std::fmod(rnd(1321u + k, j) + t * (0.018f + 0.01f * rnd(1323u + k, j)), 1.0f);
            const float x = -17.0f + 34.0f * s + 2.8f * std::sin(s * 5.0f + t * 0.13f + k * 1.7f);
            const float y = yb + 1.6f * std::sin(s * 3.3f + t * 0.09f + k * 2.1f);
            const float z = zb + 0.3f * std::sin(s * 3.7f + t * 0.11f + k * 2.0f) - 0.2f;
            const float a = 0.22f * std::sin(pi * s) * (0.6f + 0.4f * std::sin(t * 2.3f + j));
            const float a3[3] = {x, y, z}, b3[3] = {x, y + 7.0f, z};
            const float lo[4] = {0.7f, 1.0f, 0.90f, a}, hi[4] = {0.3f, 0.75f, 1.0f, 0.0f};
            c.beam(kSkyAdd, a3, b3, 0.18f, 0.30f, lo, hi);
        }
    }

    // ---- spindrift: snow plumes torn off the peaks by the wind (blowing right)
    for (size_t pk = 0; pk < std::size(kPeaks); ++pk) {
        const Peak& P = kPeaks[pk];
        const float gust = 0.6f + 0.4f * vnoise(t * 0.4f + pk * 3.0f, 1401u + static_cast<uint32_t>(pk));
        for (int i = 0; i < 18; ++i) {
            const float life = 3.0f + 2.0f * rnd(1403u + static_cast<uint32_t>(pk), i);
            const float u = std::fmod(t / life + rnd(1405u + static_cast<uint32_t>(pk), i), 1.0f);
            const float x = P.x + u * (7.0f + 3.0f * rnd(1407, i)) * gust;
            const float y = P.y - 0.2f + u * (1.4f + 1.6f * rnd(1409, i)) + 0.3f * std::sin(t * 1.7f + i);
            const float z = P.z + (rnd(1411, i) - 0.5f) * 1.5f + u * 0.8f;
            const float sz = 0.35f + 2.2f * u;
            const float a = std::sin(pi * std::sqrt(u)) * 0.60f * gust * (1.0f - u * 0.5f);
            c.mist(kFogAlpha, x, y, z, sz * 1.65f, sz * 0.70f, 0.90f, 0.96f, 1.0f, a * 0.95f, 0.06f * std::sin(i), static_cast<uint32_t>(pk * 41 + i * 7));
            if (i % 3 == 0) c.sprite(kGlowAdd, x, y, z - 0.2f, 0.05f, 0.05f, 0.85f, 0.95f, 1.0f, 0.9f * a);
        }
    }

    // ---- high polar horizon mist: diaphanous aurora-tinted ice vapor drifting below the aurora curtains
    for (int i = 0; i < 8; ++i) {
        const float span = 30.0f;
        const float x = -15.0f + std::fmod(rnd(1481, i) * span + t * (0.12f + 0.06f * rnd(1483, i)) + span * 4.0f, span);
        const float edge = smooth01(-15.0f, -10.0f, x) * (1.0f - smooth01(10.0f, 15.0f, x));
        const float y = 2.0f + 1.6f * rnd(1485, i) + 0.2f * std::sin(t * 0.25f + i);
        const float z = 2.6f + 0.6f * rnd(1487, i);
        c.mist(kSkyAlpha, x, y, z, 4.2f + 2.4f * rnd(1489, i), 1.05f + 0.45f * rnd(1491, i),
               0.42f, 0.82f, 0.94f, 0.24f * edge, 0.03f * std::sin(i), static_cast<uint32_t>(180 + i * 9));
    }

    // ---- freezing living mist creeping low round the foot of the diorama and over the turquoise pool
    {
        // swirling sub-zero vapor behind the rune ring (z > -8) and inside the diorama's width
        for (int i = 0; i < 28; ++i) {
            const float layer = static_cast<float>(i % 3);
            const float span = 24.0f;
            const float x = -12.0f + std::fmod(rnd(1501, i) * span + t * (0.14f + 0.07f * layer) * (i % 2 ? 1.0f : -0.75f) + span * 4.0f, span);
            const float z = -7.2f + rnd(1503, i) * 9.5f;
            const float y = kGround - 0.20f + layer * 0.42f + 0.16f * std::sin(t * 0.35f + i);
            const float edge = smooth01(-12.0f, -7.8f, x) * (1.0f - smooth01(7.8f, 12.0f, x));
            const float breathe = 0.65f + 0.35f * std::sin(t * 0.21f + i * 1.7f);
            const float a = (0.30f + 0.16f * rnd(1505, i)) * edge * breathe;
            c.mist(kFogAlpha, x, y, z, 3.1f + 2.3f * rnd(1507, i), 0.66f + 0.42f * rnd(1509, i),
                   0.78f, 0.95f, 1.0f, a, 0.05f * std::sin(i * 1.3f), static_cast<uint32_t>(30 + i * 7));
        }
        // the black gaps under the diorama's foot fall away into deep-blue shadow, not a pale veil
        for (int i = 0; i < 8; ++i) {
            const float x = -12.6f + 3.6f * i + 0.6f * std::sin(t * 0.2f + i);
            c.sprite(kFogAlpha, x, kGround - 2.0f + 0.2f * std::sin(t * 0.3f + i), -1.5f + 1.5f * std::sin(i * 2.1f), 4.5f, 1.6f, 0.02f, 0.06f, 0.18f, 0.35f);
        }
    }

    // ---- frozen pool (the turquoise channel running from the foot of the spires towards the camera): cold light,
    //      sliding sheen, glowing cracks with light pulsing along them, twinkling glints
    {
        const float px = kPool[0], py = kPool[1], hx = kPool[2], z0 = kPool[3], z1 = kPool[4];
        const float zc = 0.5f * (z0 + z1), hz = 0.5f * (z1 - z0);
        const float breathe = 0.8f + 0.2f * std::sin(t * 0.6f);
        for (int i = 0; i < 4; ++i) {   // cold light rising off the ice along the channel
            const float z = z0 + (z1 - z0) * (i + 0.5f) / 4.0f;
            c.sprite(kGlowAdd, px, py + 0.5f, z, hx * 1.9f, 1.1f, 0.15f, 0.80f, 0.95f, 0.10f * breathe);
            c.sprite(kGlowAdd, px, py + 0.12f, z, hx * 1.1f, 0.35f, 0.40f, 1.0f, 1.0f, 0.12f * breathe);
        }
        for (int i = 0; i < 9; ++i) {   // sheen bands sliding along the ice
            const float s = std::fmod(rnd(1601, i) + t * 0.03f * (1.0f + rnd(1603, i)), 1.0f);
            const float z = z1 - (z1 - z0) * s;
            const float x = px + (rnd(1605, i) - 0.5f) * hx;
            const float a = 0.16f * std::sin(pi * s);
            c.sprite(kGlowAdd, x, py + 0.04f, z, hx * 0.55f, 0.07f, 0.80f, 0.97f, 1.0f, a);
        }
        // cracks: deterministic branching random walks in the ice plane
        for (int k = 0; k < 7; ++k) {
            float p[3] = {px + (rnd(1611, k) - 0.5f) * hx * 1.2f, py + 0.03f, zc + (rnd(1613, k) - 0.5f) * hz * 1.6f};
            float dir = rnd(1615, k) * 2.0f * pi;
            for (int s = 0; s < 8; ++s) {
                dir += (rnd(1617u + k, s) - 0.5f) * 1.3f;
                const float len = 0.30f + 0.40f * rnd(1619u + k, s);
                float q[3] = {p[0] + std::cos(dir) * len * 0.6f, py + 0.03f, p[2] + std::sin(dir) * len};
                if (std::fabs(q[0] - px) > hx * 0.92f || std::fabs(q[2] - zc) > hz * 0.95f) break;
                const float pulse = std::pow(std::max(0.0f, std::sin(t * 1.4f - s * 0.8f + k * 1.9f)), 4.0f);
                const float a = 0.30f + 0.55f * pulse;
                const float core[4] = {0.70f, 1.0f, 1.0f, a}, halo[4] = {0.2f, 0.8f, 1.0f, 0.18f * a};
                c.beam(kGlowAdd, p, q, 0.022f, 0.018f, core, core);
                c.beam(kGlowAdd, p, q, 0.12f, 0.10f, halo, halo);
                if (s == 3) {
                    const float br[3] = {q[0] + std::cos(dir + 1.2f) * 0.35f, q[1], q[2] + std::sin(dir + 1.2f) * 0.6f};
                    const float bc[4] = {0.6f, 1.0f, 1.0f, a * 0.7f}, be[4] = {0.4f, 0.9f, 1.0f, 0.0f};
                    c.beam(kGlowAdd, q, br, 0.018f, 0.01f, bc, be);
                }
                for (int j = 0; j < 3; ++j) p[j] = q[j];
            }
        }
        for (int i = 0; i < 20; ++i) {   // sun glints twinkling on the ice
            const float x = px + (rnd(1621, i) - 0.5f) * hx * 1.7f, z = zc + (rnd(1623, i) - 0.5f) * hz * 1.8f;
            const float tw = std::pow(std::max(0.0f, std::sin(t * (1.1f + rnd(1625, i)) + i * 2.9f)), 12.0f);
            const float col[3] = {0.9f, 1.0f, 1.0f};
            if (tw > 0.02f) star(c, kGlowAdd, x, py + 0.06f, z, 0.30f * tw + 0.08f, col, 0.9f * tw, 0.3f);
        }
    }

    // ---- crystal spires: inner glow, refraction bands rising, a glint sweeping across, prismatic sparkles, tip stars
    for (size_t si = 0; si < std::size(kSpires); ++si) {
        const Spire& S = kSpires[si];
        const uint32_t sd = 1701u + static_cast<uint32_t>(si) * 31u;
        const float b[3] = {S.bx, S.by, S.bz}, tp[3] = {S.tx, S.ty, S.tz};
        const float h = S.ty - S.by;
        const float pulse = 0.75f + 0.25f * std::sin(t * 0.9f + si * 2.1f);
        // inner glow (refraction-like: a wide soft column and a narrow bright core, z slightly in front)
        const float b2[3] = {S.bx, S.by, S.bz - 0.25f}, t2[3] = {S.tx, S.ty, S.tz - 0.25f};
        const float g0[4] = {0.15f, 0.70f, 1.0f, 0.26f * pulse}, g1[4] = {0.55f, 0.85f, 1.0f, 0.10f * pulse};
        c.beam(kGlowAdd, b2, t2, S.rad * 1.6f, S.rad * 0.5f, g0, g1);
        const float k0[4] = {0.6f, 0.95f, 1.0f, 0.34f * pulse}, k1[4] = {0.9f, 1.0f, 1.0f, 0.16f};
        c.beam(kGlowAdd, b2, t2, S.rad * 0.35f, S.rad * 0.12f, k0, k1);
        // crisp lit edge down the sky-facing side of the crystal (a hard white line, not a soft glow)
        {
            const float ea[3] = {S.bx + S.rad * 0.55f, S.by + 0.1f, S.bz - 0.45f}, eb[3] = {S.tx, S.ty, S.tz - 0.4f};
            const float c0[4] = {0.55f, 0.90f, 1.0f, 0.10f}, c1[4] = {0.95f, 1.0f, 1.0f, 0.70f * pulse};
            c.beam(kGlowAdd, ea, eb, 0.03f, 0.018f, c0, c1);
        }
        // refraction bands travelling up the crystal
        for (int j = 0; j < 3; ++j) {
            const float u = std::fmod(t * 0.22f + j / 3.0f + rnd(sd, 1), 1.0f);
            const float w = S.rad * (1.0f - 0.8f * u);
            const float x = S.bx + (S.tx - S.bx) * u, y = S.by + h * u, z = S.bz + (S.tz - S.bz) * u - 0.3f;
            c.sprite(kGlowAdd, x, y, z, w * 1.4f, 0.22f, 0.55f, 0.95f, 1.0f, 0.35f * std::sin(pi * u));
        }
        // glint sweep: every ~7 s a bright diagonal band crosses the spire, flaring a star at the crossing
        {
            const float period = 7.0f + 2.0f * rnd(sd, 2);
            const float ph = std::fmod(t + rnd(sd, 3) * period, period);
            if (ph < 1.4f) {
                const float u = ph / 1.4f;
                const float y = S.by + h * (1.15f * u - 0.05f);
                const float x = S.bx + (S.tx - S.bx) * u;
                const float a = std::sin(pi * u);
                c.sprite(kGlowAdd, x, y, S.bz - 0.35f, S.rad * 2.2f, 0.10f, 0.9f, 1.0f, 1.0f, 0.55f * a, 0.5f);
                const float col[3] = {1.0f, 1.0f, 1.0f};
                star(c, kGlowAdd, x, y, S.bz - 0.4f, 1.3f * a, col, 0.85f * a, 0.2f + u * 0.6f);
            }
        }
        // prismatic sparkles popping on the facets
        for (int j = 0; j < 10; ++j) {
            const float life = 1.3f + rnd(sd + 5u, j);
            const float cyc = t / life + rnd(sd + 7u, j);
            const float u = cyc - std::floor(cyc);
            const uint32_t gen = static_cast<uint32_t>(static_cast<int32_t>(std::floor(cyc)));
            const float f = rnd(sd + 11u + gen * 13u, j);
            const float side = (rnd(sd + 17u + gen * 13u, j) - 0.5f) * 2.0f;
            const float x = S.bx + (S.tx - S.bx) * f + side * S.rad * (1.0f - f) * 0.8f;
            const float y = S.by + h * f, z = S.bz + (S.tz - S.bz) * f - 0.35f;
            const float a = std::pow(std::sin(pi * u), 3.0f);
            float col[3];
            hsv(rnd(sd + 19u + gen * 13u, j) + t * 0.1f, 0.85f, 1.0f, col);
            star(c, kGlowAdd, x, y, z, 0.75f * a + 0.08f, col, 0.95f * a, rnd(sd + 23u + gen, j));
        }
        // tip star and halo
        const float tw = 0.75f + 0.25f * std::sin(t * 2.7f + si * 1.3f);
        c.sprite(kGlowAdd, tp[0], tp[1], tp[2] - 0.3f, 1.6f, 1.6f, 0.45f, 0.85f, 1.0f, 0.16f * tw);
        const float wc[3] = {0.85f, 0.97f, 1.0f};
        star(c, kGlowAdd, tp[0], tp[1], tp[2] - 0.35f, 0.9f * tw, wc, 0.75f * tw, t * 0.15f + si);
        (void)b;
    }

    // ---- snow at three depths (far behind the diorama, round it, close to the camera), drifting with the wind
    {
        struct L { int n; float z0, z1, size, alpha, speed; };
        // far: fine bright specks against the night; mid: flakes round the diorama; near: big soft flakes drifting past
        const L layers[] = {{170, 0.5f, 3.4f, 0.075f, 1.0f, 0.8f}, {130, -10.0f, 0.5f, 0.13f, 1.0f, 1.2f}, {44, -28.0f, -14.0f, 0.20f, 0.70f, 2.4f}};
        int li = 0;
        for (const L& Lr : layers) {
            for (int i = 0; i < Lr.n; ++i) {
                const uint32_t s = 1801u + li * 97u;
                const float z = Lr.z0 + (Lr.z1 - Lr.z0) * rnd(s, i);
                const float half = 0.62f * (z + 48.0f);   // visible half width at that depth
                const float range = 26.0f;
                const float sp = Lr.speed * (0.7f + 0.6f * rnd(s + 1u, i));
                const float y = 15.0f - std::fmod(rnd(s + 2u, i) * range + t * sp, range);
                const float xw = std::fmod(rnd(s + 3u, i) * 2.0f * half + t * 0.6f * sp + 400.0f * half, 2.0f * half) - half;
                const float sway = 0.5f * std::sin(t * (0.9f + rnd(s + 4u, i)) + i);
                const float x = xw + sway;
                const float a = Lr.alpha * (0.6f + 0.4f * rnd(s + 5u, i)) * smooth01(15.0f, 13.0f, y) * smooth01(-11.0f, -9.0f, y);
                const float sz = Lr.size * (0.7f + 0.6f * rnd(s + 6u, i));
                if (li == 0) {   // far specks: additive so they sparkle against the deep blue
                    c.sprite(kSkyAdd, x, y, z, sz, sz, 0.75f, 0.90f, 1.0f, 0.75f * a);
                } else {
                    c.sprite(kSolidAlpha, x, y, z, sz, sz, 0.96f, 0.98f, 1.0f, a);
                    if (li == 1 && (i % 4) == 0) c.sprite(kGlowAdd, x, y, z - 0.05f, sz * 0.45f, sz * 0.45f, 0.70f, 0.90f, 1.0f, 0.6f * a);
                    if (li == 2) {   // near flakes rush past: a faint motion trail up-wind
                        const float pa[3] = {x, y, z}, pb[3] = {x - 0.25f * sp, y + 0.45f * sp, z};
                        const float ca[4] = {0.95f, 0.98f, 1.0f, 0.45f * a}, cb[4] = {0.95f, 0.98f, 1.0f, 0.0f};
                        c.beam(kSolidAlpha, pa, pb, sz * 0.7f, sz * 0.2f, ca, cb);
                    }
                }
            }
            ++li;
        }
    }

    // ---- ice dust motes twinkling as they catch the light
    for (int i = 0; i < 70; ++i) {
        const float x = -11.0f + rnd(1901, i) * 22.0f + 0.8f * std::sin(t * 0.21f + i);
        const float y = kGround + rnd(1903, i) * 8.0f + 0.6f * std::sin(t * 0.17f + i * 1.3f);
        const float z = -9.0f + rnd(1905, i) * 12.0f;
        const float tw = std::pow(std::max(0.0f, std::sin(t * (1.6f + 1.4f * rnd(1907, i)) + i * 3.7f)), 6.0f);
        const float a = 0.15f + 0.85f * tw;
        c.sprite(kGlowAdd, x, y, z, 0.045f + 0.05f * tw, 0.045f + 0.05f * tw, 0.75f, 0.92f, 1.0f, a * 0.8f);
    }

    // ---- grade: crisp cyan-white centre, cold blue vignette (only when this diorama is the most centred)
    const float cen[3] = {0.92f, 0.99f, 1.0f}, edg[3] = {0.38f, 0.56f, 0.84f};
    set_grade(c, cen, edg);
}

} // namespace gdl::scene_render::realm_hub::ice_hub
