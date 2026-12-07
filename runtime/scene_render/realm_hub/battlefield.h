#pragma once
// Realm-select hub: BATTLEFIELD diorama (realm 8, "battle", the burning tower), included by scene_realm_hub_fx.h.
//
// The realm is locked in normal play (hub table entry 10, yaw 140 degrees between dream and sky); the ring only
// passes it on the way from dream to sky, so its effects mostly show as the camera turns past and at the edges of the
// dream and sky views, and centred when the realm is unlocked.
// Local frame: origin = centroid of the FIRE_WALL flame mesh (object 0xE4, 185 triangles); right / up / out as in the
// castle notes. Measured: flame mesh x -5.7..4.8, y -8.7..7.7 (the centred view shows y -8.5..3.5 at out 0 and
// x -17..15), dark spire (object 0x80) behind the flames at (0, -2..4, 19.6), lava floor y -8.7, rock ground y -8..-10
// round out -14..25, rune-stone steps (0x9B..0xA1) falling from (0.3, -3.3, 15.5) to (-0.2, -6.5, 0.5).

namespace gdl::scene_render::realm_hub {

inline void battlefield(Ctx& c) {
    const float t = c.t;
    constexpr float pi = 3.14159265f, tau = 6.2831853f;
    const float core_at[3] = {0.0f, -0.8f, 17.5f};  // the blazing heart: in the spire below its arch, seen through the flame mesh (it writes depth)
    const float front_at[3] = {0.23f, -0.27f, -5.6f};  // the same screen point just in front of the flame mesh: light bleeding out, flare ring
    const float vis = 0.03f + 0.97f * c.centred * c.centred;   // the sky-wide glows stay mostly home when the camera looks at a neighbour
    const float near_vis = 0.05f + 0.95f * c.centred;
    const float flame_vis = 0.08f + 0.92f * c.centred;   // flames and core: dimmer at the edge of the neighbours' views (no grade there)

    // ---- flare bursts: every 4..7 s (deterministic), a swelling flash with a shock ring and a spray of sparks
    float flare = 0.0f, flare_age = 99.0f;
    uint32_t flare_seed = 0;
    {
        const float slot_len = 5.5f;
        const int slot = static_cast<int>(std::floor(t / slot_len));
        for (int s = slot - 1; s <= slot; ++s) {
            const uint32_t ss = static_cast<uint32_t>(s) * 2654435761u + 911u;
            const float at = s * slot_len + 0.5f + rnd(ss, 1) * 3.5f;
            const float dt = t - at;
            if (dt < 0.0f || dt > 2.0f) continue;
            const float e = std::min(1.0f, dt * 12.0f) * std::exp(-dt * 2.6f);
            if (e > flare) { flare = e; flare_age = dt; flare_seed = ss; }
        }
    }
    // flicker of the whole fire (drives the firelight and the core)
    const float fl = 0.78f + 0.14f * vnoise(t * 6.0f, 8001u) + 0.08f * std::sin(t * 17.0f) + 0.5f * flare;

    // ---- sky: billowing smoke clouds rolling across the red sky, their undersides lit by the fire
    {
        for (int i = 0; i < 26; ++i) {
            const float span = 46.0f;
            const float x = -23.0f + std::fmod(rnd(8101, i) * span + t * (0.35f + 0.3f * rnd(8103, i)) + span * 6.0f, span);
            const float y = -1.0f + rnd(8105, i) * 9.0f;
            const float z = 3.0f + rnd(8107, i) * 2.5f;
            const float edge = smooth01(-23.0f, -16.0f, x) * (1.0f - smooth01(16.0f, 23.0f, x));
            const float hw = 4.0f + rnd(8109, i) * 5.0f, hh = 1.6f + rnd(8111, i) * 2.0f;
            const float nearby = std::max(0.0f, 1.0f - std::fabs(x) / 16.0f);
            c.vol_cloud(kSkyAlpha, x, y, z, hw, hh * 1.15f, 0.05f, 0.02f, 0.02f, 0.65f * edge, 0.18f * std::sin(i * 2.1f), static_cast<uint32_t>(i * 9 + 1));
            c.sprite(kSkyAdd, x, y - hh * 0.5f, z - 0.4f, hw * 0.8f, hh * 0.4f, 1.0f, 0.42f, 0.06f, (0.03f + 0.06f * nearby) * edge * fl * vis);
        }
    }

    // ---- backdrop glow: the sky behind the tower burns
    // (no wide amber wash: it flattened the tower into an orange fog; the fire lights the sky low, behind the flames)
    c.sprite(kSkyAdd, 0.0f, -5.0f, 4.0f, 11.0f, 3.5f, 1.00f, 0.40f, 0.05f, 0.08f * fl * vis);

    // ---- thick living smoke billowing from the fire, lit orange from below and going dark as it climbs
    {
        for (int i = 0; i < 70; ++i) {
            const uint32_t sd = 8201u + i;
            const float life = 7.0f + 4.0f * rnd(sd, 1);
            const float u = std::fmod(t / life + rnd(sd, 2), 1.0f);
            const float side = (rnd(sd, 3) - 0.5f);
            const float x0 = (side < 0.0f ? -1.0f : 1.0f) * (3.8f + std::fabs(side) * 9.0f);   // either side of the tower, never over it
            const float y = -1.5f + u * 12.0f;
            const float x = x0 * (1.0f + 0.9f * u) + 1.5f * std::sin(t * 0.3f + i) * u + 2.5f * u * u;   // drifts right with the wind
            const float z = -7.6f + rnd(sd, 4) * 1.4f;   // in front of the flame mesh: its tongues dissolve into the smoke
            const float sz = 1.6f + 3.6f * u + rnd(sd, 5);
            const float lit = std::max(0.0f, 1.0f - u * 1.6f) * fl;
            const float a = 0.44f * std::sin(pi * std::min(1.0f, u * 1.15f)) * (0.7f + 0.3f * rnd(sd, 6));
            const float r = 0.03f + 0.36f * lit, g = 0.02f + 0.09f * lit, b = 0.018f;
            c.vol_cloud(kSkyAlpha, x, y, z, sz, sz * 0.88f, r, g, b, std::min(0.95f, 1.85f * a * (0.15f + 0.85f * c.centred)), t * 0.1f * (rnd(sd, 7) - 0.5f) + i,
                        static_cast<uint32_t>(i * 7 + 19));
            // fire-lit underside of the billow
            c.sprite(kGlowAdd, x, y - sz * 0.5f, z - 0.2f, sz * 0.7f, sz * 0.22f, 1.0f, 0.36f, 0.05f, 0.10f * lit * a * near_vis);
        }
        // low smoldering ash & ember-lit ground mist rolling across the scorched flanks
        for (int i = 0; i < 18; ++i) {
            const float side = (i & 1) ? 1.0f : -1.0f;
            const float span = 12.0f;
            const float u = std::fmod(rnd(8251, i) + t * (0.015f + 0.01f * rnd(8253, i)), 1.0f);
            const float x = side * (3.2f + u * span);
            const float edge = smooth01(0.0f, 0.18f, u) * (1.0f - smooth01(0.75f, 1.0f, u));
            const float z = -12.5f + rnd(8255, i) * 7.5f;
            const float y = -5.6f + rnd(8257, i) * 1.6f + 0.18f * std::sin(t * 0.3f + i);
            const float near_fire = std::max(0.0f, 1.0f - u * 1.15f) * fl;
            c.mist(kFogAlpha, x, y, z, 3.6f + 2.6f * rnd(8259, i), 1.00f + 0.60f * rnd(8261, i),
                   0.16f + 0.44f * near_fire, 0.07f + 0.15f * near_fire, 0.05f,
                   0.48f * edge * vis, 0.06f * side, static_cast<uint32_t>(120 + i * 7));
        }
    }

    // ---- ground lit by flickering firelight; lava pools glowing
    {
        struct Pool { float x, y, z, hw, hh, a; };
        // the ground the camera sees round the fire: the rocks either side of the rune stones and the floor behind them
        const Pool pools[] = {{-9.0f, -5.7f, -15.0f, 6.5f, 1.6f, 0.20f}, {9.5f, -5.7f, -15.0f, 6.5f, 1.6f, 0.16f}, {0.0f, -7.0f, -7.0f, 9.0f, 1.8f, 0.24f},
                              {-14.0f, -5.4f, -12.0f, 5.0f, 1.6f, 0.12f}, {14.0f, -5.4f, -12.0f, 5.0f, 1.6f, 0.10f}, {0.0f, -6.0f, -6.5f, 7.0f, 2.0f, 0.18f}};
        int i = 0;
        for (const Pool& p : pools) {
            const float f2 = fl * (0.85f + 0.15f * std::sin(t * (7.0f + i) + i * 2.0f));
            c.sprite(kGlowAdd, p.x, p.y, p.z, p.hw * 0.8f, p.hh * 0.35f, 1.0f, 0.36f, 0.05f, p.a * 0.8f * f2 * vis);
            c.sprite(kGlowAdd, p.x, p.y - 0.1f, p.z, p.hw * 0.45f, p.hh * 0.12f, 1.0f, 0.75f, 0.30f, p.a * 1.6f * f2 * vis);
            ++i;
        }
        // molten cracks: thin hot streaks that throb
        for (int k = 0; k < 14; ++k) {
            const uint32_t sd = 8301u + k;
            const float x = -12.0f + rnd(sd, 1) * 24.0f, z = -8.0f + rnd(sd, 2) * 8.0f, y = -7.6f + rnd(sd, 3) * 1.2f;
            const float th = rnd(sd, 4) * 0.6f - 0.3f;
            const float len = 0.8f + 1.4f * rnd(sd, 5);
            const float throb = 0.55f + 0.45f * std::sin(t * (1.0f + rnd(sd, 6)) + k * 2.3f);
            const float a0[3] = {x - std::cos(th) * len, y - std::sin(th) * len * 0.2f, z}, a1[3] = {x + std::cos(th) * len, y + std::sin(th) * len * 0.2f, z};
            const float c0[4] = {1.0f, 0.55f, 0.12f, 0.6f * throb * near_vis}, c1[4] = {1.0f, 0.30f, 0.05f, 0.0f};
            const float mid[3] = {x, y, z};
            c.beam(kGlowAdd, mid, a0, 0.08f, 0.02f, c0, c1);
            c.beam(kGlowAdd, mid, a1, 0.08f, 0.02f, c0, c1);
        }
    }

    // ---- the roaring flame columns: layered tongues rising, hot white-yellow at the root, orange, then deep red
    {
        struct Col { float x, z, base, height, width; };
        // all in front of the flame mesh (it writes depth down to out -5.2), layered back to front
        // they frame the flame mesh (its crisp painted flames and the spire stay readable in the middle) and climb its edges
        const Col cols[] = {{-6.4f, -5.8f, -8.2f, 9.5f, 1.3f}, {6.0f, -5.8f, -8.2f, 9.0f, 1.3f}, {-8.4f, -5.6f, -7.8f, 5.5f, 1.0f},
                            {8.2f, -5.6f, -7.8f, 5.5f, 1.0f}, {-4.9f, -6.0f, -8.4f, 11.5f, 0.9f}, {4.5f, -6.0f, -8.4f, 11.0f, 0.9f},
                            {-2.3f, -6.2f, -8.6f, 3.2f, 1.0f}, {2.3f, -6.2f, -8.6f, 3.2f, 1.0f}, {0.0f, -6.4f, -8.8f, 2.4f, 1.2f}};
        int ci = 0;
        for (const Col& col : cols) {
            const float sway = 0.35f * std::sin(t * 1.3f + ci * 1.9f) + 0.2f * std::sin(t * 3.7f + ci);
            // the root: a bright bed of fire
            c.sprite(kGlowAdd, col.x, col.base + 0.5f, col.z, col.width * 1.5f, 0.55f, 1.0f, 0.62f, 0.18f, 0.30f * fl * near_vis);
            c.sprite(kGlowAdd, col.x, col.base + 0.3f, col.z, col.width * 0.8f, 0.22f, 1.0f, 0.95f, 0.70f, 0.55f * fl * near_vis);
            // licking tongues: tapered curved beams (crisp along their length, soft across), rising, swaying, burning out
            for (int k = 0; k < 12; ++k) {
                const uint32_t sd = 8401u + ci * 97u + k;
                const float life = 0.55f + 0.6f * rnd(sd, 1);
                const float u = std::fmod(t / life + rnd(sd, 2), 1.0f);
                const float grow = std::min(1.0f, u * 3.0f);                 // shoots up, then detaches and fades
                const float lift = std::max(0.0f, u - 0.45f) * col.height * 0.5f;
                const float h = col.height * (0.45f + 0.55f * rnd(sd, 3)) * grow;
                const float x0 = col.x + (rnd(sd, 4) - 0.5f) * col.width * 1.4f;
                const float w0 = col.width * (0.40f + 0.40f * rnd(sd, 6)) * (1.0f - 0.5f * u);
                const float z = col.z - rnd(sd, 5) * 0.6f;
                const float fade = (1.0f - u) * (1.0f - u) * fl * flame_vis;
                const float ph = rnd(sd, 7) * tau;
                float prev[3] = {x0, col.base + lift, z};
                for (int sgm = 1; sgm <= 5; ++sgm) {
                    const float s = sgm / 5.0f, s0 = (sgm - 1) / 5.0f;
                    const float bend = (sway * 1.6f * s * s + 0.35f * std::sin(t * 8.0f + ph + s * 4.0f) * s) * col.width;
                    const float q[3] = {x0 + bend, col.base + lift + h * s, z};
                    auto colr = [&](float v, float out[4], float a) {
                        if (v < 0.3f) { out[0] = 1.0f; out[1] = 0.78f - 0.3f * v; out[2] = 0.16f - 0.4f * v; }
                        else { const float m = (v - 0.3f) / 0.7f; out[0] = 1.0f - 0.30f * m; out[1] = 0.69f - 0.52f * m; out[2] = 0.04f; }
                        out[3] = a;
                    };
                    float c0[4], c1[4];
                    colr(s0, c0, 0.62f * fade * (1.0f - s0 * 0.6f)); colr(s, c1, 0.62f * fade * (1.0f - s * 0.6f) * (sgm == 5 ? 0.0f : 1.0f));
                    const float rim0[4] = {0.9f, 0.14f, 0.01f, 0.28f * c0[3]}, rim1[4] = {0.8f, 0.08f, 0.01f, 0.28f * c1[3]};
                    c.beam(kGlowAdd, prev, q, w0 * 1.5f * (1.0f - s0 * 0.8f), w0 * 1.5f * (1.0f - s * 0.8f), rim0, rim1);
                    c.beam(kGlowAdd, prev, q, w0 * (1.0f - s0 * 0.85f), w0 * (1.0f - s * 0.85f), c0, c1);
                    if (sgm <= 3) {   // white-yellow core up the lower part of the tongue
                        const float h0[4] = {1.0f, 0.92f, 0.55f, 0.55f * fade * (1.0f - s0)}, h1[4] = {1.0f, 0.80f, 0.30f, sgm == 3 ? 0.0f : 0.55f * fade * (1.0f - s)};
                        c.beam(kGlowAdd, prev, q, w0 * 0.32f * (1.0f - s0 * 0.6f), w0 * 0.32f * (1.0f - s * 0.6f), h0, h1);
                    }
                    for (int j = 0; j < 3; ++j) prev[j] = q[j];
                }
            }
            // volume: a few soft glows so the column has body
            for (int k = 0; k < 6; ++k) {
                const uint32_t sd = 8451u + ci * 97u + k;
                const float u = std::fmod(t / (1.2f + rnd(sd, 1)) + rnd(sd, 2), 1.0f);
                const float y = col.base + u * col.height * 0.8f;
                const float x = col.x + (rnd(sd, 4) - 0.5f) * col.width + sway * u * u * 2.0f;
                const float a = std::sin(pi * u) * 0.045f * fl * flame_vis;
                c.sprite(kGlowAdd, x, y, col.z, col.width * (1.1f - 0.5f * u), col.width * 1.6f, 1.0f, 0.45f - 0.25f * u, 0.08f, a);
            }
            ++ci;
        }
    }

    // ---- the fire core: blinding, pulsing, with a corona of flickering rays
    {
        const float pulse = 0.82f + 0.12f * std::sin(t * 3.1f) + 0.08f * std::sin(t * 7.7f + 1.0f) + 0.9f * flare;
        const float X = core_at[0], Y = core_at[1], Z = core_at[2];
        c.sprite(kGlowAdd, X, Y, Z, 3.0f, 2.8f, 1.00f, 0.40f, 0.05f, 0.25f * pulse * near_vis);
        c.sprite(kGlowAdd, X, Y, Z, 1.6f, 1.5f, 1.00f, 0.72f, 0.25f, 0.80f * pulse * near_vis);
        c.sprite(kGlowAdd, X, Y, Z, 0.75f, 0.75f, 1.00f, 0.95f, 0.75f, 1.0f * near_vis);
        c.sprite(kGlowAdd, X, Y, Z, 0.35f, 0.35f, 1.00f, 1.00f, 1.00f, near_vis);
        // corona: rays that flicker in length, turning slowly (seen between the flames)
        for (int i = 0; i < 22; ++i) {
            const float th = i * tau / 22.0f + t * 0.15f + 0.1f * std::sin(t * 0.7f + i);
            const float len = (1.6f + 2.0f * vnoise(t * 2.5f + i * 5.3f, 8501u + i)) * (1.0f + 0.6f * flare);
            const float a0[3] = {X, Y, Z - 0.1f}, a1[3] = {X + std::cos(th) * len, Y + std::sin(th) * len, Z - 0.1f};
            const float c0[4] = {1.0f, 0.80f, 0.35f, 0.55f * pulse * near_vis}, c1[4] = {1.0f, 0.30f, 0.04f, 0.0f};
            c.beam(kGlowAdd, a0, a1, 0.10f, 0.28f, c0, c1);
        }
        // curling plasma tongues round the core
        for (int i = 0; i < 12; ++i) {
            const float th = i * tau / 12.0f - t * 1.1f;
            const float rr = 0.9f + 0.18f * std::sin(t * 4.0f + i * 1.7f);
            c.sprite(kGlowAdd, X + std::cos(th) * rr, Y + std::sin(th) * rr, Z - 0.15f, 0.45f, 0.20f, 1.0f, 0.60f, 0.15f, 0.40f * pulse * near_vis, th + pi * 0.5f);
        }
        // its light bleeding out through the flames (in front of the flame mesh, soft and warm, never a white blob)
        c.sprite(kGlowAdd, front_at[0], front_at[1], front_at[2], 2.2f, 2.0f, 1.0f, 0.40f, 0.06f, (0.05f + 0.10f * flare) * pulse * near_vis);
        // the blazing star itself, compact so the flames round it stay readable; bloom gives it its glare
        c.sprite(kGlowAdd, front_at[0], front_at[1], front_at[2], 1.0f, 0.95f, 1.0f, 0.55f, 0.12f, 0.22f * pulse * near_vis);
        c.sprite(kGlowAdd, front_at[0], front_at[1], front_at[2], 0.5f, 0.48f, 1.0f, 0.82f, 0.40f, 0.60f * pulse * near_vis);
        c.sprite(kGlowAdd, front_at[0], front_at[1], front_at[2], 0.22f, 0.22f, 1.0f, 1.0f, 0.95f, 1.0f * near_vis);
        for (int i = 0; i < 14; ++i) {   // its corona: short flickering rays
            const float th = i * tau / 14.0f - t * 0.2f + 0.15f * std::sin(t * 0.9f + i);
            const float len = (0.9f + 1.4f * vnoise(t * 3.0f + i * 4.1f, 8551u + i)) * (1.0f + 0.8f * flare);
            const float a0[3] = {front_at[0], front_at[1], front_at[2] - 0.05f}, a1[3] = {front_at[0] + std::cos(th) * len, front_at[1] + std::sin(th) * len, front_at[2] - 0.05f};
            const float c0[4] = {1.0f, 0.85f, 0.45f, 0.40f * pulse * near_vis}, c1[4] = {1.0f, 0.35f, 0.05f, 0.0f};
            c.beam(kGlowAdd, a0, a1, 0.07f, 0.18f, c0, c1);
        }
        // flare: shock ring expanding and a flash over the scene
        if (flare_age < 2.0f) {
            const float rr = 1.0f + flare_age * 9.0f;
            const float a = std::exp(-flare_age * 2.2f) * 0.55f;
            for (int i = 0; i < 36; ++i) {
                const float th = i * tau / 36.0f;
                c.sprite(kGlowAdd, front_at[0] + std::cos(th) * rr, front_at[1] + std::sin(th) * rr * 0.85f, front_at[2] - 0.3f, 1.1f, 0.30f, 1.0f, 0.55f, 0.15f, a * near_vis, th + pi * 0.5f);
            }
            c.sprite(kSkyAdd, X, Y, 4.0f, 22.0f, 12.0f, 1.0f, 0.35f, 0.08f, 0.35f * flare * vis);
        }
    }

    // ---- sparks and embers storming upward, swirling in the updraft (streaks along the motion)
    {
        for (int i = 0; i < 190; ++i) {
            const uint32_t sd = 8601u + i;
            const float life = 1.6f + 2.0f * rnd(sd, 1);
            const float u = std::fmod(t / life + rnd(sd, 2), 1.0f);
            auto pos = [&](float uu, float& x, float& y) {
                const float x0 = (rnd(sd, 3) - 0.5f) * 11.0f;
                y = -8.0f + uu * (11.0f + 6.0f * rnd(sd, 4));
                x = x0 * (1.0f + 0.5f * uu) + std::sin(uu * (5.0f + 4.0f * rnd(sd, 5)) + rnd(sd, 6) * tau) * (0.6f + 1.2f * uu) + 1.6f * uu * uu;
            };
            float x, y, px, py;
            pos(u, x, y); pos(std::max(0.0f, u - 0.030f), px, py);
            const float z = -9.0f + rnd(sd, 7) * 3.5f;
            const float hot = 1.0f - u;
            float a = std::min(1.0f, u * 12.0f) * (1.0f - u) * (0.8f + 0.2f * std::sin(t * 23.0f + i)) * 1.4f;
            const float hp[3] = {x, y, z}, tp[3] = {px, py, z};
            a *= near_vis;
            const float ch[4] = {1.0f, 0.55f + 0.4f * hot, 0.15f + 0.3f * hot * hot, a}, ct[4] = {1.0f, 0.25f, 0.02f, 0.0f};
            c.beam(kGlowAdd, hp, tp, 0.022f, 0.004f, ch, ct);
            c.sprite(kGlowAdd, x, y, z, 0.035f, 0.035f, 1.0f, 0.85f + 0.15f * hot, 0.45f + 0.4f * hot, a);
        }
        // the flare's spray
        if (flare_age < 1.6f) {
            for (int i = 0; i < 60; ++i) {
                const float th = rnd(flare_seed, 100 + i) * tau, sp = 4.0f + 8.0f * rnd(flare_seed, 200 + i);
                const float d = sp * flare_age - 3.0f * flare_age * flare_age;
                const float x = front_at[0] + std::cos(th) * d, y = front_at[1] + std::sin(th) * d * 0.9f + 1.5f * flare_age;
                const float a = std::max(0.0f, 1.0f - flare_age / 1.6f);
                const float hp[3] = {x, y, front_at[2] - 0.5f}, tp[3] = {x - std::cos(th) * 0.5f, y - std::sin(th) * 0.45f, front_at[2] - 0.5f};
                const float ch[4] = {1.0f, 0.85f, 0.45f, a * near_vis}, ct[4] = {1.0f, 0.3f, 0.05f, 0.0f};
                c.beam(kGlowAdd, hp, tp, 0.06f, 0.01f, ch, ct);
            }
        }
    }

    // ---- ash falling: grey flakes fluttering down, a few still glowing at the edge
    {
        for (int i = 0; i < 110; ++i) {
            const uint32_t sd = 8701u + i;
            const float life = 6.0f + 5.0f * rnd(sd, 1);
            const float u = std::fmod(t / life + rnd(sd, 2), 1.0f);
            const float x = -17.0f + rnd(sd, 3) * 34.0f + 1.0f * std::sin(t * 0.8f + i) + 2.0f * u;
            const float y = 4.0f - u * 13.0f;
            const float z = -10.0f + rnd(sd, 4) * 14.0f;
            const float a = std::sin(pi * u);
            const float rot = t * (1.0f + 2.0f * rnd(sd, 5)) + i;
            const float flut = 0.5f + 0.5f * std::fabs(std::sin(rot));
            if (i % 6 == 0) c.sprite(kGlowAdd, x, y, z, 0.05f, 0.05f, 1.0f, 0.45f, 0.10f, 0.7f * a * near_vis * (0.5f + 0.5f * std::sin(t * 6.0f + i)));
            else            c.sprite(kSolidAlpha, x, y, z, 0.07f, 0.07f * flut, 0.32f, 0.29f, 0.27f, 0.75f * a * near_vis, rot);
        }
    }

    // ---- heat haze: the air above and in front of the fire wobbles (re-draws the picture behind, displaced);
    // only when the camera looks at the fire (seen from a neighbour the shifted copies would smear its picture)
    if (c.centred > 0.05f) {
        for (int i = 0; i < 48; ++i) {
            const uint32_t sd = 8801u + i;
            const float life = 2.5f + 1.5f * rnd(sd, 1);
            const float u = std::fmod(t / life + rnd(sd, 2), 1.0f);
            const float x = (rnd(sd, 3) - 0.5f) * 13.0f;
            const float y = -6.5f + u * 11.0f;
            const float z = -7.2f;
            const float ph = t * (5.0f + 3.0f * rnd(sd, 4)) + i * 1.7f;
            const float amp = 7.0f * std::sin(pi * u);
            c.sprite(kHeat, x, y, z, 1.4f + 0.8f * rnd(sd, 5), 1.6f + 0.8f * rnd(sd, 6), amp * std::sin(ph), amp * 0.6f * std::cos(ph * 1.3f), 0.0f, 0.85f * c.centred);
        }
    }

    // ---- grade: red / orange / black, the corners burn down to black; flares lift it
    const float lift = 0.10f * flare;
    const float cen[3] = {1.0f, 0.76f + lift, 0.30f + lift}, edg[3] = {0.30f + lift, 0.07f + lift * 0.5f, 0.02f};
    set_grade(c, cen, edg);
}

} // namespace gdl::scene_render::realm_hub
