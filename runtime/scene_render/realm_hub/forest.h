#pragma once
// Realm-select hub: FOREST diorama (autoplay realm 4). Included by scene_realm_hub_fx.h.
//
// Local frame (hub units), origin = centroid of the tall central pine (object 0xE3, 3D pine, 129 vertices),
// right / up / out as in the castle builder. Measured from the hub model (state 0x400C):
//   ground plane u -5.0 (river and grass, object 0x82 / 0x25); central pine u -4..5, other 3D pines 0xC4 (-2.4,-1.3,-1.5)
//   and 0xC6 (1.9,-2,-1.6); the camera sits near (0.2, 1.6, -49.4); the painted sky ring is about 7 units outward.
//
// The grove is mostly cut-out tree cards (4-vertex type-7 quads at right -10..9, out -12..4.4, tops up to u 2.4, the
// centre card to 5.2) and they write depth over the WHOLE quad, transparent texels included. Anything drawn behind a
// card is cut to that card's rectangle, so every soft effect here stays in front of the cards in its screen region:
//   - shafts run from above the crowns (u > 6) down to the front of the grove (out -12..-8), in front of the original
//     light-ray card 0x176 (a slanted plane from (u -4.3, out -9.1) to (u 8.3, out 3.3));
//   - the river corridor at right -0.9..0.9 is free of cards in front of out -8; haze sits in front (out < -12), above
//     the crowns or beyond the cards at the sides.

namespace gdl::scene_render::realm_hub {

inline void forest(Ctx& c) {
    const float t = c.t;
    constexpr float pi = 3.14159265f;
    constexpr float ground = -5.0f;
    // the canopy "breathes": one slow gust value modulates shafts, dapples and leaves together
    const float front = fp::facing(c);   // front fog fades out when the camera turns to a neighbour
    const float gust = 0.5f + 0.5f * std::sin(t * 0.37f) * std::sin(t * 0.13f + 1.1f);

    // ---- living forest ground mist: curling emerald-jade banks drifting along the floor and flanks
    for (int i = 0; i < 18; ++i) {
        const float span = 32.0f;
        const float x = -16.0f + std::fmod(rnd(c.seed + 1, i) * span + t * (0.11f + 0.08f * rnd(c.seed + 2, i)) * (i % 3 == 0 ? -0.7f : 1.0f) + span * 6.0f, span);
        const float edge = smooth01(-16.0f, -11.0f, x) * (1.0f - smooth01(11.0f, 16.0f, x));
        const float breathe = 0.72f + 0.28f * std::sin(t * 0.21f + i * 1.7f);
        const float z = -15.2f + rnd(c.seed + 3, i) * 3.0f;
        const float y = -4.65f + rnd(c.seed + 4, i) * 1.35f + 0.18f * std::sin(t * 0.3f + i);
        c.mist(kFogAlpha, x, y, z, 4.4f + rnd(c.seed + 5, i) * 4.0f, 0.90f + rnd(c.seed + 6, i) * 0.58f,
               0.44f, 0.76f, 0.48f, 0.38f * edge * breathe * front, 0.05f * std::sin(i * 1.3f), static_cast<uint32_t>(i * 9 + 5));
    }
    // sunlit canopy mist wisps drifting lazily through the upper boughs where the golden shafts fall
    for (int i = 0; i < 10; ++i) {
        const float span = 22.0f;
        const float x = -11.0f + std::fmod(rnd(c.seed + 91, i) * span + t * (0.09f + 0.06f * rnd(c.seed + 92, i)) + span * 5.0f, span);
        const float edge = smooth01(-11.0f, -7.5f, x) * (1.0f - smooth01(7.5f, 11.0f, x));
        const float y = -1.6f + rnd(c.seed + 93, i) * 4.0f + 0.25f * std::sin(t * 0.22f + i * 1.5f);
        const float z = -13.0f + rnd(c.seed + 94, i) * 2.5f;
        const float breathe = 0.65f + 0.35f * std::sin(t * 0.18f + i * 2.1f);
        c.mist(kFogAlpha, x, y, z, 3.2f + rnd(c.seed + 95, i) * 2.4f, 0.85f + rnd(c.seed + 96, i) * 0.45f,
               0.62f, 0.82f, 0.48f, (0.14f + 0.06f * gust) * edge * breathe * front, 0.06f * std::sin(i), static_cast<uint32_t>(110 + i * 11));
    }
    for (int s = 0; s < 2; ++s) {   // side banks beyond the outer cards
        const float side = s ? 1.0f : -1.0f;
        for (int i = 0; i < 5; ++i) {
            const float x = side * (12.5f + 1.6f * i) + 0.6f * std::sin(t * 0.13f + i + s * 3.0f);
            c.mist(kFogAlpha, x, -4.2f + 0.9f * (i % 2), -4.0f + 3.0f * std::sin(i * 2.3f + s), 4.0f, 1.5f,
                   0.12f, 0.28f, 0.15f, 0.42f * front, 0.0f, static_cast<uint32_t>(160 + s * 37 + i * 7));
        }
    }
    // mist filling the dark seam between the grove and the ice realm on the right
    for (int i = 0; i < 4; ++i)
        c.sprite(kFogAlpha, 9.0f + 1.3f * i + 0.4f * std::sin(t * 0.2f + i), -6.0f - 0.5f * (i % 2), -12.5f + 0.8f * i, 2.8f, 1.6f, 0.05f, 0.12f, 0.07f, 0.55f * front);
    // low dark veil at the foot of the island (closes the black seams under the diorama and to the ice realm)
    for (int i = 0; i < 12; ++i) {
        const float x = -16.0f + 2.9f * i + 0.7f * std::sin(t * 0.17f + i * 2.0f);
        c.sprite(kFogAlpha, x, -6.7f + 0.15f * std::sin(t * 0.3f + i), -13.0f + 1.5f * std::sin(i * 1.9f), 5.0f, 1.3f, 0.02f, 0.06f, 0.03f, 0.70f * front);
    }
    // deep shade pooled under the grove's front edge and along the river banks (the god rays then read as light)
    for (int i = 0; i < 9; ++i) {
        const float x = -9.0f + 2.25f * i;
        if (std::fabs(x - 0.2f) < 1.2f) continue;   // keep the river and the heart glow clear
        c.sprite(kSolidAlpha, x, ground + 0.7f, -12.6f + 0.6f * std::sin(i * 2.7f), 1.9f, 1.0f, 0.01f, 0.05f, 0.02f, 0.75f);
    }

    // ---- sun high behind the canopy and volumetric shafts slanting down through it towards the viewer
    const float sun[3] = {0.5f, 7.2f, 3.5f};   // just above the great pine's tip, peeking through
    // the sun itself is graded with the sky (kSkyAdd), so its core goes in kGlowAdd as well: a hot white-gold point
    c.sprite(kSkyAdd, sun[0], sun[1], sun[2], 7.0f, 4.5f, 1.00f, 0.78f, 0.30f, 0.20f);
    c.sprite(kSkyAdd, sun[0], sun[1], sun[2], 3.0f, 2.4f, 1.00f, 0.86f, 0.45f, 0.36f + 0.08f * gust);
    c.sprite(kGlowAdd, sun[0], sun[1], sun[2], 1.0f, 1.0f, 1.00f, 0.90f, 0.62f, 0.75f);
    c.sprite(kGlowAdd, sun[0], sun[1], sun[2], 0.45f, 0.45f, 1.00f, 1.00f, 0.92f, 1.0f);
    c.sprite(kSkyAdd, sun[0], sun[1] - 1.5f, sun[2], 8.0f, 1.6f, 1.00f, 0.75f, 0.28f, 0.10f + 0.04f * gust);   // light spilling over the crowns
    for (int i = 0; i < 22; ++i) {
        const float gx = -8.5f + 17.0f * (i + 0.5f) / 22.0f + (rnd(c.seed + 10, i) - 0.5f) * 1.0f;
        const float gz = -12.5f + rnd(c.seed + 11, i) * 4.0f;
        const float top[3] = {sun[0] + (gx - sun[0]) * 0.10f, sun[1] - 0.3f - rnd(c.seed + 12, i) * 0.6f, sun[2] - 2.0f - rnd(c.seed + 17, i) * 1.5f};
        const float bot[3] = {gx + 0.35f * std::sin(t * 0.11f + i), ground + 0.3f, gz};
        // dapple: the leaves overhead open and close the gap
        const float open = smooth01(0.28f, 0.72f, vnoise(t * (0.22f + 0.1f * rnd(c.seed + 13, i)) + i * 4.7f, 9100u + i));
        // golden shafts: crisp narrow beams, bright at the canopy gap, deep gold where they reach the floor
        const float a0 = (0.14f + 0.16f * rnd(c.seed + 14, i)) * open * (0.75f + 0.25f * gust);
        const float w0 = 0.10f + 0.10f * rnd(c.seed + 15, i), w1 = 0.35f + 0.65f * rnd(c.seed + 16, i);
        const float ca[4] = {1.00f, 0.88f, 0.52f, a0}, cb[4] = {1.00f, 0.66f, 0.18f, a0 * 0.55f};
        c.beam(kGlowAdd, top, bot, w0, w1, ca, cb);   // hard-tested: soft fading would erase them against the trees just behind
        c.sprite(kGlowAdd, bot[0], ground + 0.30f, bot[2], 0.45f + w1 * 0.6f, 0.11f, 1.0f, 0.78f, 0.32f, 0.42f * open);   // where it lands
        c.sprite(kGlowAdd, bot[0], ground + 0.30f, bot[2], 0.12f + w1 * 0.2f, 0.04f, 1.0f, 0.95f, 0.70f, 0.60f * open);
    }
    for (int i = 0; i < 3; ++i) {   // three broad shafts that sweep slowly (dim: a hint of volume, not a veil)
        const float gx = -5.0f + 5.0f * i + 1.5f * std::sin(t * 0.05f + i * 2.0f);
        const float top[3] = {sun[0] + gx * 0.08f, sun[1] - 0.4f, sun[2] - 2.5f}, bot[3] = {gx * 1.3f, ground, -12.0f};
        const float ca[4] = {1.0f, 0.82f, 0.40f, 0.06f * (0.7f + 0.3f * gust)}, cb[4] = {1.0f, 0.70f, 0.25f, 0.0f};
        c.beam(kGlowAdd, top, bot, 0.9f, 4.0f, ca, cb);
    }
    // dappled sun flecks sliding over the front of the forest floor and the river banks
    for (int i = 0; i < 60; ++i) {
        const float x = -10.0f + rnd(c.seed + 20, i) * 20.0f, z = -13.5f + rnd(c.seed + 21, i) * 5.0f;
        const float d = vnoise(t * 0.45f + i * 2.9f, 9300u + i) * (0.6f + 0.4f * gust);
        c.sprite(kGlowAdd, x, ground + 0.25f, z, 0.20f + 0.30f * rnd(c.seed + 22, i), 0.05f + 0.04f * rnd(c.seed + 23, i), 1.0f, 0.88f, 0.55f,
                 0.30f * smooth01(0.45f, 0.85f, d));
    }

    // ---- heart of the grove: an emerald glow where the river leaves the great pine, pulsing, sparks spiralling up
    {
        const float pulse = 0.78f + 0.14f * std::sin(t * 1.3f) + 0.08f * std::sin(t * 3.1f + 0.7f);
        const float h[3] = {0.0f, -3.6f, -8.7f};
        c.sprite(kGlowAdd, h[0], h[1] + 0.6f, h[2], 2.2f, 2.6f, 0.10f, 0.90f, 0.40f, 0.16f * pulse);
        c.sprite(kGlowAdd, h[0], h[1] + 0.3f, h[2], 1.0f, 1.5f, 0.15f, 0.95f, 0.45f, 0.26f * pulse);
        c.sprite(kGlowAdd, h[0], h[1], h[2], 0.55f, 0.55f, 0.40f, 1.00f, 0.60f, 0.45f * pulse);
        c.sprite(kGlowAdd, h[0], h[1] - 0.1f, h[2], 0.16f, 0.16f, 0.85f, 1.00f, 0.85f, 0.85f * pulse);
        c.sprite(kGlowAdd, h[0], ground + 0.18f, h[2] - 0.5f, 1.6f, 0.14f, 0.25f, 1.0f, 0.45f, 0.45f * pulse);   // on the water
        c.sprite(kGlowAdd, h[0], ground + 0.15f, h[2] - 3.0f, 1.0f, 0.07f, 0.30f, 1.0f, 0.55f, 0.30f * pulse);   // its reflection running down the river
        const float cb0[4] = {0.30f, 1.0f, 0.55f, 0.12f * pulse}, cb1[4] = {0.20f, 0.9f, 0.45f, 0.0f};
        const float b0[3] = {h[0], ground + 0.2f, h[2]}, b1[3] = {h[0] + 0.1f, 4.0f, h[2] + 3.0f};
        c.beam(kSkyAdd, b0, b1, 0.35f, 1.1f, cb0, cb1);   // a faint green column rising from the heart
        for (int i = 0; i < 26; ++i) {
            const float life = 4.0f + rnd(c.seed + 30, i) * 3.5f;
            const float u = std::fmod(t / life + rnd(c.seed + 31, i), 1.0f);
            const float ang = rnd(c.seed + 32, i) * 2.0f * pi + u * 5.0f;
            const float rr = 0.25f + 0.65f * u * (0.5f + rnd(c.seed + 33, i));
            const float a = std::sin(pi * u) * (0.55f + 0.45f * std::sin(t * 11.0f + i * 3.0f));
            const float x = h[0] + std::cos(ang) * rr, y = ground + 0.3f + u * 6.0f, z = h[2] - 0.3f + std::sin(ang) * rr * 0.5f + u * 1.5f;
            c.sprite(kGlowAdd, x, y, z, 0.045f, 0.045f, 0.60f, 1.0f, 0.70f, 0.95f * a);
            c.sprite(kGlowAdd, x, y, z, 0.16f, 0.16f, 0.30f, 1.0f, 0.45f, 0.16f * a);
        }
    }

    // ---- river: mist rolling down the current (narrow between the cards, wide where it reaches the viewer)
    {
        for (int i = 0; i < 24; ++i) {
            const float span = 22.0f;
            const float z = -26.0f + std::fmod(rnd(c.seed + 40, i) * span - t * (0.35f + 0.2f * rnd(c.seed + 41, i)) + span * 8.0f, span);
            const float fade = smooth01(-26.0f, -22.0f, z) * (1.0f - smooth01(-7.0f, -4.0f, z));
            const float wide = 1.0f - smooth01(-14.0f, -11.0f, z);   // 1 in front of the cards, 0 inside the grove
            const float x = 0.2f + (rnd(c.seed + 42, i) - 0.5f) * (0.6f + 1.6f * wide) + 0.25f * std::sin(t * 0.25f + i);
            const float roll = 0.65f + 0.35f * std::sin(t * 0.5f + i * 2.3f);
            c.mist(kFogAlpha, x, ground + 0.42f + 0.30f * rnd(c.seed + 43, i), z, 1.05f + wide * (1.4f + rnd(c.seed + 44, i) * 1.8f),
                   0.42f + 0.30f * rnd(c.seed + 45, i), 0.62f, 0.88f, 0.66f, 0.34f * fade * roll * (1.0f - wide * (1.0f - front)),
                   0.05f * std::sin(i), static_cast<uint32_t>(40 + i * 7));
        }
        // glints of the sun on the current
        for (int i = 0; i < 40; ++i) {
            const float z = -22.0f + rnd(c.seed + 50, i) * 17.0f;
            const float x = 0.2f + (rnd(c.seed + 51, i) - 0.5f) * (z < -12.0f ? 3.0f : 1.4f);
            const float shim = std::max(0.0f, std::sin(t * (2.0f + 1.5f * rnd(c.seed + 52, i)) + i * 2.7f));
            const float a = 0.60f * shim * shim * shim;
            c.sprite(kGlowAdd, x, ground + 0.12f, z, 0.18f + rnd(c.seed + 53, i) * 0.4f, 0.025f, 1.0f, 0.95f, 0.78f, a);
            if (shim > 0.93f) c.sprite(kGlowAdd, x, ground + 0.15f, z, 0.07f, 0.07f, 1.0f, 1.0f, 0.95f, 0.8f * (shim - 0.93f) / 0.07f);
        }
    }

    // ---- fireflies: wandering low along the front of the grove and over the river, each blinking on its own rhythm
    for (int i = 0; i < 40; ++i) {
        const float bx = -10.0f + rnd(c.seed + 60, i) * 20.0f, bz = -14.0f + rnd(c.seed + 61, i) * 5.0f;
        const float x = bx + 2.4f * (vnoise(t * 0.25f + i * 5.0f, 9500u + i) - 0.5f);
        const float z = bz + 1.6f * (vnoise(t * 0.22f + i * 7.0f, 9600u + i) - 0.5f);
        const float y = ground + 0.5f + rnd(c.seed + 62, i) * 2.8f + 0.5f * std::sin(t * (0.6f + 0.4f * rnd(c.seed + 63, i)) + i);
        const float b = 0.10f + 0.90f * fp::blink(t, 2.2f + 2.0f * rnd(c.seed + 64, i), rnd(c.seed + 65, i));
        c.sprite(kGlowAdd, x, y, z, 0.26f, 0.26f, 0.75f, 1.0f, 0.25f, 0.20f * b);
        c.sprite(kGlowAdd, x, y, z, 0.06f, 0.06f, 1.0f, 1.0f, 0.55f, 0.95f * b);
    }
    // ---- pollen and spores: tiny gold motes drifting in the sunlit air, brightest where the light falls
    for (int i = 0; i < 120; ++i) {
        const float life = 14.0f + rnd(c.seed + 70, i) * 10.0f;
        const float u = std::fmod(t / life + rnd(c.seed + 71, i), 1.0f);
        const float x = -10.0f + rnd(c.seed + 72, i) * 20.0f + 1.5f * std::sin(t * 0.17f + i) + u * 1.5f;
        const float z = -13.0f + rnd(c.seed + 73, i) * 8.0f;
        const float y = ground + 0.5f + rnd(c.seed + 74, i) * 9.0f + 0.8f * std::sin(t * 0.3f + i * 1.3f) - u * 1.0f;
        const float lit = 0.35f + 0.65f * smooth01(0.4f, 0.8f, vnoise(x * 0.6f + t * 0.1f, 9700u));
        const float a = std::sin(pi * u) * lit * (0.6f + 0.4f * std::sin(t * 5.0f + i * 2.1f));
        if ((i % 4) == 0) c.sprite(kGlowAdd, x, y, z, 0.065f, 0.065f, 0.55f, 1.0f, 0.70f, 0.55f * a);   // spore
        else              c.sprite(kGlowAdd, x, y, z, 0.038f, 0.038f, 1.0f, 0.90f, 0.55f, 0.80f * a);   // pollen
    }

    // ---- falling leaves and needles: tumbling cards drifting down from the crowns
    for (int i = 0; i < 30; ++i) {
        const float life = 9.0f + rnd(c.seed + 80, i) * 7.0f;
        const float u = std::fmod(t / life + rnd(c.seed + 81, i), 1.0f);
        const float top = 0.0f + rnd(c.seed + 82, i) * 2.5f;
        const float y = top + (ground + 0.15f - top) * u;
        const float sway = std::sin(t * (1.1f + 0.6f * rnd(c.seed + 83, i)) + i * 2.0f);
        const float x = -6.5f + rnd(c.seed + 84, i) * 13.0f + 0.6f * sway + u * 2.0f * (0.5f + 0.5f * gust);
        const float z = -11.0f + rnd(c.seed + 85, i) * 9.0f - u * 2.5f + 0.4f * std::cos(t * 0.9f + i);
        const bool needle = (i % 3) == 0;
        const float len = needle ? 0.16f : 0.10f, wid = needle ? 0.02f : 0.06f;
        const float spin = t * (2.0f + 2.5f * rnd(c.seed + 86, i)) + i;
        const float tilt = 0.9f * sway;
        const float ax[3] = {std::cos(spin) * len, std::sin(spin) * len * std::cos(tilt), std::sin(spin) * len * std::sin(tilt)};
        const float bx[3] = {-std::sin(spin) * wid, std::cos(spin) * wid * std::cos(tilt + 1.2f), std::cos(spin) * wid * std::sin(tilt + 1.2f)};
        const float fade = smooth01(0.0f, 0.06f, u) * (1.0f - smooth01(0.93f, 1.0f, u));
        const float shade = 0.55f + 0.45f * std::fabs(std::cos(spin * 0.7f + tilt));   // catches the light as it turns
        float col[4];
        if (needle)          { col[0] = 0.36f * shade; col[1] = 0.44f * shade; col[2] = 0.13f * shade; }
        else if (i % 3 == 1) { col[0] = 0.78f * shade; col[1] = 0.55f * shade; col[2] = 0.16f * shade; }   // gold
        else                 { col[0] = 0.36f * shade; col[1] = 0.50f * shade; col[2] = 0.14f * shade; }   // green
        col[3] = 0.95f * fade;
        const float p0[3] = {x - ax[0], y - ax[1], z - ax[2]}, p1[3] = {x + bx[0], y + bx[1], z + bx[2]};
        const float p2[3] = {x + ax[0], y + ax[1], z + ax[2]}, p3[3] = {x - bx[0], y - bx[1], z - bx[2]};
        fp::quad_local(c, kSolidAlpha, p0, p1, p2, p3, col);
        if (!needle && shade > 0.93f) c.sprite(kGlowAdd, x, y, z, 0.12f, 0.12f, 1.0f, 0.85f, 0.45f, 0.35f * fade);   // sunlit glint
    }

    // ---- grade: rich emerald (red and blue pulled down so the grey-green backdrop saturates), deep green-black
    //      vignette for shadow; the god rays, sun core, fireflies and motes are additive after it and stay gold.
    const float cen[3] = {0.30f, 0.66f, 0.22f}, edg[3] = {0.025f, 0.09f, 0.03f};   // display effect about m^0.6 (the grade multiplies linear colour)
    fp::set_grade(c, cen, edg);
}

} // namespace gdl::scene_render::realm_hub
